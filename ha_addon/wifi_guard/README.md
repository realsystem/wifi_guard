# Wi-Fi Guard add-on

This add-on reads JSON Lines from one selected USB serial device and publishes
MQTT discovery entities and events.

## Configuration

- `device`: choose the NodeMCU serial port from the device selector.
- `mqtt_host`: usually `core-mosquitto` when using the Mosquitto add-on.
- `mqtt_port`: usually `1883`.
- `mqtt_username` / `mqtt_password`: MQTT account credentials.
- `baseline_hours`: initial learning period (default 48).
- `sensor_id`: stable unique identifier.

The add-on stores its SQLite database in `/data/wifi_guard.sqlite3`.

## Entities

- `sensor.wifi_guard_network_count`
- `sensor.wifi_guard_unknown_count`
- `sensor.wifi_guard_last_scan`
- `sensor.wifi_guard_sensor_online`
- `sensor.wifi_guard_baseline`

When an ESP32-C5 sensor is connected (messages with `protocol_version` 1, see
`firmware/wifi_guard_c5/`), five more entities appear: `deauth_frames` (heard since the sensor booted),
`frames_dropped`, `channel_duty_percent` (share of time the radio listens to any one channel, about 8 %
with the default hop plan: read it next to any "nothing seen" result), `free_heap_bytes`, `firmware_version`.
ESP8266 and ESP32-C5 messages are told apart per line; use one sensor per add-on instance.
The C5 reports its inventory every 60 s; each report counts as one scan for the "seen in N scans" rule,
and entries not heard for 5 minutes are not counted as sightings. Times are receive times (the
firmware's timestamp is its uptime).

Entity IDs may be adjusted by Home Assistant if names conflict.

Events are published to `wifi_guard/<sensor_id>/events` as JSON.

Event kinds: `new_bssid` (seen in two distinct scans, outside the baseline), `auth_change`,
`ssid_change`, `ssid_collision`, `open_ap`, `scan_stale` (the sensor is alive but not scanning),
`firmware_error:*`. Availability is published (retained) to `wifi_guard/<sensor_id>/availability`.
Events older than 90 days are removed.
