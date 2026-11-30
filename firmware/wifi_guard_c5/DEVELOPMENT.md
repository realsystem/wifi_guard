# UNODE Wi-Fi Guard C5: development log

Passive-only wireless security observation on the ESP32-C5, next generation of the ESP8266 `wifi_guard`.
Design base: the owner's implementation prompt (phases 0-7). The security observation subsystem never transmits.

## Owner decisions (2026-11-29)
- Board: a generic ESP32-C5 dev board (brand not confirmed as Espressif). 4 MB flash, no PSRAM, no SD card assumed.
- 5 GHz: default channel list (non-DFS only) is acceptable.
- Rogue-AP trust: reuse the existing 48 h baseline-learning approach of the add-on, not a hand-written trusted list.
- MQTT: enable it earlier than phase 6. It stays an explicit opt-in per device (default boot mode remains USB-only, receive-only).

## Status

| Phase | State |
|---|---|
| 0 Inspection | Done (report in the chat; findings summarised below) |
| 1 Foundation | **Done, verified on hardware 2026-11-29** |
| 2 Wi-Fi inventory | Not started |
| 3 HA integration | Not started |
| 4 Security detection | Not started |
| 5 BLE | Not started |
| 6 MQTT | Not started (to be pulled forward, see decisions) |
| 7 Hardening | Not started |

### Phase 1: what exists and what was measured
- ESP-IDF 5.5.6 project for `esp32c5` (`CMakeLists.txt`, `sdkconfig.defaults`, `main/`), version string `0.1.0-phase1`.
- Modules: `config_manager` (NVS blob, schema version, validation, defaults, reset), `transport_usb` (JSON lines on the USB-Serial/JTAG
  console, mutex-guarded), `health_monitor` (boot status message, heartbeat telemetry, task watchdog), `app_main`.
- No radio code: the firmware does not call `esp_wifi_init`, any BLE API or any 802.15.4 API. It cannot transmit.
- Build: `tools/build.ps1` (uses the ESP-IDF that ESPHome installed; see the script header). Build is clean; app is 0x3a540 bytes (77 % of the
  1 MB app partition free).
- Hardware result (COM8, MAC d0:cf:13:e4:6b:e8): boots, prints one `status`/`boot` message and a `telemetry`/`heartbeat` every 30 s.
  Heap free 323 060 bytes, minimum 316 992 bytes, 3 tasks. Heartbeats observed at uptime 3 s, 30 s, 33 s, 60 s: no watchdog reset after the fix below.
- Bug found and fixed on the hardware: the first build slept `heartbeat_seconds` (30 s) between watchdog resets while the task watchdog timeout is 10 s,
  so the board reset itself after about 10 s. Fix: the heartbeat task now resets the watchdog every second.
- Not yet verified: the config save/load path across reboots (it ran, because the device_id is stable, but no test changes and re-reads a value),
  config reset, the NVS-corrupt fallback, behaviour under USB unplug/replug for a long time.

## Findings carried from phase 0
- Reusable from `ha_addon/wifi_guard/`: options schema, MQTT discovery + availability, SQLite inventory, 48 h baseline, "seen in N scans" confirmation.
- ESP-IDF 5.5.6 supports `esp32c5` (Wi-Fi 6, 5 GHz, BLE, 802.15.4, USB-Serial/JTAG). Wi-Fi, BLE and 802.15.4 share one RF path, so Wi-Fi and BLE
  monitoring must take turns (time-sliced); never assume simultaneous reception.
- The board enumerates as native USB-Serial/JTAG (no UART bridge). It re-enumerates on every reset, so a host that opens the port late misses early
  output; the boot message is therefore sent 3 s after start.

## Unresolved issues and open questions
1. `wifi_guard/` is not a git repository (it is not among the repos under `Downloads\claude`). The design asks for logical commits; nothing is committed yet.
   Decision needed: `git init` here, or place the project inside an existing repo (for example `unode`), or keep it unversioned for now.
2. The `timestamp` field is the chip's retained RTC time (counts from last power-up), not wall-clock UTC. Phase 3 should either add time sync or have the
   add-on stamp its own receive time. Documented in `transport_usb.c`.
3. Phase 1 has no input path: GET/SET/SAVE/RESET configuration over serial (design section 8) is not implemented yet; `config_manager` has the
   functions, the serial command interface is the missing piece (planned with the Phase 3 receiver work).
4. Host-side unit tests (design section 13) do not exist yet. Phase 2 needs them first for the frame parser.
5. 5 GHz channel list and country code: to be set from `wifi_country_t` in phase 2; non-DFS only by default. US assumed from the existing project; confirm.
6. MQTT credentials for a direct-from-device mode (design section 11) need a broker user and the ACL rollout that is still pending for the UNODE nodes.
7. `PROJECT_VER` is set by hand in `CMakeLists.txt`.

## Next
Phase 2: promiscuous management-frame capture, frame parser with host-side tests (synthetic frames), channel scheduler (2.4 GHz 1/6/11 and non-DFS 5 GHz),
AP inventory, and `inventory` messages over USB. Begin with the parser and its unit tests because they need no radio.
