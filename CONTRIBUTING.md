# Working on Wi-Fi Guard

You can do most of the work without any hardware. Pick the level you need.

## 1. No hardware, no ESP-IDF: tests and docs (5 minutes)
You need Git, Python 3 (tested with 3.12) and a C compiler (gcc or clang: Linux, macOS, WSL or MSYS2; plain Windows has none, then rely on CI for the C tests).
```
git clone https://github.com/realsystem/wifi_guard
cd wifi_guard
bash firmware/wifi_guard_c5/tools/run_host_tests.sh
```
This runs the C unit tests (802.11 frame parser, deauth counter, config commands) with AddressSanitizer and UBSan, the passive-only source check,
and the receiver tests. CI runs the same script. Without a compiler you can still run the Python part:
`cd ha_addon/wifi_guard && python test_receiver.py` (no packages needed: pyserial and paho are stubbed).

## 2. Build and flash the firmware (needs an ESP32-C5 board)
- Any ESP32-C5 board with a USB port works; the project was developed on a generic dev board (4 MB flash, no PSRAM). The firmware uses the chip's built-in USB serial, no USB driver needed.
- Install ESP-IDF 5.5 or newer (the first release line with the ESP32-C5 target; 5.5.6 is what was used).
- Windows: open an ESP-IDF PowerShell, then `firmware\wifi_guard_c5\tools\build.ps1 -Flash COMx`. Linux/macOS: `idf.py set-target esp32c5`, `idf.py build`, `idf.py -p <port> flash` inside `firmware/wifi_guard_c5`.
  (The author's PC has no standalone ESP-IDF; `build.ps1` falls back to the copy that ESPHome installs in `C:\ESPHome\idf`. The standalone path in the script is untested.)
- Watch the output: a boot message 3 s after start, a heartbeat every 30 s, an inventory every 60 s. Opening the serial port resets the board.
- Commands over the same port: `GET`, `SET <key> <value>`, `SAVE`, `RESET`, `REBOOT` (see `docs/serial-protocol.md`).

## 3. Run the receiver (needs the board, optionally Home Assistant)
Program: `ha_addon/wifi_guard/receiver.py`. It needs `pip install -r ha_addon/wifi_guard/requirements.txt`.
- On a PC (Windows): copy `ha_addon/wifi_guard/options.example.json` to `%USERPROFILE%\wifi_guard\options.json`, fill in the serial port and MQTT broker and login, run `ha_addon/wifi_guard/run_on_pc.ps1`. `install_pc_task.ps1` makes it start at login.
- Without a broker it still runs: it keeps the inventory and the baseline in SQLite, and the MQTT messages are simply not sent until a broker is reachable (it keeps retrying).
- As a Home Assistant add-on: `docs/home-assistant-c5.md`. Never run both for the same sensor id.
- The sensor's MQTT login is a Home Assistant user (Mosquitto authenticates HA users). Credentials go in `options.json` or a private `.env`, never in a commit.

## Rules for every change
1. **Passive only.** Nothing may transmit, connect, scan actively or advertise. `tools/check_passive.py` enforces it for the firmware; do not weaken it to make something pass.
2. **Branch and pull request.** Never push to `main`. CI (`host-tests`) must be green. Say in the PR what you ran and what you could not run.
3. **Tests with the change.** Parsing, counting and rule logic live in plain C (`frame_parser`, `deauth_tracker`, `config_cmd`, `config_validate`) and Python (`receiver.py`) so they can be tested without a board. New logic of that kind gets a test; a test that was never seen failing is not finished (break the code once and check).
4. **Claims in docs are labelled.** Say what was measured on a real board (and how long) and what is assumed. `DEVELOPMENT.md` is the log: add measurements there, do not delete the unflattering ones.
5. **No secrets, no neighbour data.** Never commit `.env`, `options.json`, flash images (`review/board_backup/` is ignored), or captures: they hold your neighbours' network names and addresses. Do not paste them in issues either. Log lines and alerts that show network names stay on your own Home Assistant.
6. **Keep memory small on the Home Assistant host.** It may be a Raspberry Pi with under 1 GB: no extra servers, few entity attributes, no polling loops.

## Where things are
| You want to change | Look at |
|---|---|
| How frames are parsed | `firmware/wifi_guard_c5/main/frame_parser.c`, test `test/test_frame_parser.c` |
| What is reported over USB | `wifi_pipeline.c`, `channel_scheduler.c`, `health_monitor.c`; document it in `docs/serial-protocol.md` |
| Channels, dwell time, bands | `channel_scheduler.c`, `config_manager.c` (defaults), `config_validate.c` (limits) |
| Alert rules and thresholds | `ha_addon/wifi_guard/receiver.py` (constants at the top), tests in `test_receiver.py` |
| Home Assistant entities | `_publish_discovery` and `_publish_state` in `receiver.py`; update `ha_addon/dashboard.json` and the READMEs |

## Hardware-in-the-loop checks worth repeating after firmware changes
Flash, then check for 10 minutes: heartbeat every 30 s, `dropped_queue_full` and `parse_errors` stay 0, the hop cycle takes about `12 x dwell`
(24 s by default), free heap stays flat, `SET`/`SAVE`/`REBOOT` keep a setting across a reboot. Record numbers in `DEVELOPMENT.md`.
