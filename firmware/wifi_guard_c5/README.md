# UNODE Wi-Fi Guard C5

Passive wireless security observation on an ESP32-C5, reporting JSON lines over USB to Home Assistant.
Defensive only: it receives and analyses, it never transmits attack traffic or probes (see "Safety").

Status: **phase 1 (foundation)**. It boots and reports diagnostics. Wi-Fi capture, detection and BLE come in later phases;
see `DEVELOPMENT.md` for the plan, results and open issues.

## Safety
- The firmware contains no Wi-Fi, BLE or 802.15.4 code yet. Later phases only add receive paths (promiscuous management-frame
  capture, passive BLE scan). No injection, deauthentication, probe requests, fake APs or BLE connections, ever.
- Default mode is USB-only. MQTT from the device is an explicit opt-in (planned).
- Detection is heuristic. It does not guarantee full coverage or prove an attack.

## Build and flash (Windows, uses the ESP-IDF that ESPHome installed)
```
cd firmware\wifi_guard_c5
.\tools\build.ps1 -Flash COM8
```
The script header lists the one-time RISC-V toolchain install. The board uses native USB-Serial/JTAG, so no USB driver is needed.

## Serial output (115200 baud, one JSON object per line)
Every message has `protocol_version`, `device_id`, `message_type`, `timestamp` (not wall-clock yet, see `DEVELOPMENT.md`).

| `message_type` | `status` | When | Extra fields |
|---|---|---|---|
| `status` | `boot` | 3 s after start | `chip_model`, `chip_revision`, `cores`, `idf_version`, `firmware_version`, `mac`, `reset_reason` |
| `telemetry` | `heartbeat` | every `heartbeat_seconds` (default 30) | `uptime_s`, `free_heap_bytes`, `min_free_heap_bytes`, `task_count` |

Example:
```
{"protocol_version":1,"device_id":"wifi_guard_c5_6be8","message_type":"status","timestamp":2352,"status":"boot","chip_model":"esp32c5","chip_revision":"v1.0","cores":1,"idf_version":"v5.5.6","firmware_version":"0.1.0-phase1","mac":"d0:cf:13:e4:6b:e8","reset_reason":"usb"}
```

## Configuration
Stored in NVS (`wg_cfg`, schema version 1): `device_id` (default `wifi_guard_c5_<last two MAC bytes>`), `mode` (`passive_usb`),
`heartbeat_seconds` (5-3600). An unreadable, foreign or invalid saved config is replaced by defaults. The serial GET/SET interface is not built yet.

## Hardware tested
Generic ESP32-C5 dev board (ESP32-C5HF4 rev v1.0, 4 MB flash, no PSRAM), MAC d0:cf:13:e4:6b:e8, ESP-IDF 5.5.6.
