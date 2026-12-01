# Wi-Fi Guard C5 in Home Assistant

How to connect the ESP32-C5 sensor to the add-on in `ha_addon/wifi_guard/` (version 0.2.0 or newer). The general
add-on installation steps are in the top-level README; this page covers what is specific to the C5.
Status: the receiver is tested on a PC (unit tests and a replay of a real board capture). It has **not yet been
run inside Home Assistant**: treat the first run as a test and read the log.

## Before you start
- **Use a new `sensor_id` and a fresh add-on database for the C5** (for example `wifi_guard_c5_01`). The add-on stores one baseline
  per database. If an ESP8266 sensor already finished its 48 h baseline there, every access point the C5 hears
  (it covers 5 GHz and sees far more than the ESP8266) is "new" and raises alerts. An add-on that is installed fresh starts with an empty
  database; uninstalling the add-on deletes its data.
- **The baseline learns everything it hears for 48 h**, including neighbours' networks. Start it when nothing odd is going on, and look at the
  enrolled list afterwards. Do not start it during a suspected incident.
- **MQTT account**: create a broker user for this add-on. Give it write access to `wifi_guard/<sensor_id>/#` and `homeassistant/sensor/<sensor_id>/#` and read access to
  `homeassistant/status` only. (The ACL rollout on your broker is a separate task.)

## Connect
1. Plug the C5 into the machine running Home Assistant with a data-capable USB cable.
2. In the add-on configuration pick the device. Prefer the `/dev/serial/by-id/...` path (it contains "Espressif" or "USB_JTAG" for the chip's built-in USB);
   `/dev/ttyACM0` can change number after a reset or a replug.
3. The C5 re-enumerates on every reset, so the add-on logs "Serial unavailable" and reconnects within 5 s. That is normal.
4. Start the add-on. Expected log lines: `Serial connected`, `MQTT connected`, `C5 boot: {...}` (the boot message arrives 3 s after the board starts; if the
   board was already running when the add-on started, `firmware_version` stays "unknown" until the next board reset), then `C5 inventory report complete: N APs` every minute.

## Entities
All sensors of one device `Wi-Fi Guard`: networks observed, unclassified BSSIDs (after the baseline), last completed scan, sensor online, baseline status, and for the C5
deauthentication frames heard, frames dropped or unparsed, time listening per channel (%), sensor free memory, sensor firmware.
Events (JSON, `wifi_guard/<sensor_id>/events`): the ones in the add-on README plus `deauth_burst`, `deauth_broadcast`, `deauth_flood`.

## What to check on the first run
- `Networks observed` is above 20 within a few minutes in a normal neighbourhood and `Last completed scan` advances every minute.
- `Frames dropped or unparsed` stays at 0. A rising value means the sensor is overloaded or receiving odd frames: report it.
- `Time listening per channel` shows about 8 % with the default settings. A "nothing happened" conclusion is only as good as this number.
- Unplug the board: `Sensor online` must turn OFF within about 75 s, and return after the replug.
- Restart Home Assistant: the entities must come back (the add-on republishes when it sees `homeassistant/status` online).

## Known limits
- One sensor per add-on instance.
- Hidden networks show as `<hidden>` until a probe response reveals the name.
- Deauth summaries come from about 2 s of listening on each channel out of every 24 s.
- No test of any of this inside Home Assistant yet.
