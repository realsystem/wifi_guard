#!/usr/bin/env python3
"""Tests for the receiver's ESP32-C5 protocol handling and for ESP8266 compatibility.
Synthetic messages only. serial and paho are stubbed, so this runs anywhere: python test_receiver.py"""

import json
import os
import sys
import tempfile
import types
import unittest

for name in ("serial", "paho", "paho.mqtt", "paho.mqtt.client"):
    sys.modules[name] = types.ModuleType(name)
sys.modules["serial"].SerialException = OSError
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
        self.assertFalse(self.guard.c5_seen)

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

    def test_esp8266_messages_still_work_and_add_no_c5_entities(self):
        self.feed(json.dumps({"type": "observation", "bssid": "AA:BB:CC:00:00:08", "ssid": "Old", "auth": "WPA2",
                              "channel": 1, "rssi": -50, "scan_id": 1}))
        self.feed(json.dumps({"type": "scan_complete", "scan_id": 1, "network_count": 1}))
        self.guard.service_republish()
        self.assertEqual(self.conn.execute("SELECT COUNT(*) FROM aps").fetchone()[0], 1)
        self.assertFalse(self.guard.c5_seen)
        self.assertNotIn("deauth_frames", " ".join(t for t, _ in self.client.published))

    def test_hostile_input_does_not_raise(self):
        self.feed("{", "[]", "null", json.dumps({"message_type": 5, "protocol_version": 1}),
                  json.dumps({"protocol_version": 1, "message_type": "inventory", "inventory": "ap", "bssid": 7}),
                  json.dumps({"protocol_version": 1, "message_type": "telemetry", "wifi": "x"}),
                  json.dumps({"protocol_version": 1, "message_type": "diagnostic", "diagnostic": "wifi_coverage",
                              "expected_cycle_ms": 0}))
        self.assertEqual(self.conn.execute("SELECT COUNT(*) FROM aps").fetchone()[0], 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
