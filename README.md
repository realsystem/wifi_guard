# Wi-Fi Guard (ESP32-C5)

A passive Wi-Fi watcher for a home network. An ESP32-C5 board listens to Wi-Fi management frames on 2.4 GHz and 5 GHz and reports them
over USB to a small program (a Home Assistant add-on, or the same program on a PC), which keeps an inventory of nearby access points,
raises alerts, and publishes sensors to Home Assistant over MQTT.

## What it does
- Lists the access points around the house (name, BSSID, channel, band, signal, security type) and notices when one appears, changes its
  security (for example WPA2 to open) or its name, or copies the name of another network.
- Learns a baseline for the first 48 hours (everything heard then is trusted; review it afterwards).
- Counts deauthentication / disassociation frames and raises a warning or alert for bursts, broadcast floods and floods of forged senders.
- Publishes sensors and events to Home Assistant over MQTT; `ha_addon/dashboard.json` is a ready dashboard.

## What it never does
- It does not transmit. No probe requests, no deauthentication, no connecting, no injection, no Bluetooth advertising.
  `firmware/wifi_guard_c5/tools/check_passive.py` fails the checks if a transmit, connect or active-scan API appears in the sources.
- It does not read payloads: management frames only, no data frames, no passwords or traffic content.
- It does not prove anything. An unknown BSSID is not an intruder; the sensor hears each channel only about 8 % of the time.

## How it fits together
```
ESP32-C5 --USB--> receiver (Python) --MQTT--> Mosquitto --> Home Assistant entities and dashboard
 (firmware)        add-on or PC task          on the HA host
```
Details: `docs/architecture.md`.

## Where to start
- **Want to change code or docs?** Read `CONTRIBUTING.md` (set-up, tests that need no hardware, rules, pull-request flow).
- **Want to run it?** Hardware and build: `firmware/wifi_guard_c5/README.md`. Home Assistant side: `docs/home-assistant-c5.md`.
- **Want the protocol?** `docs/serial-protocol.md`.
- **Want to know what is done, measured or open?** `firmware/wifi_guard_c5/DEVELOPMENT.md`.

## Layout
- `firmware/wifi_guard_c5/`: ESP-IDF firmware, host tests, `tools/`, `DEVELOPMENT.md` (status, measurements, open problems).
- `ha_addon/wifi_guard/`: the receiver (SQLite inventory, baseline, alert rules, MQTT discovery), its tests, the Home Assistant add-on files, and the scripts to run it on a PC.
- `ha_addon/dashboard.json`: Lovelace dashboard for the sensor. `ha_addon/repository.yaml` makes `ha_addon/` a local add-on repository.
- `docs/`: architecture, serial protocol, Home Assistant guide.
- `.github/workflows/host-tests.yml`: runs `firmware/wifi_guard_c5/tools/run_host_tests.sh` on every push and pull request.

The earlier ESP8266 version of this project was removed. It is in the git history before the "C5 only" change.

## Status (2026-12-01)
Built and run on a real board and in a real Home Assistant: Wi-Fi inventory, deauth detection, USB protocol, serial configuration, MQTT to Home Assistant with a dashboard.
The receiver currently runs as a Windows scheduled task on a PC, not as the add-on (the add-on has never run on the Home Assistant host).
Deliberately not built: Bluetooth, MQTT from the board itself, per-client tracking (reasons in `DEVELOPMENT.md`).
Still open: a 24 hour stability run, the 48 hour baseline review, and tests listed under "Not verified yet" in `DEVELOPMENT.md`.

## Privacy
Captures contain the names and addresses of the neighbours' networks. Never commit capture files or paste them into issues.
