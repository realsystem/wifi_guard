# UNODE Wi-Fi Guard C5: firmware

Passive wireless security observation on an ESP32-C5, reporting JSON lines over USB. Defensive only: it receives and analyses, it never
transmits attack traffic or probes. Project overview: `../../README.md`. Set-up for contributors: `../../CONTRIBUTING.md`.
Status, measurements and open problems: `DEVELOPMENT.md`.

## Safety
- Wi-Fi runs in "null" mode (no station, no access point) with promiscuous reception of management frames only. No injection, deauthentication,
  probe requests, fake access points, connections, or Bluetooth advertising, ever.
- `python tools/check_passive.py` fails if the sources use a transmit, connect, active-scan, ESP-NOW, BLE-advertise/connect or 802.15.4-transmit API.
  It runs in CI. Do not weaken it to make a change pass.
- Detection is heuristic. It does not guarantee full coverage or prove an attack.

## Hardware
Any ESP32-C5 board with a USB port. Developed on a generic dev board (ESP32-C5HF4 rev v1.0, 4 MB flash, no PSRAM). The board uses the chip's native
USB serial: no USB driver, and the port disappears and returns on every reset. Opening the serial port from a PC resets the board.

## Build and flash
Needs ESP-IDF 5.5 or newer (5.5.6 used).
- Windows, ESP-IDF PowerShell: `.\tools\build.ps1 -Flash COM8` (or without `-Flash` to only build).
- Linux / macOS: `idf.py set-target esp32c5`, `idf.py build`, `idf.py -p <port> flash` in this directory.
- The author's PC: `build.ps1` falls back to the ESP-IDF that ESPHome installs in `C:\ESPHome\idf`; the script header lists the one-time RISC-V toolchain install.
- Result of the last build: app 0.89 MB of a 3 MB partition (`partitions.csv`: nvs, phy_init, one app slot, no OTA update: updates need a USB flash).
- The firmware version string comes from `PROJECT_VER` in `CMakeLists.txt` (set by hand).

## What it reports
One JSON object per line, protocol version 1: boot status, heartbeat telemetry, access-point events and inventory, deauth summaries, a coverage
diagnostic after every channel cycle, and answers to configuration commands. Fields and examples: `../../docs/serial-protocol.md`.

## Configuration
Stored in flash (NVS namespace `wg_cfg`, schema version 2): `device_id` (default `wifi_guard_c5_<last two MAC bytes>`), `heartbeat_seconds` (5-3600, default 30),
`wifi_enabled`, `wifi_band_24`, `wifi_band_5`, `channel_dwell_ms` (100-10000, default 2000). An unreadable, foreign or invalid saved config is replaced by defaults.
Change it over the serial port with `GET`, `SET <key> <value>`, `SAVE`, `RESET`, `REBOOT`; a change takes effect after `REBOOT`.
Channels are fixed in `main/channel_scheduler.c` (non-DFS, US regulatory domain, confirmed by the owner 2026-12-01).

## Tests
`bash tools/run_host_tests.sh` runs everything that needs no board: three C test programs built with AddressSanitizer and UBSan (frame parser, deauth counter,
config commands), the passive-only check, and the receiver tests. CI runs the same script. Test programs use synthetic data only; nothing is received or sent.
Not covered by host tests (hardware-checked only): `ap_inventory.c`, `wifi_pipeline.c`, `channel_scheduler.c`, the radio driver.

## Limits
- One channel is heard at a time: with 12 channels and 2 s dwell, each channel is listened to 2 s of every 24 s. Short bursts can be missed.
- DFS channels (52-144) are not monitored. Access points whose primary channel is outside the list are heard only when a neighbouring channel leaks their beacons.
- The `timestamp` in each message is the board's uptime, not wall-clock time; the receiver stamps its own receive time.
