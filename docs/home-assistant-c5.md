# Wi-Fi Guard in Home Assistant

How to install the add-on in `ha_addon/wifi_guard/` (version 0.3.0 or newer) and connect the ESP32-C5 sensor.
Status (2026-12-01): the receiver runs in the owner's Home Assistant through MQTT, started as a PC scheduled task (see the last section); the entities, dashboard and
default Overview work. The add-on form below has not been run on the Home Assistant host yet (memory and USB power not measured).

## Install the add-on (local add-on repository, not a signed image)
1. Copy the `ha_addon` directory to `/addons/local/wifi_guard_repo` (File editor, Samba or SSH add-on). The directory must contain `repository.yaml`.
2. In **Settings > Add-ons > Add-on store > menu > Repositories** add or refresh the local repository if your version asks for it.
3. Install **Wi-Fi Guard Serial Receiver**, then continue below. The add-on asks only for the selected serial device, not raw USB or all UART devices.

## Before you start
- **Baseline**: the add-on keeps one baseline per database (`/data`). A fresh install starts learning immediately and treats everything it hears for
  48 h as trusted, including neighbours' networks. Start it when nothing odd is going on, review the enrolled list afterwards, and do not start it
  during a suspected incident. Uninstalling the add-on deletes the database; to restart learning, uninstall and install again.
- **MQTT account**: the Mosquitto add-on authenticates Home Assistant users, so create a local-only, non-admin user (Settings > People > Users, for example `wifi_guard`).
  Home Assistant also creates a matching person entity, which you can delete. Such a user can publish to any topic; per-user topic rules are a separate task.
  If the receiver connects but no entities appear, check that Home Assistant's own MQTT client is connected: all MQTT entities unavailable means it is not (reload the MQTT integration).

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
- The add-on form has not been run on the Home Assistant host; only the PC form has been used for real.

## Dashboard
`ha_addon/dashboard.json` is a ready Lovelace configuration (one view: security, the air around the house, sensor health). It uses only built-in cards.
Create a dashboard (Settings > Dashboards > Add dashboard > "Wi-Fi Guard"), open it, then menu > Raw configuration editor, and paste the file.
It expects the default `sensor_id` (`wifi_guard_c5_01`): the entities are `sensor.<sensor_id>_<name>`.

## Memory on a small Home Assistant machine
- The add-on is one small Python process (no web server, no extra database server). Measure it on your machine with `docker stats --no-stream`.
- Only the "Last alert" entity carries an attribute; the other twelve have none, which keeps Home Assistant's state machine and the recorder small.
- Diagnostics (free memory, firmware, listening share, dropped frames) are marked as diagnostic entities and have no long-term statistics.
- SQLite uses a 256 KiB cache. Events older than 90 days are removed.
- MQTT messages are tiny: one state message (a few hundred bytes) every 30 s and when an alert happens, plus 13 retained discovery messages.

## Running on a PC instead of the add-on
The same program runs on any always-on PC; the board then stays plugged into that PC, and only MQTT messages reach Home Assistant (no add-on, no extra memory on the Home Assistant machine).
1. `pip install -r ha_addon/wifi_guard/requirements.txt`
2. Copy `ha_addon/wifi_guard/options.example.json` to `%USERPROFILE%\wifi_guard\options.json` and fill in the serial port, the broker address and an MQTT login (never commit that file).
3. Run `ha_addon/wifi_guard/run_on_pc.ps1`. The database is next to the options file.
4. To start it automatically at every login and restart it if it stops, run `ha_addon/wifi_guard/install_pc_task.ps1` once (no administrator rights; remove with `-Remove`). It registers the task `WiFiGuardReceiver`; the log is `%USERPROFILE%\wifi_guard\receiver.log`. It runs only while this user is logged in, so a PC that is off, asleep or at the login screen means no monitoring.
The dashboard and entities are identical. If the PC is off, the entities become unavailable (the broker publishes the sensor's last will), so a stopped PC is visible, not silent.
Moving to the add-on later: use the same `sensor_id` and the entities keep their history; the baseline database does not move (it starts learning again).