# USB serial protocol (version 1)

The ESP32-C5 talks over its built-in USB serial port: one JSON object per line (UTF-8, newline-terminated, at most a few kilobytes), device to host.
The host sends short text commands, one per line. Opening the port resets the board: wait about 5 seconds (the boot message comes 3 s after start)
before sending the first command.

## Device to host
Every message has `protocol_version` (1), `device_id`, `message_type` and `timestamp` (the board's uptime in seconds, not wall-clock time: the receiver stamps its own receive time).

| message_type | when | fields |
|---|---|---|
| `status` | `status: "boot"` 3 s after start; `status: "error"` if the radio could not start | chip, revision, cores, idf_version, firmware_version, mac, reset_reason; or `error` + `detail` |
| `telemetry` | every `heartbeat_seconds` (30) | uptime_s, free_heap_bytes, min_free_heap_bytes, task_count, `wifi` counters |
| `inventory` | every 60 s: one `inventory: "ap"` line per access point, then `inventory: "ap_end"` | ssid, ssid_hidden, bssid, channel, band, rssi, security, pmf_required, rssi_best, observations, first_seen_uptime_s, last_seen_age_s; `ap_count`, `evictions` |
| `event` | `wifi.ap.observed` / `wifi.ap.changed` (immediately); `wifi.deauth.summary` (per sender/receiver pair, once per hop cycle: frame, src, dst, bssid, count, reason, channel, protected); `wifi.deauth.overflow` | |
| `diagnostic` | `wifi_coverage` after each hop cycle | per-channel visits, frames, dwell time, failures; cycle time against the expected time; `wifi` counters |
| `config_response` | answer to every command | command, ok, error, active, pending, restart_required, unsaved_changes |

`security` is one of OPEN, WEP, WPA, WPA2, WPA2/WPA3, WPA3, ENTERPRISE, OWE, UNKNOWN. SSIDs are sanitised (valid UTF-8, no control characters) before they are sent.

## Host to device (commands)
`GET`, `SET <key> <value>`, `SAVE`, `RESET`, `REBOOT` (case-insensitive, lines up to 120 characters).
`SET` changes a pending copy and validates the whole result. `SAVE` writes it to flash. The running configuration changes only after `REBOOT`.
`RESET` writes the defaults. Keys: `heartbeat_seconds` (5-3600), `channel_dwell_ms` (100-10000), `wifi_enabled`, `wifi_band_24`, `wifi_band_5` (true/false), `device_id`.
There is no setting that enables transmission. Anyone with the USB cable can change the configuration: that is physical access.

Defaults: heartbeat 30 s, dwell 2000 ms, both bands, Wi-Fi on. A hop cycle visits 12 channels (2.4 GHz 1, 6, 11; 5 GHz 36, 40, 44, 48, 149, 153, 157, 161, 165) and takes 12 x dwell.
