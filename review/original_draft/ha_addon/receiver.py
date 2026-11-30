#!/usr/bin/env python3
"""Wi-Fi Guard serial receiver, SQLite inventory, simple baseline detector, MQTT discovery."""

import json
import logging
import os
import signal
import sqlite3
import sys
import threading
import time
from datetime import datetime, timezone

import serial
import paho.mqtt.client as mqtt

OPTIONS_PATH = "/data/options.json"
DB_PATH = "/data/wifi_guard.sqlite3"
BASE = "wifi_guard"
HEARTBEAT_TIMEOUT = 75
ALERT_COOLDOWN = 3600

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s %(levelname)s [wifi_guard] %(message)s",
)
log = logging.getLogger("wifi_guard")
stop_event = threading.Event()


def utc_now():
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def load_options():
    with open(OPTIONS_PATH, "r", encoding="utf-8") as f:
        opts = json.load(f)
    if not opts.get("device"):
        raise RuntimeError("No serial device selected in add-on configuration")
    return opts


def db_connect():
    conn = sqlite3.connect(DB_PATH, timeout=20)
    conn.row_factory = sqlite3.Row
    conn.execute("PRAGMA journal_mode=WAL")
    conn.execute("PRAGMA foreign_keys=ON")
    conn.executescript("""
    CREATE TABLE IF NOT EXISTS metadata (
      key TEXT PRIMARY KEY, value TEXT NOT NULL
    );
    CREATE TABLE IF NOT EXISTS aps (
      bssid TEXT PRIMARY KEY,
      ssid TEXT NOT NULL,
      channel INTEGER,
      auth TEXT,
      hidden INTEGER NOT NULL DEFAULT 0,
      first_seen TEXT NOT NULL,
      last_seen TEXT NOT NULL,
      last_scan_id INTEGER,
      sightings INTEGER NOT NULL DEFAULT 0,
      trusted INTEGER NOT NULL DEFAULT 0
    );
    CREATE TABLE IF NOT EXISTS events (
      id INTEGER PRIMARY KEY AUTOINCREMENT,
      event_key TEXT NOT NULL,
      severity TEXT NOT NULL,
      message TEXT NOT NULL,
      bssid TEXT,
      created_at TEXT NOT NULL
    );
    CREATE INDEX IF NOT EXISTS idx_events_created ON events(created_at);
    """)
    return conn


def meta_get(conn, key, default=None):
    row = conn.execute("SELECT value FROM metadata WHERE key=?", (key,)).fetchone()
    return row["value"] if row else default


def meta_set(conn, key, value):
    conn.execute(
        "INSERT INTO metadata(key,value) VALUES(?,?) "
        "ON CONFLICT(key) DO UPDATE SET value=excluded.value",
        (key, str(value)),
    )


def publish_json(client, topic, payload, retain=False):
    if client and client.is_connected():
        client.publish(topic, json.dumps(payload, separators=(",", ":")),
                       qos=1, retain=retain)


class Guard:
    def __init__(self, opts, conn, client):
        self.opts = opts
        self.conn = conn
        self.client = client
        self.sensor_id = opts.get("sensor_id", "wifi_guard_01")
        self.topic = f"{BASE}/{self.sensor_id}"
        self.last_heartbeat = 0
        self.last_scan = None
        self.current_scan = {}
        self.unknown_count = 0
        self.network_count = 0
        self.baseline_hours = max(1, min(720, int(opts.get("baseline_hours", 48))))
        self.cooldowns = {}
        self._initialize_baseline()
        self._publish_discovery()

    def _initialize_baseline(self):
        started = meta_get(self.conn, "baseline_started")
        if not started:
            now = time.time()
            meta_set(self.conn, "baseline_started", now)
            meta_set(self.conn, "baseline_complete", "0")
            log.warning(
                "Baseline learning started. Keep the RF environment in a known "
                "state for %s hours; review enrolled APs afterward.",
                self.baseline_hours,
            )
        self.conn.commit()

    def baseline_complete(self):
        started = float(meta_get(self.conn, "baseline_started", time.time()))
        complete = meta_get(self.conn, "baseline_complete", "0") == "1"
        if not complete and time.time() - started >= self.baseline_hours * 3600:
            meta_set(self.conn, "baseline_complete", "1")
            self.conn.commit()
            log.warning("Baseline learning period complete.")
            self._publish_state()
            return True
        return complete

    def _publish_discovery(self):
        device = {
            "identifiers": [self.sensor_id],
            "name": "Wi-Fi Guard",
            "manufacturer": "DIY",
            "model": "ESP8266 passive Wi-Fi sensor",
        }
        entities = [
            ("network_count", "Networks observed", "wifi", "measurement"),
            ("unknown_count", "Unclassified BSSIDs", "alert", "measurement"),
            ("last_scan", "Last completed scan", "clock-outline", None),
            ("sensor_online", "Sensor online", "check-network-outline", None),
            ("baseline", "Baseline status", "shield-check", None),
        ]
        for key, name, icon, state_class in entities:
            config = {
                "name": name,
                "unique_id": f"{self.sensor_id}_{key}",
                "state_topic": f"{self.topic}/state",
                "value_template": "{{ value_json." + key + " }}",
                "json_attributes_topic": f"{self.topic}/state",
                "device": device,
                "icon": "mdi:" + icon,
            }
            if state_class:
                config["state_class"] = state_class
            if key in ("network_count", "unknown_count"):
                config["unit_of_measurement"] = "networks" if key == "network_count" else "APs"
            publish_json(self.client, f"homeassistant/sensor/{self.sensor_id}/{key}/config",
                         config, retain=True)
        # Events are published separately for automation and audit history.
        log.info("Published Home Assistant MQTT discovery configuration.")

    def _event(self, key, severity, message, bssid=None):
        now = time.time()
        if now - self.cooldowns.get(key, 0) < ALERT_COOLDOWN:
            return
        self.cooldowns[key] = now
        created = utc_now()
        self.conn.execute(
            "INSERT INTO events(event_key,severity,message,bssid,created_at) "
            "VALUES(?,?,?,?,?)", (key, severity, message, bssid, created)
        )
        self.conn.commit()
        payload = {
            "sensor": self.sensor_id,
            "event": key,
            "severity": severity,
            "message": message,
            "bssid": bssid,
            "timestamp": created,
        }
        publish_json(self.client, f"{self.topic}/events", payload)
        log.warning("EVENT %s: %s", severity, message)

    def handle_observation(self, msg):
        bssid = str(msg.get("bssid", "")).upper()
        if len(bssid) != 17 or bssid.count(":") != 5:
            return
        ssid = str(msg.get("ssid", ""))[:32]
        auth = str(msg.get("auth", "UNKNOWN")).upper()
        channel = int(msg.get("channel", 0))
        rssi = int(msg.get("rssi", -127))
        hidden = 1 if msg.get("hidden") else 0
        scan_id = int(msg.get("scan_id", -1))
        now = utc_now()

        old = self.conn.execute("SELECT * FROM aps WHERE bssid=?", (bssid,)).fetchone()
        if old is None:
            self.conn.execute(
                "INSERT INTO aps(bssid,ssid,channel,auth,hidden,first_seen,last_seen,"
                "last_scan_id,sightings,trusted) VALUES(?,?,?,?,?,?,?,?,?,0)",
                (bssid, ssid, channel, auth, hidden, now, now, scan_id, 1),
            )
            learning = not self.baseline_complete()
            if learning:
                log.info("Baseline AP enrolled: %s (%s)", ssid or "<hidden>", bssid)
            else:
                self._event(
                    f"new_bssid:{bssid}", "warning",
                    f"New BSSID observed: {ssid or '<hidden>'} ({bssid}), "
                    f"channel {channel}, {rssi} dBm. Confirm after another scan.",
                    bssid,
                )
        else:
            sightings = old["sightings"] + (1 if old["last_scan_id"] != scan_id else 0)
            self.conn.execute(
                "UPDATE aps SET ssid=?,channel=?,auth=?,hidden=?,last_seen=?,"
                "last_scan_id=?,sightings=? WHERE bssid=?",
                (ssid, channel, auth, hidden, now, scan_id, sightings, bssid),
            )

            if old["auth"] and old["auth"] != auth:
                self._event(
                    f"auth_change:{bssid}:{auth}", "high",
                    f"Advertised authentication changed for {bssid}: "
                    f"{old['auth']} -> {auth}. Verify router configuration.",
                    bssid,
                )

            if old["ssid"] != ssid and ssid:
                self._event(
                    f"ssid_change:{bssid}:{ssid}", "warning",
                    f"SSID changed for known BSSID {bssid}: "
                    f"{old['ssid'] or '<hidden>'} -> {ssid}.",
                    bssid,
                )

        # Same visible SSID, different BSSID: report as a clue, not a verdict.
        if ssid:
            sibling = self.conn.execute(
                "SELECT bssid FROM aps WHERE ssid=? AND bssid<>? LIMIT 1",
                (ssid, bssid),
            ).fetchone()
            if sibling:
                known = self.conn.execute(
                    "SELECT trusted FROM aps WHERE bssid=?", (bssid,)
                ).fetchone()
                if known and not known["trusted"] and self.baseline_complete():
                    self._event(
                        f"ssid_collision:{ssid}:{bssid}", "warning",
                        f"SSID {ssid!r} is also advertised by another BSSID "
                        f"({sibling['bssid']}); this can be normal mesh/guest/AP behavior.",
                        bssid,
                    )

        if auth == "OPEN" and self.baseline_complete():
            self._event(
                f"open_ap:{bssid}", "warning",
                f"Open (unencrypted) AP observed: {ssid or '<hidden>'} ({bssid}).",
                bssid,
            )

        self.conn.commit()

    def handle_line(self, line):
        try:
            msg = json.loads(line)
        except (json.JSONDecodeError, TypeError):
            log.debug("Ignoring non-JSON serial line: %r", line[:120])
            return
        kind = msg.get("type")
        if kind == "heartbeat":
            self.last_heartbeat = time.time()
            self._publish_state()
        elif kind == "boot":
            log.info("Sensor boot: %s", msg)
            self.last_heartbeat = time.time()
        elif kind == "observation":
            self.last_heartbeat = time.time()
            self.handle_observation(msg)
        elif kind == "scan_complete":
            self.last_heartbeat = time.time()
            self.last_scan = utc_now()
            self.network_count = int(msg.get("network_count", 0))
            self._publish_state()
            log.info("Scan %s complete: %s APs", msg.get("scan_id"), self.network_count)
        elif kind == "error":
            self._event(
                f"firmware_error:{msg.get('message','unknown')}", "warning",
                f"ESP8266 firmware reported: {msg.get('message','unknown')}",
            )

    def _publish_state(self):
        self.baseline_complete()
        total = self.conn.execute("SELECT COUNT(*) AS n FROM aps").fetchone()["n"]
        unknown = 0
        if self.baseline_complete():
            unknown = self.conn.execute(
                "SELECT COUNT(*) AS n FROM aps WHERE trusted=0 "
                "AND first_seen >= (SELECT value FROM metadata WHERE key='baseline_started')",
            ).fetchone()["n"]
        online = bool(self.last_heartbeat and
                      time.time() - self.last_heartbeat < HEARTBEAT_TIMEOUT)
        state = {
            "network_count": int(total),
            "unknown_count": int(unknown),
            "last_scan": self.last_scan or "never",
            "sensor_online": "ON" if online else "OFF",
            "baseline": "complete" if self.baseline_complete() else "learning",
            "last_heartbeat": utc_now() if online else "stale",
        }
        publish_json(self.client, f"{self.topic}/state", state, retain=True)

    def run(self):
        device = self.opts["device"]
        baud = 115200
        while not stop_event.is_set():
            try:
                log.info("Opening serial device %s at %s baud", device, baud)
                with serial.Serial(device, baudrate=baud, timeout=1) as ser:
                    log.info("Serial connected: %s", device)
                    while not stop_event.is_set():
                        raw = ser.readline()
                        if raw:
                            self.handle_line(raw.decode("utf-8", errors="replace").strip())
                        if self.last_heartbeat and time.time() - self.last_heartbeat >= HEARTBEAT_TIMEOUT:
                            self._publish_state()
                        self.baseline_complete()
            except (serial.SerialException, OSError) as exc:
                log.error("Serial unavailable: %s; retrying in 5 seconds", exc)
                self._publish_state()
                stop_event.wait(5)


def main():
    opts = load_options()
    conn = db_connect()

    mqtt_client = mqtt.Client(
        mqtt.CallbackAPIVersion.VERSION2,
        client_id=f"wifi-guard-{opts.get('sensor_id','sensor')}",
    )
    mqtt_client.will_set(
        f"{BASE}/{opts.get('sensor_id','wifi_guard_01')}/state",
        json.dumps({"sensor_online": "OFF"}),
        qos=1,
        retain=True,
    )
    username = opts.get("mqtt_username", "")
    password = opts.get("mqtt_password", "")
    if username:
        mqtt_client.username_pw_set(username, password)
    mqtt_client.connect(opts.get("mqtt_host", "core-mosquitto"),
                        int(opts.get("mqtt_port", 1883)), keepalive=60)
    mqtt_client.loop_start()

    guard = Guard(opts, conn, mqtt_client)

    def shutdown(_sig, _frame):
        stop_event.set()

    signal.signal(signal.SIGTERM, shutdown)
    signal.signal(signal.SIGINT, shutdown)

    try:
        guard.run()
    finally:
        try:
            guard._publish_state()
            mqtt_client.loop_stop()
            mqtt_client.disconnect()
        except Exception:
            pass
        conn.close()


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        log.exception("Fatal startup error: %s", exc)
        sys.exit(1)
