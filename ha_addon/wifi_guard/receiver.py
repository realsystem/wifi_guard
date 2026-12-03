#!/usr/bin/env python3
"""Wi-Fi Guard serial receiver, SQLite inventory, simple baseline detector, MQTT discovery."""

import json
import logging
import os
import re
import signal
import sqlite3
import sys
import threading
import time
from datetime import datetime, timedelta, timezone

import serial
import paho.mqtt.client as mqtt

# the add-on supervisor provides these paths; WG_OPTIONS_PATH / WG_DB_PATH let the same program run on a PC instead
OPTIONS_PATH = os.environ.get("WG_OPTIONS_PATH", "/data/options.json")
DB_PATH = os.environ.get("WG_DB_PATH", "/data/wifi_guard.sqlite3")
BASE = "wifi_guard"
HEARTBEAT_TIMEOUT = 75
SCAN_STALE_SECONDS = 150     # heartbeats keep coming but no scan completed: the sensor is alive and blind
ALERT_COOLDOWN = 3600
CONFIRM_SCANS = 2            # a new BSSID is reported once it has been seen in this many distinct scans
EVENT_RETENTION_DAYS = 90
MAX_LINE_BYTES = 4096
SERIAL_SILENCE_SECONDS = 90  # the sensor reports every 30 s (heartbeat) and every 24 s (coverage)
DEAUTH_BURST_COUNT = 10      # unprotected frames from one sender to one receiver within one hop cycle
DEAUTH_BURST_HIGH_COUNT = 30  # at this size it is no longer plausible as normal rejection traffic
DEAUTH_BROADCAST_COUNT = 3  # to everyone: a few are already unusual
DEAUTH_OVERFLOW_COUNT = 20   # frames beyond the sensor's 16 tracked pairs in one cycle
C5_PROTOCOL_VERSION = 1
C5_MAX_SIGHTING_AGE_S = 300  # an inventory entry not heard for this long is not a fresh sighting
# The state message used to go out with every heartbeat (30 s) and every inventory report (60 s), and each one made Home Assistant
# write several sensor states (last scan, free heap, counters). On a small Raspberry Pi that is needless load, so unchanged state is
# now published at most this often. A change of anything in STATE_IMPORTANT_KEYS, a request from Home Assistant, or `force` goes out at once.
STATE_PUBLISH_SECONDS = 300
STATE_PUBLISH_MIN, STATE_PUBLISH_MAX = 30, 3600   # option range; 0 turns the throttle off (publish on every call, the old behaviour)
STATE_IMPORTANT_KEYS = ("network_count", "unknown_count", "sensor_online", "baseline", "alerts_24h", "open_networks",
                        "last_alert", "last_alert_time", "firmware_version", "chip_model", "reset_reason")
BSSID_RE = re.compile(r"^[0-9A-F]{2}(:[0-9A-F]{2}){5}$")

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s %(levelname)s [wifi_guard] %(message)s",
)
log = logging.getLogger("wifi_guard")
stop_event = threading.Event()


def utc_now():
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def to_int(value, default):
    """int() that never raises: serial input is untrusted (booleans and floats are not counts)."""
    if isinstance(value, bool):
        return default
    try:
        return int(value)
    except (TypeError, ValueError, OverflowError):
        return default


def clean(text, limit=32):
    """An SSID is chosen by whoever runs the access point: keep it printable before it reaches logs or messages."""
    return "".join(ch if ch.isprintable() else "?" for ch in str(text))[:limit]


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
    conn.execute("PRAGMA cache_size=-256")   # 256 KiB page cache: the database is small and memory on the Pi is not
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


def publish_text(client, topic, text, retain=False):
    if client and client.is_connected():
        client.publish(topic, text, qos=1, retain=retain)


class Guard:
    def __init__(self, opts, conn, client):
        self.opts = opts
        self.conn = conn
        self.client = client
        self.sensor_id = opts.get("sensor_id", "wifi_guard_c5_01")
        self.topic = f"{BASE}/{self.sensor_id}"
        self.availability_topic = f"{self.topic}/availability"
        self.last_heartbeat = 0
        self.last_scan = None
        self.last_scan_time = time.time()   # until the first scan completes, measured from start-up
        self.current_scan = {}
        self.unknown_count = 0
        self.network_count = 0
        self.bad_lines = 0
        self.baseline_hours = max(1, min(720, to_int(opts.get("baseline_hours", 48), 48)))
        self.c5 = {}                       # latest values reported by the sensor (published as entities)
        self.inv_seq = int(time.time())    # one id per inventory report, so "seen in N scans" counts reports
        self.warned_protocol = False
        self.cooldowns = {}
        self.last_prune = 0
        self.republish = threading.Event()   # set by the MQTT thread, served by the main thread (SQLite is single-thread)
        interval = to_int(opts.get("state_publish_seconds", STATE_PUBLISH_SECONDS), STATE_PUBLISH_SECONDS)
        self.state_publish_seconds = 0 if interval <= 0 else max(STATE_PUBLISH_MIN, min(STATE_PUBLISH_MAX, interval))
        self._state_sent_at = 0.0            # when the state message last went out
        self._state_sent_key = None          # the STATE_IMPORTANT_KEYS values it carried
        self._initialize_baseline()

    # --- baseline -----------------------------------------------------------------------------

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
            meta_set(self.conn, "baseline_end", time.time())
            # everything enrolled while learning is the baseline: trusted from here on
            self.conn.execute("UPDATE aps SET trusted=1 WHERE trusted=0")
            self.conn.commit()
            log.warning("Baseline learning period complete.")
            self._publish_state()
            return True
        return complete

    # --- MQTT ---------------------------------------------------------------------------------

    def on_mqtt_connect(self):
        """Every (re)connection, in paho's network thread: no database access here, the main loop republishes."""
        if self.client:
            self.client.subscribe("homeassistant/status", qos=1)
        publish_text(self.client, self.availability_topic, "online", retain=True)
        self.republish.set()

    def on_mqtt_message(self, topic, payload):
        if topic == "homeassistant/status" and payload.strip().lower() == "online":
            log.info("Home Assistant restarted: publishing discovery again.")
            self.republish.set()

    def service_republish(self):
        """Main thread: discovery and state, so they never depend on start-up timing or on which thread connected."""
        if self.republish.is_set():
            self.republish.clear()
            self._publish_discovery()
            self._publish_state(force=True)   # Home Assistant (re)connected or restarted: its entities need a value now

    def _publish_discovery(self):
        device = {
            "identifiers": [self.sensor_id],
            "name": "Wi-Fi Guard",
            "manufacturer": "DIY",
            "model": "ESP32-C5 passive Wi-Fi sensor",
        }
        entities = [
            ("network_count", "Networks observed", "wifi", "measurement"),
            ("unknown_count", "Unclassified BSSIDs", "alert", "measurement"),
            ("last_scan", "Last completed scan", "clock-outline", None),
            ("sensor_online", "Sensor online", "check-network-outline", None),
            ("baseline", "Baseline status", "shield-check", None),
            ("alerts_24h", "Alerts in 24 h", "bell-alert-outline", "measurement"),
            ("open_networks", "Open networks nearby", "lock-open-alert-outline", "measurement"),
            ("last_alert", "Last alert", "alert-decagram-outline", None),
            ("deauth_frames", "Deauthentication frames heard", "wifi-off", "total_increasing"),
            ("frames_dropped", "Frames dropped or unparsed", "alert-circle-outline", "total_increasing"),
            ("channel_duty_percent", "Time listening per channel", "radar", "measurement"),
            ("free_heap_bytes", "Sensor free memory", "memory", None),
            ("firmware_version", "Sensor firmware", "chip", None),
        ]
        units = {"network_count": "networks", "unknown_count": "APs", "channel_duty_percent": "%",
                 "free_heap_bytes": "B", "alerts_24h": "alerts", "open_networks": "networks"}
        for key, name, icon, state_class in entities:
            config = {
                "name": name,
                "unique_id": f"{self.sensor_id}_{key}",
                # a fixed entity id, so dashboards can name it (otherwise Home Assistant derives it from the display name)
                "default_entity_id": f"sensor.{self.sensor_id}_{key}",
                "has_entity_name": True,
                "state_topic": f"{self.topic}/state",
                "value_template": "{{ value_json." + key + " | default('unknown') }}",
                "availability_topic": self.availability_topic,
                "payload_available": "online",
                "payload_not_available": "offline",
                "device": device,
                "icon": "mdi:" + icon,
            }
            if key == "last_alert":
                # the only entity with an attribute (the time): the others would each carry a copy of the whole state
                config["json_attributes_topic"] = f"{self.topic}/state"
                config["json_attributes_template"] = "{{ {'time': value_json.last_alert_time | default('never')} | tojson }}"
            if key in ("frames_dropped", "channel_duty_percent", "free_heap_bytes", "firmware_version"):
                config["entity_category"] = "diagnostic"
            if state_class:
                config["state_class"] = state_class
            if key in units:
                config["unit_of_measurement"] = units[key]
            publish_json(self.client, f"homeassistant/sensor/{self.sensor_id}/{key}/config",
                         config, retain=True)
        # Events are published separately for automation and audit history.
        log.info("Published Home Assistant MQTT discovery configuration.")

    # --- events -------------------------------------------------------------------------------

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
        self._publish_state()   # alerts_24h and last_alert change now, not at the next heartbeat

    def _prune(self):
        if time.time() - self.last_prune < 86400:
            return
        self.last_prune = time.time()
        cutoff = (datetime.now(timezone.utc) - timedelta(days=EVENT_RETENTION_DAYS)).isoformat(timespec="seconds")
        self.conn.execute("DELETE FROM events WHERE created_at<?", (cutoff,))
        self.conn.commit()

    def _check_scan_stale(self):
        """Heartbeats arrive but no scan has completed for a while: alive and blind."""
        alive = self.last_heartbeat and time.time() - self.last_heartbeat < HEARTBEAT_TIMEOUT
        if alive and time.time() - self.last_scan_time > SCAN_STALE_SECONDS:
            self._event(
                "scan_stale", "high",
                f"The sensor is alive but no scan completed for {int(time.time() - self.last_scan_time)} s: "
                "it is not observing the air. Check the sensor.",
            )

    # --- observations -------------------------------------------------------------------------

    def handle_observation(self, msg):
        bssid = str(msg.get("bssid", "")).upper()
        if not BSSID_RE.match(bssid):
            return
        ssid = str(msg.get("ssid", ""))[:32]
        shown = clean(ssid)
        auth = clean(str(msg.get("auth", "UNKNOWN")).upper(), 16)
        channel = to_int(msg.get("channel", 0), 0)
        rssi = to_int(msg.get("rssi", -127), -127)
        hidden = 1 if msg.get("hidden") is True else 0
        scan_id = to_int(msg.get("scan_id", -1), -1)
        now = utc_now()
        learning = not self.baseline_complete()

        old = self.conn.execute("SELECT * FROM aps WHERE bssid=?", (bssid,)).fetchone()
        if old is None:
            # while learning, what is seen is the baseline: enrolled as trusted
            self.conn.execute(
                "INSERT INTO aps(bssid,ssid,channel,auth,hidden,first_seen,last_seen,"
                "last_scan_id,sightings,trusted) VALUES(?,?,?,?,?,?,?,?,?,?)",
                (bssid, ssid, channel, auth, hidden, now, now, scan_id, 1, 1 if learning else 0),
            )
            trusted = 1 if learning else 0
            if learning:
                log.debug("Baseline AP enrolled: %r (%s)", shown or "<hidden>", bssid)  # neighbours' names: not in the normal log
        else:
            sightings = old["sightings"] + (1 if old["last_scan_id"] != scan_id else 0)
            trusted = old["trusted"]
            self.conn.execute(
                "UPDATE aps SET ssid=?,channel=?,auth=?,hidden=?,last_seen=?,"
                "last_scan_id=?,sightings=? WHERE bssid=?",
                (ssid, channel, auth, hidden, now, scan_id, sightings, bssid),
            )

            # a new BSSID is a hint only once distinct scans have seen it more than once
            if (not learning and not trusted and old["sightings"] < CONFIRM_SCANS <= sightings):
                self._event(
                    f"new_bssid:{bssid}", "warning",
                    f"New BSSID observed: {shown or '<hidden>'} ({bssid}), "
                    f"channel {channel}, {rssi} dBm, seen in {sightings} scans.",
                    bssid,
                )

            if old["auth"] and old["auth"] != auth:
                self._event(
                    f"auth_change:{bssid}:{auth}", "high",
                    f"Advertised authentication changed for {bssid}: "
                    f"{old['auth']} -> {auth}. Verify router configuration.",
                    bssid,
                )

            # a hidden network that shows its name is not a change; a name replaced by another one is
            if old["ssid"] and ssid and old["ssid"] != ssid:
                self._event(
                    f"ssid_change:{bssid}:{shown}", "warning",
                    f"SSID changed for known BSSID {bssid}: "
                    f"{clean(old['ssid']) or '<hidden>'} -> {shown}.",
                    bssid,
                )

        # Same visible SSID, different BSSID: report as a clue, not a verdict. Only for BSSIDs outside the baseline.
        if ssid and not learning and not trusted:
            sibling = self.conn.execute(
                "SELECT bssid FROM aps WHERE ssid=? AND bssid<>? LIMIT 1",
                (ssid, bssid),
            ).fetchone()
            if sibling:
                self._event(
                    f"ssid_collision:{shown}:{bssid}", "warning",
                    f"SSID {shown!r} is also advertised by another BSSID "
                    f"({sibling['bssid']}); this can be normal mesh/guest/AP behavior.",
                    bssid,
                )

        # An open AP that was not part of the baseline (a baseline AP that turns open is an auth_change).
        if auth == "OPEN" and not learning and not trusted:
            self._event(
                f"open_ap:{bssid}", "warning",
                f"Open (unencrypted) AP observed: {shown or '<hidden>'} ({bssid}).",
                bssid,
            )

        self.conn.commit()

    def handle_line(self, line):
        try:
            msg = json.loads(line)
        except (json.JSONDecodeError, TypeError, ValueError):
            log.debug("Ignoring non-JSON serial line: %r", line[:120])
            return
        if not isinstance(msg, dict):
            self.bad_lines += 1
            log.debug("Ignoring JSON that is not an object: %r", line[:120])
            return
        try:
            self._dispatch(msg)
        except Exception as exc:  # noqa: BLE001 - one bad line must never stop the guard
            self.bad_lines += 1
            log.warning("Ignored a line that could not be processed (%s: %s): %r",
                        type(exc).__name__, exc, line[:120])

    # --- ESP32-C5 protocol (protocol_version 1: message_type status/telemetry/event/inventory/diagnostic) ---

    def _dispatch_c5(self, msg):
        """Handles the sensor's messages (protocol_version 1). The firmware's own
        timestamp is uptime-based, so every time shown or stored here is the receive time."""
        if to_int(msg.get("protocol_version"), 0) != C5_PROTOCOL_VERSION:
            if not self.warned_protocol:
                self.warned_protocol = True
                log.warning("Ignoring messages with protocol_version %r (supported: %s)",
                            clean(msg.get("protocol_version"), 12), C5_PROTOCOL_VERSION)
            return
        self.last_heartbeat = time.time()
        kind = msg.get("message_type")
        c5 = self.c5
        if kind == "status":
            status = msg.get("status")
            if status == "boot":
                # a freshly booted sensor needs up to a minute for its first inventory: measure "no scan" from now, not
                # from before an outage (found 2026-12-01: a replug after 15 min raised a false "alive but blind" alert)
                self.last_scan_time = time.time()
                for key in ("firmware_version", "chip_model", "reset_reason"):
                    c5[key] = clean(msg.get(key, ""), 40)
                log.info("C5 boot: %s", {k: clean(v, 40) for k, v in msg.items()
                                         if k in ("device_id", "firmware_version", "chip_model", "reset_reason")})
                self.republish.set()
            elif status == "error":
                err = clean(msg.get("error", "unknown"), 60)
                self._event(f"firmware_error:{err}", "warning",
                            f"ESP32-C5 firmware reported: {err} ({clean(msg.get('detail', ''), 40)})")
        elif kind == "telemetry":
            c5["free_heap_bytes"] = to_int(msg.get("free_heap_bytes"), 0)
            c5["uptime_s"] = to_int(msg.get("uptime_s"), 0)
            self._take_wifi_stats(msg.get("wifi"))
            self._publish_state()
        elif kind == "diagnostic":
            if msg.get("diagnostic") == "wifi_coverage":
                cycle = to_int(msg.get("expected_cycle_ms"), 0)
                dwell = to_int(msg.get("dwell_ms_config"), 0)
                # share of the time the radio listens to any one channel: what a "nothing seen" statement is worth
                c5["channel_duty_percent"] = round(100.0 * dwell / cycle, 1) if cycle > 0 else 0
                self._take_wifi_stats(msg.get("wifi"))
        elif kind == "inventory":
            what = msg.get("inventory")
            if what == "ap":
                self._handle_c5_inventory_row(msg)
            elif what == "ap_end":
                self.inv_seq += 1
                self.last_scan = utc_now()
                self.last_scan_time = time.time()
                self.network_count = to_int(msg.get("ap_count"), 0)
                c5["table_evictions"] = to_int(msg.get("evictions"), 0)
                self._publish_state()
                log.info("C5 inventory report complete: %s APs", self.network_count)
        elif kind == "event":
            # wifi.ap.observed / wifi.ap.changed need no handling: the next inventory report carries the AP.
            if msg.get("event") == "wifi.deauth.summary":
                self._handle_deauth_summary(msg)
            elif msg.get("event") == "wifi.deauth.overflow":
                self._handle_deauth_overflow(msg)

    def _coverage_note(self):
        duty = self.c5.get("channel_duty_percent")
        if not duty:
            return ""
        return (f" The sensor listens to each channel only about {duty}% of the time, "
                "so the real number of frames can be higher.")

    def _handle_deauth_summary(self, msg):
        """One report per sender/receiver pair and hop cycle (about 24 s). Thresholds judge a single report."""
        src = str(msg.get("src", "")).upper()
        dst = str(msg.get("dst", "")).upper()
        bssid = str(msg.get("bssid", "")).upper()
        if not (BSSID_RE.match(src) and BSSID_RE.match(dst)):
            return
        count = to_int(msg.get("count"), 0)
        if count <= 0 or msg.get("protected") is True:
            return   # a protected (802.11w) frame cannot be forged: not evidence of an attack
        frame = "disassociation" if msg.get("frame") == "disassoc" else "deauthentication"
        row = self.conn.execute("SELECT ssid, trusted FROM aps WHERE bssid=?", (bssid,)).fetchone()
        target = ""
        if row and row["trusted"] == 1:
            target = f" The network is part of the baseline ({clean(row['ssid']) or '<hidden>'})."
        channel = to_int(msg.get("channel"), 0)
        reason = to_int(msg.get("reason"), 0)
        if dst == "FF:FF:FF:FF:FF:FF" and count >= DEAUTH_BROADCAST_COUNT:
            self._event(
                f"deauth_broadcast:{src}", "high",
                f"{count} unprotected {frame} frames to everyone (broadcast) from {src} in one hop cycle, "
                f"channel {channel}, reason {reason}.{target}{self._coverage_note()}", bssid)
        elif count >= DEAUTH_BURST_COUNT:
            # 10+ is seen from ordinary access points rejecting a client (measured: 15 in one cycle, reason 2)
            self._event(
                f"deauth_burst:{src}:{dst}", "high" if count >= DEAUTH_BURST_HIGH_COUNT else "warning",
                f"{count} unprotected {frame} frames from {src} to {dst} in one hop cycle, "
                f"channel {channel}, reason {reason}.{target}{self._coverage_note()}", bssid)

    def _handle_deauth_overflow(self, msg):
        count = to_int(msg.get("count"), 0)
        if count >= DEAUTH_OVERFLOW_COUNT:
            self._event(
                "deauth_flood", "high",
                f"{count} more deauthentication/disassociation frames from many different senders in one hop "
                f"cycle: a flood with forged addresses is possible.{self._coverage_note()}")

    def _take_wifi_stats(self, wifi):
        if not isinstance(wifi, dict):
            return
        self.c5["frames_seen"] = to_int(wifi.get("frames_seen"), 0)
        self.c5["deauth_frames"] = to_int(wifi.get("deauth"), 0)
        self.c5["frames_dropped"] = (to_int(wifi.get("dropped_queue_full"), 0)
                                     + to_int(wifi.get("dropped_bad"), 0)
                                     + to_int(wifi.get("parse_errors"), 0))

    def _handle_c5_inventory_row(self, msg):
        # The firmware keeps entries after the AP went quiet: only entries heard recently count as a sighting.
        if to_int(msg.get("last_seen_age_s"), 10**9) > C5_MAX_SIGHTING_AGE_S:
            return
        self.handle_observation({
            "bssid": msg.get("bssid", ""),
            "ssid": msg.get("ssid", ""),
            "auth": msg.get("security", "UNKNOWN"),
            "channel": msg.get("channel", 0),
            "rssi": msg.get("rssi", -127),
            "hidden": msg.get("ssid_hidden") is True,
            "scan_id": self.inv_seq,
        })

    def _dispatch(self, msg):
        if "message_type" in msg:
            self._dispatch_c5(msg)
        else:
            self.bad_lines += 1
            log.debug("Ignoring a message without message_type: %r", str(msg)[:120])

    def _publish_state(self, force=False):
        total = self.conn.execute("SELECT COUNT(*) AS n FROM aps").fetchone()["n"]
        complete = self.baseline_complete()
        unknown = 0
        if complete:
            unknown = self.conn.execute(
                "SELECT COUNT(*) AS n FROM aps WHERE trusted=0"
            ).fetchone()["n"]
        day_ago = (datetime.now(timezone.utc) - timedelta(hours=24)).isoformat(timespec="seconds")
        alerts_24h = self.conn.execute(
            "SELECT COUNT(*) AS n FROM events WHERE created_at>=?", (day_ago,)).fetchone()["n"]
        open_networks = self.conn.execute(
            "SELECT COUNT(*) AS n FROM aps WHERE auth='OPEN' AND last_seen>=?", (day_ago,)).fetchone()["n"]
        last = self.conn.execute(
            "SELECT message, created_at FROM events ORDER BY id DESC LIMIT 1").fetchone()
        online = bool(self.last_heartbeat and
                      time.time() - self.last_heartbeat < HEARTBEAT_TIMEOUT)
        state = {
            "network_count": int(total),
            "unknown_count": int(unknown),
            "last_scan": self.last_scan or "never",
            "sensor_online": "ON" if online else "OFF",
            "baseline": "complete" if complete else "learning",
            "last_heartbeat": utc_now() if online else "stale",
            "alerts_24h": int(alerts_24h),
            "open_networks": int(open_networks),
            # a Home Assistant state is limited to 255 characters
            "last_alert": (last["message"][:240] if last else "none"),
            "last_alert_time": (last["created_at"] if last else "never"),
        }
        for key in ("deauth_frames", "frames_dropped", "channel_duty_percent", "free_heap_bytes",
                    "firmware_version", "table_evictions", "reset_reason", "chip_model"):
            if key in self.c5:
                state[key] = self.c5[key]
        important = tuple(state.get(k) for k in STATE_IMPORTANT_KEYS)
        now = time.time()
        if (not force and self.state_publish_seconds and important == self._state_sent_key
                and now - self._state_sent_at < self.state_publish_seconds):
            return   # nothing that matters changed and the last message is recent: Home Assistant keeps the values it has
        self._state_sent_key, self._state_sent_at = important, now
        publish_json(self.client, f"{self.topic}/state", state, retain=True)

    def run(self):
        device = self.opts["device"]
        baud = 115200
        while not stop_event.is_set():
            try:
                log.info("Opening serial device %s at %s baud", device, baud)
                with serial.Serial(device, baudrate=baud, timeout=1) as ser:
                    log.info("Serial connected: %s", device)
                    last_rx = time.time()
                    while not stop_event.is_set():
                        raw = ser.readline(MAX_LINE_BYTES)
                        if raw:
                            last_rx = time.time()
                            self.handle_line(raw.decode("utf-8", errors="replace").strip())
                        elif time.time() - last_rx > SERIAL_SILENCE_SECONDS:
                            # the sensor sends something every 30 s: a port that stays silent is a dead handle (seen after
                            # a USB replug, when the port was opened while Windows was still re-enumerating it)
                            log.warning("No data from %s for %s s: closing and reopening the port",
                                        device, SERIAL_SILENCE_SECONDS)
                            self._publish_state()
                            break
                        if self.last_heartbeat and time.time() - self.last_heartbeat >= HEARTBEAT_TIMEOUT:
                            self._publish_state()
                        self.baseline_complete()
                        self._check_scan_stale()
                        self._prune()
                        self.service_republish()
                stop_event.wait(2)   # also the pause before reopening after a silent port
            except (serial.SerialException, OSError) as exc:
                log.error("Serial unavailable: %s; retrying in 5 seconds", exc)
                self._publish_state()
                self.service_republish()
                stop_event.wait(5)


def main():
    opts = load_options()
    conn = db_connect()
    sensor_id = opts.get("sensor_id", "wifi_guard_c5_01")

    mqtt_client = mqtt.Client(
        mqtt.CallbackAPIVersion.VERSION2,
        client_id=f"wifi-guard-{opts.get('sensor_id','sensor')}",
    )
    # Availability (not a half-empty state message) tells Home Assistant the add-on is gone.
    mqtt_client.will_set(f"{BASE}/{sensor_id}/availability", "offline", qos=1, retain=True)
    username = opts.get("mqtt_username", "")
    password = opts.get("mqtt_password", "")
    if username:
        mqtt_client.username_pw_set(username, password)

    guard = Guard(opts, conn, mqtt_client)

    def on_connect(client, userdata, flags, reason_code, properties=None):
        if getattr(reason_code, "is_failure", False):
            log.error("MQTT connection refused: %s", reason_code)
            return
        log.info("MQTT connected.")
        guard.on_mqtt_connect()

    def on_message(client, userdata, message):
        guard.on_mqtt_message(message.topic, message.payload.decode("utf-8", errors="replace"))

    mqtt_client.on_connect = on_connect
    mqtt_client.on_message = on_message
    mqtt_client.reconnect_delay_set(min_delay=1, max_delay=60)
    # connect_async + the network loop retry until the broker is up (it may start after this add-on)
    mqtt_client.connect_async(opts.get("mqtt_host", "core-mosquitto"),
                              to_int(opts.get("mqtt_port", 1883), 1883), keepalive=60)
    mqtt_client.loop_start()

    def shutdown(_sig, _frame):
        stop_event.set()

    signal.signal(signal.SIGTERM, shutdown)
    signal.signal(signal.SIGINT, shutdown)

    try:
        guard.run()
    finally:
        try:
            guard._publish_state()
            publish_text(mqtt_client, guard.availability_topic, "offline", retain=True)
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
