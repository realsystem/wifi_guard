# Wi-Fi Guard v1

Passive 2.4 GHz Wi-Fi beacon inventory sensor for NodeMCU ESP8266 (ESP-12E/12F),
with USB serial transport to a Home Assistant OS add-on.

## Scope and safety

- Receives Wi-Fi beacon information through the ESP8266 SDK's passive scan API.
- Does not associate with an access point.
- Does not send probe requests, deauthentication frames, forged frames, or credentials.
- Stores SSID, BSSID, channel, RSSI, advertised authentication mode, and observation times.
- Detection is heuristic: an unknown BSSID is not proof of an intruder.

The ESP8266 radio is 2.4 GHz only. This project does not inspect client traffic,
identify people, or reliably identify the physical owner/location of an AP.

## Repository layout

- `firmware/wifi_guard/wifi_guard.ino`: Arduino firmware.
- `ha_addon/wifi_guard/`: Home Assistant add-on and Python serial receiver.
- `ha_addon/repository.yaml`: local add-on repository metadata.

## Firmware build

1. Install Arduino IDE 2.x.
2. Add the ESP8266 Boards Manager URL:
   `https://arduino.esp8266.com/stable/package_esp8266com_index.json`
3. Install **esp8266 by ESP8266 Community**. Use a stable release; this project
   uses SDK interfaces present in the ESP8266 Arduino Core 3.x line.
4. Select **NodeMCU 1.0 (ESP-12E Module)**.
5. Open `firmware/wifi_guard/wifi_guard.ino`.
6. Set the board's flash size to match the module (typically 4 MB).
7. Compile and upload over USB.
8. Open Serial Monitor at **115200 baud**. Expect JSON Lines beginning with
   `boot`, then `heartbeat`, `observation`, and `scan_complete`.

The scan is passive and scans channels 1–11 (US 2.4 GHz channels). Each channel
uses a 300 ms passive dwell. A complete sweep therefore takes several seconds;
the 30-second interval is measured from scan start, not a hard real-time guarantee.

## Home Assistant OS add-on installation

This package is a local add-on repository. It is not published as a signed image.

1. Copy the `ha_addon` directory to `/addons/local/wifi_guard_repo` using the
   Home Assistant File editor / Samba / SSH add-on.
2. In **Settings → Apps → App store → ⋮ → Repositories**, add or refresh the
   local repository if required by your HA version. For a local repository,
   the directory must contain `repository.yaml`.
3. Install **Wi-Fi Guard Serial Receiver**.
4. Open its Configuration page and select the NodeMCU USB serial device.
   Prefer `/dev/serial/by-id/...` if offered.
5. Configure MQTT host and credentials. With the Mosquitto add-on, the host is
   commonly `core-mosquitto`, port `1883`; use an MQTT account accepted by that
   broker.
6. Start the add-on and check its log for `serial connected` and MQTT connection.
7. Add the discovered MQTT entities to a dashboard.

If your HA release presents the local add-on interface differently, follow the
current Home Assistant add-on documentation. The add-on requests only the
selected serial device rather than raw USB or all UART devices.

## Baseline / learning period

Default is 48 hours. During this window, observed BSSIDs are enrolled into the
baseline. This is convenient but has a security tradeoff: do not begin baseline
learning during a suspected incident. Start when the RF environment is known
and quiet, then inspect the baseline before treating it as trusted.

After learning, a new BSSID is only raised as an event after it appears in at
least two distinct scan cycles. A same-SSID/new-BSSID event is an investigation
hint, not proof of an evil twin. Authentication-mode changes for a previously
known BSSID are also reported.

SQLite database and baseline persist in `/data/wifi_guard.sqlite3`.

## Serial protocol

One JSON object per line:
- `boot`
- `heartbeat`
- `observation` (one AP per line)
- `scan_complete`
- `error`

The receiver accepts a line-oriented protocol and ignores malformed lines.

## Initial validation

1. Flash firmware and confirm JSON lines on Serial Monitor.
2. Connect the board directly to the Pi's USB port.
3. Select the serial device in the add-on configuration.
4. Confirm `wifi_guard_sensor_online` becomes `ON`.
5. Wait for the learning period to complete.
6. Temporarily enable a test AP you own with a distinct SSID; confirm it is
   recorded. After baseline learning, confirm it generates an event after
   two scans.
7. Change the test AP's security setting and verify the change event.
8. Disconnect USB and confirm the sensor goes offline after the heartbeat timeout.

## Limitations and operational notes

- ESP8266 is 2.4 GHz only; no 5 GHz coverage.
- Channel hopping means this is not simultaneous full-band capture.
- Hidden SSID handling depends on beacon contents and SDK behavior.
- RSSI is approximate and affected by antenna orientation, walls, and multipath.
- A BSSID can change legitimately after router resets, mesh changes, firmware
  updates, or radio replacement.
- The scan's advertised auth mode is not a full cryptographic audit.
- This is an inventory/alerting sensor, not an IDS capable of proving malicious
  activity.
