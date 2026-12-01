# Architecture

## Parts
```
 ESP32-C5 board                         receiver (Python)                      Home Assistant host
┌────────────────────────┐   USB    ┌─────────────────────────────┐  MQTT  ┌────────────────────────┐
│ radio: Wi-Fi, receive  │  JSON    │ parse messages              │        │ Mosquitto broker       │
│ only, hops 12 channels │ lines    │ SQLite: APs, baseline,      │ ─────> │ MQTT discovery ->      │
│ parse, inventory,      │ ───────> │   events                    │        │ 13 sensor entities     │
│ deauth counters        │ <─────── │ alert rules, thresholds     │        │ dashboard, automations │
└────────────────────────┘ commands └─────────────────────────────┘        └────────────────────────┘
```
The receiver is one program with two ways to run: as a Home Assistant add-on (a container on the HA host) or as a scheduled task on a PC.
Today it runs on a PC. The board has to be plugged into whichever machine runs the receiver.

## Why the board does not talk MQTT itself
MQTT needs a network connection, and a Wi-Fi station that is connected stays on its access point's channel. The sensor must hop channels to see the air,
and "never connects" is a safety rule of the project. So the board only talks USB, and the receiver publishes to MQTT.

## Firmware (`firmware/wifi_guard_c5/main/`)
| File | Job |
|---|---|
| `wifi_monitor.c` | Wi-Fi driver in null mode (no station, no access point), promiscuous reception of management frames only. The radio callback copies up to 448 bytes of each frame into a 16-slot queue and never blocks; drops are counted. |
| `channel_scheduler.c` | Task that hops channels (2.4 GHz: 1, 6, 11; 5 GHz: 36, 40, 44, 48, 149, 153, 157, 161, 165) with a dwell time (default 2 s, so a cycle is 24 s), pops frames, feeds the pipeline, sends a `diagnostic` after every cycle and an inventory every 60 s. |
| `frame_parser.c` | Pure C. Management header, beacon/probe response (SSID, channel from DS/HT elements, security from RSN/WPA elements, PMF flags), deauth/disassoc. A lenient mode handles frames cut at 448 bytes (security stays UNKNOWN rather than guessing OPEN). |
| `ap_inventory.c` | Pure C. 256 access points keyed by BSSID, least-recently-seen replacement, change flags (SSID, security, channel). A hidden-SSID beacon never erases a known name. |
| `deauth_tracker.c` | Pure C. Counts deauth/disassoc frames per (sender, receiver, kind, protected) in 16 slots; drained once per cycle into at most 17 USB lines. |
| `wifi_pipeline.c` | Glue: parse, update inventory, emit events, inventory snapshots, deauth summaries, counters. |
| `config_manager.c`, `config_validate.c`, `config_cmd.c`, `serial_commands.c` | Settings in flash (NVS), their validation, and the GET/SET/SAVE/RESET/REBOOT serial commands. SET edits a pending copy; the running configuration only changes after a reboot. |
| `health_monitor.c`, `transport_usb.c` | Boot message, heartbeat, watchdog feeding; the JSON line writer shared by all tasks. |

Memory is static (no malloc in the capture path). Measured with Wi-Fi running: about 160-180 KB heap free, flat.

## Receiver (`ha_addon/wifi_guard/receiver.py`)
- Reads lines, ignores anything that is not a protocol-version-1 object, never lets one bad line stop it.
- Stores access points, the baseline and events in SQLite (`/data/wifi_guard.sqlite3` in the add-on, `%USERPROFILE%\wifi_guard\` on a PC).
- **Baseline:** for the first 48 hours every access point heard is enrolled as trusted. Afterwards a new BSSID raises an event once it has been seen in two inventory reports.
- **Rules:** new BSSID, security change (high), SSID change (a name replaced by another; a hidden name appearing is not a change), same SSID on another BSSID (a clue, not a verdict), open network, deauth bursts (10+ frames in one cycle from one sender to one receiver = warning, 30+ = high, 3+ to broadcast = high, many forged senders = flood), sensor silent. Protected (802.11w) frames are ignored: they cannot be forged. Every deauth message states the sensor's listening share (about 8 % per channel).
- Publishes MQTT discovery for 13 entities (`sensor.<sensor_id>_<name>`), one retained state message every 30 s and on every alert, events on `wifi_guard/<sensor_id>/events`, availability with a last-will so a stopped receiver shows as unavailable.
- **Self-healing:** MQTT reconnects with backoff; a serial port that stays silent for 90 s is closed and reopened (found after a USB replug); on a PC a wrapper restarts the receiver 15 s after it exits.

## What can go wrong, and how it shows
| Failure | What you see |
|---|---|
| Receiver stopped or PC off | All entities become unavailable (last-will message). The 48 h baseline clock keeps running (it is wall-clock time), so downtime leaves gaps in what was learned. |
| USB cable pulled | `sensor_online` turns OFF after about 75 s; the receiver reopens the port when the board returns. |
| Board runs but the radio fails to start | A `status: error` message becomes a warning event; heartbeats continue. |
| Sensor alive but no inventory | `scan_stale` event. |
| Home Assistant's own MQTT client disconnected | Discovery and state are retained on the broker, but nothing appears in HA. Reload the MQTT integration. (Happened once after a backup restore.) |

## Limits that matter when reading an alert
- Each channel is heard about 2 s of every 24 s. "Nothing seen" is not "nothing happened".
- DFS channels (52-144) are not monitored.
- A forged deauth with the access point's own address looks genuine unless the network uses protected management frames (WPA3 or PMF).
- Detection is heuristic; thresholds were set from one home's traffic and no real attack was replayed.
