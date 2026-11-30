# Wi-Fi Guard v1: review and hardware test (2026-11-28)

Tested on an ESP8266EX NodeMCU (MAC 38:2b:78:03:7e:6e, 4 MB flash, ESP8266 Arduino core 3.1.2, CLI 1.6.0) in a normal
suburban RF environment. The first version of this review left your files untouched; the fixes were then **applied** (see the last section).
This folder holds: your original files (`original_draft/`), the tested fixed sketch, the check and capture scripts, and a
backup of the board's original flash.

## Result in one line

The draft firmware as written **never scans** (every attempt is rejected while the heartbeat says "alive"); with that fixed it
**crashes in the scan callback**; with both fixed it runs stably. The receiver has five confirmed behaviour bugs.

## Firmware (`firmware/wifi_guard/wifi_guard.ino`)

| # | Finding | Evidence | Fix (in `wifi_guard_fixed/`) |
|---|---|---|---|
| F1 | **The radio is switched off, so no scan ever starts.** `WiFi.disconnect(true)` after `WiFi.mode(WIFI_STA)` powers the Wi-Fi off. | Draft on the board: `scan_start_rejected` at 0.7 s, 30.6 s, 60.7 s, ... for 2 minutes; a diagnostic print showed `opmode 0` (NULL mode). | `WiFi.disconnect(false)`; `opmode:1` is now in the boot line. |
| F2 | **`yield()` inside the scan callback panics the chip.** The callback runs in SDK SYS context. | With F1 fixed: first observation printed, then `Panic core_esp8266_main.cpp:191 __yield ... ctx: sys`, reboot loop. | The callback only copies results into a static table (no Serial, no yield); `loop()` prints them. |
| F3 | **Alive but blind is invisible.** The heartbeat does not depend on scanning; a scan that never completes would never be noticed. | F1 behaved exactly like this. | Scan timeout (20 s), failure counter, restart after 5 failures; heartbeat carries `scans_ok`, `scan_failures`, `last_scan_age_ms`. |
| F4 | `ap->ssid_len` is used unclamped; the table is 32 bytes. | Code reading only (not triggered). | Clamped to 32. |
| F5 | The `boot` line is lost: the chip prints ~300 bytes of boot-ROM noise without a newline, and the JSON lands on the same line. | Found inside a 300-byte noise line in the capture. | `Serial.println()` before the boot JSON. |
| F6 | README says channels 1-11; the code sets `channel = 0` and never uses `FIRST_CHANNEL`/`LAST_CHANNEL`. | Code reading; I saw only channels 1-11 in practice (none on 12-13 here). | Not changed: pick one (enforce with `wifi_set_country`, or fix the README). |

Fixed firmware, measured: 5 scans in a row at the 30 s interval, 23-30 networks per scan, observation counts equal the
`scan_complete` counts every time, no reboot, uptime monotonic, free heap flat (48552 bytes), first scan ~5.2 s. The SSID
`\u00XX` escaping makes non-ASCII names appear as Latin-1; not changed.

## Receiver (`ha_addon/wifi_guard/receiver.py`), `tools/receiver_checks.py` (5 of 6 checks FAIL on the draft)

| # | Finding | Effect |
|---|---|---|
| R1 | `trusted` is never set to 1, and `unknown_count` counts APs first seen since learning *started*. | "Unclassified BSSIDs" always equals the number of networks. |
| R2 | Because nothing is trusted, `ssid_collision` and `open_ap` fire for the baseline itself once learning ends. | 12 false events when the 43 networks captured on the board were replayed through the receiver (10 collisions, 2 open). In this neighbourhood 6 of 17 named SSIDs sit on several BSSIDs (mesh / dual band). |
| R3 | A new BSSID raises an event on the first sighting; README says after two distinct scans. | 14 of 43 networks appeared in only 1 of 5 scans: expect noise. |
| R4 | `handle_line` crashes on JSON that is not an object (`123`, `[]`, `null`) or has bad field types; `run()` only catches `SerialException`/`OSError`. | The add-on process exits (no watchdog configured), the guard goes silent. |
| R5 | MQTT discovery is published once in the constructor and dropped if the client is not yet connected; `connect()` failure at start also exits the add-on. | Entities may never appear; use `on_connect` (republish) and `connect_async` with reconnect. |
| R6 | Smaller: unbounded `readline()`, unbounded `aps`/`events` tables, SSIDs (attacker-controlled) are logged raw, `sensor_online` is a text sensor (a `binary_sensor` with `device_class: connectivity` fits), no alert when scans go stale while heartbeats continue. | Hardening. |

## What the real-data tests say about the design

- Advertised auth, channel and SSID of a BSSID never changed across the 5 scans, so `auth_change` is not jittery (short sample).
- The passive scan found more BSSIDs than an active scan on the same board (43 vs 28 over 5 vs 3 scans; 25 in common). Hidden
  networks are common here (15 of 43 BSSIDs are always hidden, 2 of them open) so `open_ap` will fire on hidden open devices
  (a printer's Wi-Fi Direct, say).

## Not verified

- The Home Assistant add-on on the Pi (install, `usb: false` / `uart: false` with a `device(subsystem=tty)` option, MQTT
  timing, entities). Nothing was installed on the HA.
- 5 GHz (the chip cannot see it), channels 12-13, behaviour over days, auth values for WPA3/enterprise (2 BSSIDs read
  `UNKNOWN`), the SDK's AP-table limit (the fixed sketch keeps 64 and reports `truncated`).

## The board

It runs `wifi_guard_fixed`. Its original flash is in `board_backup/` (4 MB, ~95% blank, no stored Wi-Fi passwords). To
restore it: `python -m esptool --port COM3 write-flash 0 board_backup/esp8266_3e6e_original_flash.bin`.
Re-run the capture with `python tools/capture_serial.py COM3 120 run.log`.

## Applied (2026-11-28, after your go-ahead)

- `firmware/wifi_guard/wifi_guard.ino` is now the fixed sketch (F1-F5); `ha_addon/wifi_guard/receiver.py` has R1-R5 and most
  of R6 (scan-stale alert, bounded line length, printable SSIDs in logs/messages, event pruning after 90 days, availability
  topic instead of a half-empty last-will state). Both READMEs describe the new behaviour. Originals: `original_draft/`.
- F6 (channel range) was **not** decided for you: the code still scans whatever the SDK's regulatory domain allows, and the
  README now says so instead of "channels 1-11". Enforce 1-11 with `wifi_set_country` if you prefer.
- Not changed: `sensor_online` is still a text sensor (`ON`/`OFF`); non-ASCII SSID bytes are still escaped as Latin-1.
- Flashed to the board and run end to end through the receiver's own loop over USB (`tools/live_e2e.py COM3 100`): boot line
  parsed, 4 scans, 40 APs enrolled as trusted, 0 events, state `ON`, 5/5 discovery topics.
- `tools/receiver_checks.py`: 12/12 pass (5 of 6 failed on the draft). `tools/mqtt_lifecycle_test.py` runs the receiver
  against a real in-process MQTT broker that starts late: 5/5 pass. That test caught a bug in my first version of the fix
  (`on_connect` touched SQLite from paho's thread); the callback now only sets a flag and the main loop republishes.
- Still unverified: the Home Assistant add-on itself on the Pi (nothing installed there), Mosquitto with real credentials,
  behaviour over days (baseline completion after 48 h, event cooldowns), `device(subsystem=tty)` mapping on HAOS.
