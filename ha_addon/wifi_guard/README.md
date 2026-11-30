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

Entity IDs may be adjusted by Home Assistant if names conflict.

Events are published to `wifi_guard/<sensor_id>/events` as JSON.

Event kinds: `new_bssid` (seen in two distinct scans, outside the baseline), `auth_change`,
`ssid_change`, `ssid_collision`, `open_ap`, `scan_stale` (the sensor is alive but not scanning),
`firmware_error:*`. Availability is published (retained) to `wifi_guard/<sensor_id>/availability`.
Events older than 90 days are removed.
