# Wi-Fi Guard (ESP32-C5)

A passive Wi-Fi watcher for a home network. An ESP32-C5 board listens to Wi-Fi management frames on 2.4 GHz and 5 GHz and reports them
over USB to a Home Assistant add-on, which keeps an inventory of nearby access points and raises alerts.

## What it does
- Lists the access points around the house (name, BSSID, channel, band, signal, security type) and notices when one appears, changes its
  security (for example WPA2 to open) or its name, or copies the name of another network.
- Learns a baseline for the first 48 hours (everything heard then is trusted; review it afterwards).
- Counts deauthentication / disassociation frames and raises a warning or alert for bursts, broadcast floods and floods of forged senders.
- Publishes sensors and events to Home Assistant over MQTT.

## What it never does
- It does not transmit. No probe requests, no deauthentication, no connecting, no injection, no Bluetooth advertising.
  `firmware/wifi_guard_c5/tools/check_passive.py` fails the checks if a transmit, connect or active-scan API appears in the sources.
- It does not read payloads: management frames only, no data frames, no passwords or traffic content.
- It does not prove anything. An unknown BSSID is not an intruder; the sensor hears each channel about 8 % of the time.

## Layout
- `firmware/wifi_guard_c5/`: ESP-IDF firmware, host tests, `DEVELOPMENT.md` (status, measurements, open problems). Start there.
- `ha_addon/wifi_guard/`: the Home Assistant add-on (Python receiver, SQLite inventory, MQTT discovery) and its tests.
- `ha_addon/repository.yaml`: makes `ha_addon/` a local add-on repository.
- `docs/serial-protocol.md`: the USB messages and configuration commands.
- `docs/home-assistant-c5.md`: connecting the board to Home Assistant, and a first-run checklist.
- `.github/workflows/host-tests.yml`: the tests that run on every push (parser, deauth counter, add-on, passive-only check).

The earlier ESP8266 version of this project was removed. It is in the git history before the "C5 only" change.

## Status
Built and run on a real board: Wi-Fi inventory, deauth detection, USB protocol, serial configuration (`docs/serial-protocol.md`). Tested on a PC: the add-on. **Not yet run inside Home Assistant.**
Deliberately not built: Bluetooth, MQTT from the board itself, per-client tracking (reasons in `firmware/wifi_guard_c5/DEVELOPMENT.md`). Still open: a 24 hour soak test.
See `firmware/wifi_guard_c5/DEVELOPMENT.md` for the full list.

## Privacy
Captures contain the names and addresses of the neighbours' networks. Never commit capture files or paste them into issues.
