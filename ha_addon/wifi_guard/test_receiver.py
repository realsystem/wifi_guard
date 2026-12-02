#!/usr/bin/env python3
"""Tests for the receiver (ESP32-C5 protocol, baseline, deauth detection, MQTT discovery).
Synthetic messages only. serial and paho are stubbed, so this runs anywhere: python test_receiver.py"""

import json
import os
import sys
import tempfile
import time
import types
import unittest

for name in ("serial", "paho", "paho.mqtt", "paho.mqtt.client"):
    sys.modules[name] = types.ModuleType(name)
sys.modules["serial"].SerialException = OSError
sys.modules["serial"].Serial = None   # replaced per test
sys.modules["paho.mqtt.client"].CallbackAPIVersion = types.SimpleNamespace(VERSION2=2)
sys.modules["paho.mqtt.client"].Client = object

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import receiver  # noqa: E402


class FakeClient:
    def __init__(self):
        self.published = []

    def is_connected(self):
        return True

    def publish(self, topic, payload, qos=0, retain=False):
        self.published.append((topic, payload))

    def subscribe(self, *a, **k):
        pass

    def topics(self, suffix):
        return [json.loads(p) for t, p in self.published if t.endswith(suffix)]


def inv(bssid, ssid="Home", security="WPA2", channel=6, age=3, hidden=False, device="wifi_guard_c5_test"):
    return json.dumps({"protocol_version": 1, "device_id": device, "message_type": "inventory", "timestamp": 1,
                       "inventory": "ap", "ssid": "" if hidden else ssid, "ssid_hidden": hidden, "bssid": bssid,
                       "channel": channel, "band": "2.4GHz", "rssi": -60, "security": security,
                       "pmf_required": False, "last_seen_age_s": age})


def inv_end(n):
    return json.dumps({"protocol_version": 1, "message_type": "inventory", "timestamp": 2,
                       "inventory": "ap_end", "ap_count": n, "evictions": 0})


class ReceiverTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        receiver.DB_PATH = os.path.join(self.tmp, "t.sqlite3")
        self.conn = receiver.db_connect()
        self.client = FakeClient()
        self.guard = receiver.Guard({"sensor_id": "t", "baseline_hours": 48}, self.conn, self.client)

    def tearDown(self):
        self.conn.close()

    def feed(self, *lines):
        for line in lines:
            self.guard.handle_line(line)

    def finish_baseline(self):
        receiver.meta_set(self.conn, "baseline_started", 0)  # long ago
        self.assertTrue(self.guard.baseline_complete())

    def test_inventory_enrols_aps_and_counts(self):
        self.feed(inv("AA:BB:CC:00:00:01"), inv("AA:BB:CC:00:00:02", hidden=True), inv_end(2))
        rows = self.conn.execute("SELECT * FROM aps ORDER BY bssid").fetchall()
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[0]["auth"], "WPA2")
        self.assertEqual(rows[1]["hidden"], 1)
        self.assertEqual(self.guard.network_count, 2)
        self.assertNotEqual(self.guard.last_scan, None)
        self.assertTrue(all(r["trusted"] == 1 for r in rows))   # learning period: baseline

    def test_stale_entries_are_not_sightings(self):
        self.feed(inv("AA:BB:CC:00:00:03", age=4000), inv_end(1))
        self.assertEqual(self.conn.execute("SELECT COUNT(*) FROM aps").fetchone()[0], 0)

    def test_sightings_count_reports_not_rows(self):
        self.feed(inv("AA:BB:CC:00:00:04"), inv("AA:BB:CC:00:00:04"), inv_end(1))
        self.assertEqual(self.conn.execute("SELECT sightings FROM aps").fetchone()[0], 1)
        self.feed(inv("AA:BB:CC:00:00:04"), inv_end(1))
        self.assertEqual(self.conn.execute("SELECT sightings FROM aps").fetchone()[0], 2)

    def test_new_bssid_after_baseline_needs_two_reports(self):
        self.finish_baseline()
        self.feed(inv("AA:BB:CC:00:00:05", ssid="Cafe"), inv_end(1))
        self.assertEqual(self.client.topics("/events"), [])
        self.feed(inv("AA:BB:CC:00:00:05", ssid="Cafe"), inv_end(1))
        events = self.client.topics("/events")
        self.assertEqual([e["event"] for e in events], ["new_bssid:AA:BB:CC:00:00:05"])

    def test_auth_downgrade_is_high_severity(self):
        self.feed(inv("AA:BB:CC:00:00:06", security="WPA2"), inv_end(1))
        self.feed(inv("AA:BB:CC:00:00:06", security="OPEN"), inv_end(1))
        severities = [e["severity"] for e in self.client.topics("/events") if e["event"].startswith("auth_change")]
        self.assertEqual(severities, ["high"])

    def test_wrong_protocol_version_is_ignored(self):
        bad = json.loads(inv("AA:BB:CC:00:00:07"))
        bad["protocol_version"] = 2
        self.feed(json.dumps(bad))
        self.assertEqual(self.conn.execute("SELECT COUNT(*) FROM aps").fetchone()[0], 0)

    def test_c5_entities_and_state(self):
        self.feed(json.dumps({"protocol_version": 1, "message_type": "status", "status": "boot",
                              "firmware_version": "0.2.0", "chip_model": "ESP32-C5", "reset_reason": "power_on"}))
        self.feed(json.dumps({"protocol_version": 1, "message_type": "diagnostic", "diagnostic": "wifi_coverage",
                              "expected_cycle_ms": 24000, "dwell_ms_config": 2000,
                              "wifi": {"deauth": 3, "dropped_queue_full": 1, "dropped_bad": 0, "parse_errors": 1,
                                       "frames_seen": 10}}))
        self.feed(json.dumps({"protocol_version": 1, "message_type": "telemetry", "status": "heartbeat",
                              "uptime_s": 60, "free_heap_bytes": 180000,
                              "wifi": {"deauth": 3, "dropped_queue_full": 1, "dropped_bad": 0, "parse_errors": 1}}))
        self.guard.service_republish()
        state = self.client.topics("/state")[-1]
        self.assertEqual(state["deauth_frames"], 3)
        self.assertEqual(state["frames_dropped"], 2)
        self.assertEqual(state["channel_duty_percent"], 8.3)
        self.assertEqual(state["sensor_online"], "ON")
        keys = {t.split("/")[-2] for t, _ in self.client.published if t.startswith("homeassistant/sensor/")}
        self.assertIn("deauth_frames", keys)
        self.assertIn("firmware_version", keys)

    def test_message_without_message_type_is_ignored(self):
        self.feed(json.dumps({"type": "observation", "bssid": "AA:BB:CC:00:00:08", "ssid": "Old", "auth": "WPA2",
                              "channel": 1, "rssi": -50, "scan_id": 1}))
        self.assertEqual(self.conn.execute("SELECT COUNT(*) FROM aps").fetchone()[0], 0)
        self.assertEqual(self.guard.bad_lines, 1)

    def deauth(self, count, src="AA:BB:CC:00:00:10", dst="AA:BB:CC:00:00:11", bssid="AA:BB:CC:00:00:10",
               protected=False, frame="deauth"):
        return json.dumps({"protocol_version": 1, "message_type": "event", "event": "wifi.deauth.summary",
                           "frame": frame, "src": src, "dst": dst, "bssid": bssid, "count": count,
                           "reason": 7, "channel": 36, "protected": protected})

    def event_names(self):
        return [e["event"] for e in self.client.topics("/events")]

    def test_deauth_burst_threshold(self):
        self.feed(self.deauth(9))
        self.assertEqual(self.event_names(), [])
        self.feed(self.deauth(10))
        self.assertEqual(self.event_names(), ["deauth_burst:AA:BB:CC:00:00:10:AA:BB:CC:00:00:11"])
        self.assertEqual(self.client.topics("/events")[0]["severity"], "warning")

    def test_deauth_burst_is_high_when_large(self):
        self.feed(self.deauth(30))
        self.assertEqual(self.client.topics("/events")[0]["severity"], "high")

    def test_deauth_broadcast_and_coverage_note(self):
        self.guard.c5["channel_duty_percent"] = 8.3
        self.feed(self.deauth(3, dst="FF:FF:FF:FF:FF:FF"))
        ev = self.client.topics("/events")
        self.assertEqual([e["event"] for e in ev], ["deauth_broadcast:AA:BB:CC:00:00:10"])
        self.assertIn("8.3%", ev[0]["message"])

    def test_protected_deauth_is_not_an_attack_signal(self):
        self.feed(self.deauth(500, protected=True))
        self.assertEqual(self.event_names(), [])

    def test_deauth_of_baseline_ap_is_named(self):
        self.feed(inv("AA:BB:CC:00:00:10", ssid="Home"), inv_end(1))
        self.finish_baseline()
        self.feed(self.deauth(12))
        self.assertIn("Home", self.client.topics("/events")[0]["message"])

    def test_deauth_overflow_flood(self):
        over = lambda n: json.dumps({"protocol_version": 1, "message_type": "event",
                                     "event": "wifi.deauth.overflow", "count": n})
        self.feed(over(19))
        self.assertEqual(self.event_names(), [])
        self.feed(over(20))
        self.assertEqual(self.event_names(), ["deauth_flood"])

    def test_bad_deauth_summaries_are_ignored(self):
        self.feed(self.deauth(50, src="zz"), self.deauth(-5), self.deauth("x"))
        self.assertEqual(self.event_names(), [])

    def test_discovery_payloads_are_well_formed(self):
        self.feed(json.dumps({"protocol_version": 1, "message_type": "telemetry", "status": "heartbeat",
                              "uptime_s": 1, "free_heap_bytes": 1000}))
        self.guard.on_mqtt_connect()   # what paho's on_connect triggers: availability + a republish request
        self.guard.service_republish()
        configs = [(t, json.loads(p)) for t, p in self.client.published if t.startswith("homeassistant/sensor/")]
        self.assertEqual(len(configs), 13)
        ids = [c["unique_id"] for _, c in configs]
        self.assertEqual(len(ids), len(set(ids)))
        state_topic = self.guard.topic + "/state"
        for topic, c in configs:
            self.assertTrue(topic.endswith("/config"))
            for key in ("name", "unique_id", "state_topic", "value_template", "availability_topic", "device"):
                self.assertIn(key, c)
            self.assertEqual(c["state_topic"], state_topic)
            self.assertEqual(c["default_entity_id"], "sensor.t_" + topic.split("/")[-2])
            self.assertTrue(c["has_entity_name"])
            self.assertEqual(c["device"]["identifiers"], ["t"])
            self.assertEqual(c["device"]["model"], "ESP32-C5 passive Wi-Fi sensor")
        retained = [t for t, _ in self.client.published]
        self.assertIn(self.guard.availability_topic, retained)

    def test_alert_stats_for_the_dashboard(self):
        self.feed(inv("AA:BB:CC:00:00:20", security="OPEN"), inv_end(1))
        state = self.client.topics("/state")[-1]
        self.assertEqual(state["open_networks"], 1)
        self.assertEqual(state["alerts_24h"], 0)
        self.assertEqual(state["last_alert"], "none")
        self.feed(self.deauth(40))
        state = self.client.topics("/state")[-1]      # published when the alert happened, not at the next heartbeat
        self.assertEqual(state["alerts_24h"], 1)
        self.assertIn("40 unprotected", state["last_alert"])
        self.assertLessEqual(len(state["last_alert"]), 240)

    def test_hidden_network_revealing_its_name_is_not_a_change(self):
        self.feed(inv("AA:BB:CC:00:00:30", hidden=True), inv_end(1))
        self.feed(inv("AA:BB:CC:00:00:30", ssid="Revealed"), inv_end(1))
        self.assertEqual([e for e in self.event_names() if e.startswith("ssid_change")], [])

    def test_renamed_network_is_a_change(self):
        self.feed(inv("AA:BB:CC:00:00:31", ssid="Before"), inv_end(1))
        self.feed(inv("AA:BB:CC:00:00:31", ssid="After"), inv_end(1))
        self.assertEqual(len([e for e in self.event_names() if e.startswith("ssid_change")]), 1)

    def test_silent_serial_port_is_reopened(self):
        opens = []

        class SilentPort:
            def __init__(self, *a, **k):
                opens.append(1)
            def __enter__(self):
                return self
            def __exit__(self, *a):
                return False
            def readline(self, n=-1):
                time.sleep(0.01)
                return b""

        class FakeStop:   # stands in for the module's threading.Event: stops after three opens, never really waits
            def is_set(self):
                return len(opens) >= 3
            def wait(self, t=None):
                time.sleep(0.005)
                return self.is_set()
            def set(self):
                pass

        saved = (receiver.serial.Serial, receiver.stop_event, receiver.SERIAL_SILENCE_SECONDS)
        receiver.serial.Serial, receiver.stop_event, receiver.SERIAL_SILENCE_SECONDS = SilentPort, FakeStop(), 0.05
        try:
            self.guard.opts["device"] = "COM_TEST"
            self.guard.run()
        finally:
            receiver.serial.Serial, receiver.stop_event, receiver.SERIAL_SILENCE_SECONDS = saved
        self.assertEqual(len(opens), 3)

    def test_no_stale_scan_alert_right_after_the_sensor_boots(self):
        # the sensor was unplugged for 15 minutes; the old last-scan time must not count against the freshly booted sensor
        self.guard.last_scan_time = time.time() - 934
        self.feed(json.dumps({"protocol_version": 1, "message_type": "status", "status": "boot", "firmware_version": "0.3.0", "chip_model": "esp32c5", "reset_reason": "usb"}))
        self.guard._check_scan_stale()
        self.assertEqual([e for e in self.event_names() if e == "scan_stale"], [])

    def test_alive_but_blind_sensor_still_raises_scan_stale(self):
        self.feed(json.dumps({"protocol_version": 1, "message_type": "status", "status": "boot", "firmware_version": "0.3.0", "chip_model": "esp32c5", "reset_reason": "usb"}))
        self.guard.last_scan_time = time.time() - 200   # heartbeat is fresh, but no inventory for 200 s
        self.guard._check_scan_stale()
        self.assertEqual([e for e in self.event_names() if e == "scan_stale"], ["scan_stale"])
    def test_hostile_input_does_not_raise(self):
        self.feed("{", "[]", "null", json.dumps({"message_type": 5, "protocol_version": 1}),
                  json.dumps({"protocol_version": 1, "message_type": "inventory", "inventory": "ap", "bssid": 7}),
                  json.dumps({"protocol_version": 1, "message_type": "telemetry", "wifi": "x"}),
                  json.dumps({"protocol_version": 1, "message_type": "diagnostic", "diagnostic": "wifi_coverage",
                              "expected_cycle_ms": 0}))
        self.assertEqual(self.conn.execute("SELECT COUNT(*) FROM aps").fetchone()[0], 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
