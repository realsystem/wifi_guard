"""End to end: the receiver's own run() loop reads the real board over USB; MQTT is a fake client, the database is temporary.
    python live_e2e.py COM3 100
"""
import json, logging, os, sys, tempfile, threading, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "ha_addon" / "wifi_guard"))
import receiver as R

class Cap(logging.Handler):
    def __init__(self): super().__init__(); self.lines = []
    def emit(self, r): self.lines.append(f"{r.levelname} {r.getMessage()}")
cap = Cap(); R.log.addHandler(cap); R.log.setLevel(logging.INFO); R.log.propagate = False

class Fake:
    def __init__(self): self.sent = []; self.topics = []
    def is_connected(self): return True
    def subscribe(self, t, qos=0): self.topics.append(t)
    def publish(self, topic, payload, qos=0, retain=False): self.sent.append((topic, payload))

port, secs = sys.argv[1], int(sys.argv[2])
R.DB_PATH = os.path.join(tempfile.mkdtemp(), "e2e.sqlite3")
conn, client = R.db_connect(), Fake()
g = R.Guard({"device": port, "sensor_id": "wifi_guard_01", "baseline_hours": 1}, conn, client)
g.on_mqtt_connect()
threading.Timer(secs, R.stop_event.set).start()
g.run()
states = [json.loads(p) for t, p in client.sent if t.endswith("/state") and p.startswith("{")]
last = states[-1]
aps = conn.execute("SELECT COUNT(*) FROM aps").fetchone()[0]
trusted = conn.execute("SELECT COUNT(*) FROM aps WHERE trusted=1").fetchone()[0]
events = [r[0] for r in conn.execute("SELECT event_key FROM events")]
print("serial connected:", any("Serial connected" in l for l in cap.lines))
print("boot line seen by the receiver:", any(l.startswith("INFO Sensor boot") for l in cap.lines))
print("scans completed:", sum(1 for l in cap.lines if "complete:" in l and "Scan" in l), "|", [l.split("complete: ")[1] for l in cap.lines if "Scan" in l and "complete:" in l])
print(f"APs enrolled: {aps} (trusted {trusted}) | events: {events or 'none'}")
print("last state:", {k: last[k] for k in ("network_count", "unknown_count", "sensor_online", "baseline")}, "| last_scan:", last["last_scan"][:19])
print("warnings/errors logged:", [l for l in cap.lines if l.startswith(("WARNING", "ERROR"))][:4] or "none besides the learning notice")
print("discovery published:", sum(1 for t, p in client.sent if t.startswith("homeassistant/sensor/")), "of 5 | availability:", [p for t, p in client.sent if t.endswith("/availability")][:1])
