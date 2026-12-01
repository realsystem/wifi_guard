# Wi-Fi Guard add-on

Reads the JSON Lines the ESP32-C5 sensor sends over USB serial (protocol version 1), keeps an SQLite inventory with a baseline, and publishes
MQTT discovery entities and events for Home Assistant. Setup and a first-run checklist: `docs/home-assistant-c5.md` at the repository root.

## Configuration
- `device`: choose the sensor's serial port (prefer the `/dev/serial/by-id/...` entry).
- `mqtt_host` (usually `core-mosquitto`), `mqtt_port`, `mqtt_username` / `mqtt_password`.
- `baseline_hours`: learning period (default 48).
- `sensor_id`: stable identifier, default `wifi_guard_c5_01`. One sensor per add-on instance.

The database is `/data/wifi_guard.sqlite3`. Uninstalling the add-on deletes it, and with it the baseline.

## Entities
Networks observed, unclassified BSSIDs (after the baseline), last completed scan, sensor online, baseline status, deauthentication frames heard,
frames dropped or unparsed, time listening per channel (%), sensor free memory, sensor firmware.

## Events
Published to `wifi_guard/<sensor_id>/events` as JSON, with receive time. Availability is retained at `wifi_guard/<sensor_id>/availability`.
Events older than 90 days are removed; an event key is repeated at most once an hour.
- `new_bssid`: outside the baseline and seen in two distinct inventory reports.
- `auth_change` (high): a known BSSID advertises different security. `ssid_change`, `ssid_collision` (same name, different BSSID: a clue, not a verdict), `open_ap`.
- `deauth_burst` (10+ unprotected frames from one sender to one receiver in one hop cycle: warning, 30+: high), `deauth_broadcast` (3+ to everyone), `deauth_flood`
  (many different senders). Protected (802.11w) frames are ignored. Every message states the listening share.
- `scan_stale` (the sensor is alive but sends no inventory), `firmware_error:*`.

## Notes
- Each inventory report (every 60 s) counts as one scan for "seen in N scans"; entries not heard for 5 minutes are not sightings.
- Times are receive times; the firmware's timestamp is its uptime.
- Tests: `python3 test_receiver.py` (no Home Assistant, serial port or broker needed).
