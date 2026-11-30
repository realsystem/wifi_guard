# UNODE Wi-Fi Guard C5

Passive wireless security observation on an ESP32-C5, reporting JSON lines over USB to Home Assistant.
Defensive only: it receives and analyses, it never transmits attack traffic or probes (see "Safety").

Status: **phase 2 (Wi-Fi inventory)**. It boots, captures Wi-Fi management frames on 2.4 and 5 GHz (receive-only), keeps an AP inventory and reports it over USB. Detection, Home Assistant integration and BLE come in later phases;
see `DEVELOPMENT.md` for the plan, results and open issues.

## Safety
- Wi-Fi runs in "null" mode (no station, no access point) with promiscuous reception of management frames only. Later phases only add
  receive paths (passive BLE scan). No injection, deauthentication, probe requests, fake APs or BLE connections, ever.
- `python tools/check_passive.py` fails if the sources use any transmit, connect, active-scan or BLE-advertise/connect API.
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

| `event` | `wifi.ap.observed` / `wifi.ap.changed` | an AP is seen for the first time / its SSID, security or channel changed | `ssid`, `ssid_hidden`, `bssid`, `channel`, `band`, `rssi`, `security`, `pmf_required`, `first_seen_uptime_s`, `changed` |
| `inventory` | `ap` ... then `ap_end` | every 60 s | per AP: same fields plus `rssi_best`, `observations`, `last_seen_age_s`; the end line has `ap_count`, `evictions` |
| `diagnostic` | `wifi_coverage` | after every channel cycle | `cycles`, `last_cycle_ms`, `expected_cycle_ms`, per-channel `visits`/`frames`/`dwell_ms`/`set_failures`, and the `wifi` counters |

The heartbeat also carries a `wifi` object (frames seen/queued/dropped, parsed, parse errors, beacons, probe responses, deauth, AP count).
SSIDs are sanitised to valid UTF-8 (control bytes become `?`). The channel is the one announced in the frame when present.

Example:
```
{"protocol_version":1,"device_id":"wifi_guard_c5_6be8","message_type":"status","timestamp":2352,"status":"boot","chip_model":"esp32c5","chip_revision":"v1.0","cores":1,"idf_version":"v5.5.6","firmware_version":"0.1.0-phase1","mac":"d0:cf:13:e4:6b:e8","reset_reason":"usb"}
```

## Configuration
Stored in NVS (`wg_cfg`, schema version 2): `device_id` (default `wifi_guard_c5_<last two MAC bytes>`), `mode` (`passive_usb`),
`heartbeat_seconds` (5-3600), `wifi_enabled`, `wifi_band_24`, `wifi_band_5`, `channel_dwell_ms` (100-10000, default 2000). An unreadable, foreign or invalid saved config is replaced by defaults. The serial GET/SET interface is not built yet.

## Tests
- Host unit tests for the parser: `test/test_frame_parser.c` (synthetic frames only; nothing is received or sent). Build and run with any C compiler:
  `cc -Wall -Wextra -Werror -Imain test/test_frame_parser.c main/frame_parser.c -o test_frame_parser && ./test_frame_parser`.
  Status: 106 checks pass in CI (GitHub Actions, gcc with ASan/UBSan); not run on the dev PC (no compiler there).
- Passive guard: `python tools/check_passive.py`.

## Limits
- One channel is heard at a time: with 12 channels and 2 s dwell, each channel is listened to 2 s of every 24 s. Short bursts can be missed.
- DFS channels (52-144) are not monitored. Access points whose primary channel is outside the list are heard only when a neighbouring channel
  leaks their beacons.

## Hardware tested
Generic ESP32-C5 dev board (ESP32-C5HF4 rev v1.0, 4 MB flash, no PSRAM), MAC d0:cf:13:e4:6b:e8, ESP-IDF 5.5.6.
