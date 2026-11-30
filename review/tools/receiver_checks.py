"""Behaviour checks for ha_addon/wifi_guard/receiver.py, run offline (fake MQTT client, temporary database).

    pip install pyserial paho-mqtt==2.1.0
    python receiver_checks.py

Each line says PASS or FAIL for the behaviour the README describes or a robust receiver needs. On the
2026-11-28 draft five checks FAIL (they are the findings in REVIEW.md); after the receiver is fixed all
should PASS. The input is synthetic: no real network names are used.
"""

import json
import logging
import os
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "ha_addon" / "wifi_guard"))
logging.disable(logging.CRITICAL)
import receiver as R  # noqa: E402


class FakeClient:
    def __init__(self, connected=True):
        self.connected, self.sent = connected, []

    def is_connected(self):
        return self.connected

    def publish(self, topic, payload, qos=0, retain=False):
        try:
            body = json.loads(payload)
        except ValueError:
            body = payload   # plain-text topics such as availability
        self.sent.append((topic, body, retain))

    def subscribe(self, topic, qos=0):
        self.subscribed = getattr(self, 'subscribed', []) + [topic]


def fresh(connected=True):
    R.DB_PATH = os.path.join(tempfile.mkdtemp(), "t.sqlite3")
    client, conn = FakeClient(connected), R.db_connect()
    return R.Guard({"sensor_id": "wifi_guard_01", "baseline_hours": 1}, conn, client), client, conn


def obs(scan, bssid, ssid, auth="WPA2", channel=6, rssi=-60, hidden=False):
    return json.dumps({"type": "observation", "scan_id": scan, "ssid": ssid, "bssid": bssid,
                       "channel": channel, "rssi": rssi, "auth": auth, "hidden": hidden})


def end_learning(g):
    R.meta_set(g.conn, "baseline_started", time.time() - 7200)
    g.conn.commit()


results = []


def check(name, ok):
    results.append(ok)
    print(("PASS  " if ok else "FAIL  ") + name)


# a small home: one router, a mesh pair advertising the same name, a hidden open printer
HOME = [obs(1, "AA:00:00:00:00:01", "HomeNet"), obs(1, "AA:00:00:00:00:02", "HomeNet", channel=11),
        obs(1, "AA:00:00:00:00:03", "", auth="OPEN", hidden=True)]

g, c, conn = fresh()
for line in HOME:
    g.handle_line(line)
end_learning(g)
g._publish_state()
state = [p for t, p, r in c.sent if t.endswith("/state")][-1]
check("unknown_count is 0 when everything seen was in the baseline", state["unknown_count"] == 0)

for line in HOME:
    g.handle_line(line)
kinds = {k.split(":")[0] for (k,) in conn.execute("SELECT event_key FROM events")}
check("no event for networks that were all enrolled during learning", kinds == set())

g.handle_line(obs(2, "DE:AD:BE:EF:00:01", "BrandNew"))
check("a new BSSID seen in ONE scan raises nothing (README: needs two distinct scans)",
      conn.execute("SELECT COUNT(*) FROM events WHERE event_key LIKE 'new_bssid:%'").fetchone()[0] == 0)
g.handle_line(obs(3, "DE:AD:BE:EF:00:01", "BrandNew"))
check("... and does raise an event once a second scan sees it",
      conn.execute("SELECT COUNT(*) FROM events WHERE event_key LIKE 'new_bssid:%'").fetchone()[0] == 1)

survived = True
for bad in ("123", "[]", "null", '"text"', '{"type":"scan_complete","network_count":"many"}',
            '{"type":"observation","bssid":"AA:BB:CC:DD:EE:FF","channel":"x","rssi":-50}'):
    try:
        g.handle_line(bad)
    except Exception:
        survived = False
check("malformed or hostile serial lines never raise out of handle_line", survived)

g2, c2, _ = fresh(connected=False)
c2.connected = True           # the broker accepts the connection some time after the Guard was created
g2.on_mqtt_connect()          # what the MQTT on_connect callback does
g2.service_republish()        # the main loop serves the request (database access stays in that thread)
topics = [t for t, p, r in c2.sent]
check("MQTT discovery (5 entities), availability and state are published when the connection comes up",
      sum(t.startswith("homeassistant/sensor/") for t in topics) == 5
      and "wifi_guard/wifi_guard_01/availability" in topics and "wifi_guard/wifi_guard_01/state" in topics)
check("every discovered entity carries the availability topic",
      all(p.get("availability_topic") == "wifi_guard/wifi_guard_01/availability"
          for t, p, r in c2.sent if t.startswith("homeassistant/sensor/")))

# a baseline AP that turns OPEN is an auth change; an OPEN AP outside the baseline is reported; a baseline OPEN AP is not
g3, c3, conn3 = fresh()
for line in HOME:
    g3.handle_line(line)
end_learning(g3)
g3.handle_line(obs(5, "AA:00:00:00:00:01", "HomeNet", auth="OPEN"))
g3.handle_line(obs(5, "AA:00:00:00:00:03", "", auth="OPEN", hidden=True))
keys = [k for (k,) in conn3.execute("SELECT event_key FROM events")]
check("a baseline AP that changes to OPEN raises auth_change", any(k.startswith("auth_change:AA:00:00:00:00:01") for k in keys))
check("a baseline OPEN AP (hidden printer) raises no open_ap event", not any(k.startswith("open_ap:AA:00:00:00:00:03") for k in keys))
g3.handle_line(obs(6, "BB:00:00:00:00:09", "Cafe", auth="OPEN"))
g3.handle_line(obs(7, "BB:00:00:00:00:09", "Cafe", auth="OPEN"))
check("a new OPEN AP outside the baseline raises open_ap",
      conn3.execute("SELECT COUNT(*) FROM events WHERE event_key LIKE 'open_ap:BB:%'").fetchone()[0] == 1)

# alive and blind: heartbeats without any completed scan
g4, c4, conn4 = fresh()
g4.last_heartbeat = time.time()
g4.last_scan_time = time.time() - (R.SCAN_STALE_SECONDS + 10)
g4._check_scan_stale()
check("heartbeats without a completed scan raise scan_stale",
      conn4.execute("SELECT COUNT(*) FROM events WHERE event_key='scan_stale'").fetchone()[0] == 1)

# a database written by the first version (baseline done, nothing trusted) is upgraded on start
R.DB_PATH = os.path.join(tempfile.mkdtemp(), "old.sqlite3")
old = R.db_connect()
R.meta_set(old, "baseline_started", time.time() - 10 * 3600)
R.meta_set(old, "baseline_complete", "1")
old.execute("INSERT INTO aps(bssid,ssid,first_seen,last_seen,sightings,trusted) VALUES('AA:00:00:00:00:01','Old','2000-01-01T00:00:00+00:00','2000-01-01T00:00:00+00:00',3,0)")
old.commit()
R.Guard({"sensor_id": "wifi_guard_01", "baseline_hours": 1}, old, FakeClient())
check("a database from the first version gets its baseline APs marked trusted",
      old.execute("SELECT trusted FROM aps").fetchone()[0] == 1)

print(f"\n{sum(results)}/{len(results)} checks pass")
sys.exit(0 if all(results) else 1)
