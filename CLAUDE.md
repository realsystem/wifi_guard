# Wi-Fi Guard (ESP32-C5)

Passive Wi-Fi security sensor: ESP32-C5 firmware (ESP-IDF) + a Python receiver that publishes to Home Assistant over MQTT. Read `README.md`, `CONTRIBUTING.md`,
`docs/architecture.md`; status and open problems are in `firmware/wifi_guard_c5/DEVELOPMENT.md`.

## Commands
- All tests that need no board: `bash firmware/wifi_guard_c5/tools/run_host_tests.sh` (needs gcc/clang; CI runs it). Python part alone: `cd ha_addon/wifi_guard && python test_receiver.py`.
- Build/flash: `firmware/wifi_guard_c5/tools/build.ps1 [-Flash COMx]` (Windows; the owner's PC uses the ESP-IDF inside `C:\ESPHome\idf`) or `idf.py` in `firmware/wifi_guard_c5`.
- Run the receiver on a PC: `ha_addon/wifi_guard/run_on_pc.ps1`; start-at-login task: `install_pc_task.ps1`; log `%USERPROFILE%\wifi_guard\receiver.log`.

## Rules
- Passive only: never add anything that transmits, connects, scans actively or advertises. `tools/check_passive.py` guards the firmware; never weaken it.
- Work on a branch and open a pull request; do not push to `main`. Do not merge without the owner's explicit "merge". CI must be green.
- Never print, log or commit secrets: `.env`, `options.json`, MQTT passwords. Neighbours' SSIDs/BSSIDs (captures, alerts, SQLite) stay local: never commit or paste them.
- Logic goes in plain C (`frame_parser`, `deauth_tracker`, `config_cmd`, `config_validate`) or `receiver.py` so it can be tested without hardware; new logic gets a test.
- Mark claims in docs as measured (and how) or assumed. Hardware-checked and CI-checked are different things: say which.

## Gotchas
- The board's USB port resets the board every time it is opened; the first command after opening can be lost; boot message arrives about 3 s after start.
- A serial port opened while Windows is re-enumerating the device can be a dead handle: the receiver reopens after 90 s of silence.
- The sensor's MQTT user is a Home Assistant user. If every MQTT entity in HA is unavailable, HA's own MQTT client may be disconnected: reload the MQTT integration.
- Home Assistant dashboard URLs need a hyphen. The built-in sidebar "Overview" is an auto-generated panel; a custom overview is a normal dashboard set as the default panel.
- The HA host may be a Raspberry Pi with under 1 GB of RAM: keep entities and attributes few, never run `ha core check` on it, do not restart Mosquitto/Core casually.
- Windows PowerShell 5.1: writing files with `Set-Content -Encoding utf8` adds a BOM, which breaks YAML and CMake; use `[IO.File]::WriteAllText` with `UTF8Encoding($false)`.
- Git on this PC has no author identity configured; commits use `-c user.name=... -c user.email=...` taken from the repository history.
