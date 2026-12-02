# UNODE Wi-Fi Guard C5: development log

Passive-only wireless security observation on the ESP32-C5, this repository's only sensor (the ESP8266 version was removed).
Design base: the owner's implementation prompt (phases 0-7). The security observation subsystem never transmits.
This file is the log: status, decisions, measurements, open problems. Add numbers here; do not delete unflattering ones.
Overview: `../../README.md`. Design of the parts: `../../docs/architecture.md`. How to work on it: `../../CONTRIBUTING.md`.

## Owner decisions
- 2026-11-29: board is a generic ESP32-C5 dev board (brand not confirmed as Espressif), 4 MB flash, no PSRAM, no SD card assumed.
- 2026-11-29: the default 5 GHz channel list (non-DFS only) is acceptable.
- 2026-11-29: rogue-AP trust reuses the 48 h baseline-learning approach, not a hand-written trusted list.
- 2026-11-29: MQTT was to be enabled earlier than phase 6 (see "Scope decisions": it is published by the receiver, not by the board).
- 2026-12-01: **US regulatory domain confirmed** (country code `US`, channel list for the US).
- 2026-12-01: the C5 stays plugged into the owner's Windows PC; the receiver runs there as a scheduled task and sends MQTT to the Home Assistant Pi.
  Bluetooth is not wanted.
- Repository: https://github.com/realsystem/wifi_guard (this firmware lives in `firmware/wifi_guard_c5/`).

## Status (2026-12-01)

| Phase | State |
|---|---|
| 0 Inspection | Done |
| 1 Foundation | Done, verified on hardware |
| 2 Wi-Fi inventory | Done, verified on hardware (measurements below) |
| 3 Home Assistant integration | Done and running in the owner's Home Assistant since 2026-12-01 (receiver on a PC, MQTT to the Pi, dashboard `ha_addon/dashboard.json`). The Home Assistant add-on form has never been run on the Pi |
| 4 Security detection | Deauth/disassoc detection built and run on real traffic; rogue-AP checks come from the receiver's baseline events. Per-client tracking deliberately not built |
| 5 BLE | Not built, not wanted |
| 6 MQTT from the board | Not built, by design (see Scope decisions). MQTT is published by the receiver |
| 7 Hardening | Serial configuration built and verified; silent-port watchdog and PC scheduled task added after a real USB replug failure. 24 h soak and some tests still open (see "Not verified yet") |

## Scope decisions (2026-12-01; the owner has accepted the result, reverse them explicitly if wanted)
- **No MQTT from the board.** The board must not associate with a network: while associated the radio stays on the access point's channel, so hopping
  and therefore monitoring stop, and "never connects" is a safety rule of this project. A second, separate board (or Ethernet) would be needed for it.
- **No BLE.** Wi-Fi, BLE and 802.15.4 share one radio path: BLE scanning would cut the already small listening share (about 8 % per channel) and does
  not help protect the Wi-Fi network. If BLE awareness is ever wanted, use a second board.
- **No per-client tracking.** Probe and association requests are only counted (`wifi` counters). Client MAC addresses are randomised by modern phones, and
  storing them would track people in the house and neighbours without helping detection.

## What exists
- `frame_parser` (pure C): management header, beacon/probe response (SSID, channel from DS/HT elements, RSN/WPA security, PMF flags), probe request,
  association/reassociation request, deauth/disassoc. Strict mode and a lenient mode for cut-off copies (`partial`, security stays UNKNOWN rather than
  guessing OPEN). `wg_sanitize_ssid` makes SSIDs valid UTF-8 before they go into JSON.
- `wifi_monitor`: Wi-Fi driver in null mode, band mode auto (2.4 + 5 GHz), country US, promiscuous filter = management frames only, callback copies up to 448 bytes
  into a 16-slot queue (never blocks; drops are counted).
- `ap_inventory`: 256 entries (96 overflowed: 264 evictions in 82 min), keyed by BSSID, least-recently-seen replacement, no dynamic allocation.
- `wifi_pipeline`: parse, update inventory, emit `event` (`wifi.ap.observed`, `wifi.ap.changed`, `wifi.deauth.summary`), `inventory` snapshots every 60 s.
- `channel_scheduler`: channels 1, 6, 11 and 36, 40, 44, 48, 149, 153, 157, 161, 165 (non-DFS, US); dwell 2000 ms (config 100-10000); a `diagnostic` message after every cycle.
- `deauth_tracker`: counts deauth/disassoc per (sender, receiver, kind, protected) in 16 slots, drained once per cycle.
- `config_manager`, `config_validate`, `config_cmd`, `serial_commands`: NVS settings (schema 2), validation, `GET/SET/SAVE/RESET/REBOOT` over USB.
- `tools/check_passive.py`: fails if the sources use a transmit, connect, active-scan, ESP-NOW, BLE-advertise/connect or 802.15.4-transmit API. Verified to catch a deliberately planted violation.
- `tools/run_host_tests.sh`: everything that needs no board (C tests with ASan/UBSan, passive check, receiver tests); CI runs it.
- Partition table: one 3 MB app slot (the build is 0.89 MB); no OTA update.

## Measurements

### Wi-Fi inventory, board COM8, 100 s run (2026-11-29)
- 65 APs in the inventory (42 on 2.4 GHz, 23 on 5 GHz); 2059 management frames received, 1636 beacons, 123 probe responses;
  0 dropped (queue), 0 parse errors, 291 frames (14 %) longer than the 448-byte copy and handled by the lenient parser.
- Cycle time 24 009 ms against 24 000 ms expected (12 channels x 2000 ms). 5 GHz channels 149, 161 and 165 heard no frames and 153 only 4 in this run.
  Over 82 minutes: channel 157 was busy (19 069 frames) while 149, 153, 161, 165 heard 137, 64, 20 and 15. Whether the quiet channels are truly quiet or heard poorly is unknown.
- Reference check: the PC's own adapter listed two networks. Both were in the C5 inventory with identical BSSID, channel, security (WPA2; WPA3 with management-frame protection
  required) and hidden-SSID status. Two is a small reference; the C5 saw 65 where the PC saw 2.
- Hidden names: 27 of 65 entries in that run, 36 of 96 in a later snapshot. Plausible (extra BSSIDs of multi-SSID access points) but not checked individually.
- Heap with Wi-Fi running: about 160-183 KB free, flat (323 060 before Wi-Fi started). Tasks: 7-8.
- 82 min later: 167 770 frames, 0 dropped, 0 parse errors, 96 APs (table was full then; raised to 256: 0 evictions afterwards).

### Deauth detection, 10 min of ordinary traffic (2026-12-01)
- Firmware counts per sender/receiver pair and reports one summary per cycle, so a flood costs at most 17 USB lines per cycle.
- Receiver thresholds (per summary, so per about 2 s of listening on one channel): 10+ unprotected frames from one sender to one receiver = warning, 30+ = high;
  3+ to broadcast = high; 20+ frames beyond the 16 tracked pairs in a cycle = `deauth_flood`. Protected (802.11w) frames are ignored: they cannot be forged.
- Real traffic: 7 summaries, 35 frames, all unprotected, all sent by access points to clients, mostly reason 7 (routine). One burst of 15 frames (reason 2, channel 36)
  would have been a false high alert at the first threshold, so 10-29 is only a warning.
- No attack was simulated: the thresholds are not validated against a real deauth attack, and sending one is outside this project (the sensor never transmits);
  test it only on your own network with your own equipment. A deauth with a forged AP address looks like the AP's own frame; only networks with protected management frames resist it.

### Serial configuration (2026-12-01)
Bad values, unknown keys and unknown commands are rejected with the board unchanged; a saved dwell of 1000 ms survived a reboot and the hop cycle became 12 s;
`RESET` plus reboot restored the defaults. The first command after opening the port can be lost (opening the port resets the board).

### In Home Assistant (2026-12-01)
13 entities appear through MQTT discovery and fill with live data; a dashboard and the default Overview use them. A first real run found a false alert
(a hidden network revealing its name was reported as an SSID change; fixed) and the USB-replug failure below (fixed).

## Real failures found by using it
- Inventory table of 96 entries overflowed in a dense neighbourhood (264 evictions in 82 min) -> 256.
- Deauth burst threshold produced a false high alert on a benign 15-frame burst -> warning below 30.
- After a USB replug the receiver reopened the port while Windows was still re-enumerating it; the open succeeded but no data ever arrived and nothing noticed
  (sensor OFF in Home Assistant until a restart) -> the receiver reopens a port that is silent for 90 s.
- Task Scheduler alone did not restart a killed receiver (it only restarts a task that reports failure) -> the PC script restarts it itself after 15 s.
- Real replug test of the silent-port watchdog (2026-12-01): the C5 was unplugged for about 12 minutes and replugged; the receiver opened the port during re-enumeration (dead handle), the 90 s watchdog reopened it, and the boot message arrived 94 s after the replug; Home Assistant showed the sensor online again with no manual step.
- That replug also raised a false high alert, "alive but no scan completed for 934 s": the stale-scan timer still counted from before the outage -> the timer now restarts when the sensor's boot message arrives (test added; it fails without the fix).
- Home Assistant's own MQTT client had been disconnected since its host booted ("Not authorized"), so no discovery message was seen -> reloading the MQTT integration fixed it.

## Not verified yet
- 24 h stability (heap flat, no drops, sensor never offline): the receiver has run continuously only since 2026-12-01 10:27. Check free heap, frames dropped and uptime in Home Assistant.
- A real logoff/login or reboot with the scheduled task. (A real USB replug with the silent-port watchdog: VERIFIED 2026-12-01 19:16-19:17, see below.)
- NVS-corrupt fallback. Behaviour under very busy RF (queue drops).
- Real 802.11w deauth and association traffic on live air (only beacons, probe responses and plain deauths were seen).
- No host test covers `ap_inventory.c` (pure C and testable: eviction, hidden-SSID handling, change detection), the pipeline or the scheduler.
- The Home Assistant add-on form on the Pi (memory cost, USB power on a Pi that showed undervoltage warnings).
- `build.ps1` with a standalone ESP-IDF install (the first branch of the script).

## Unresolved issues and open questions
1. The 48 h baseline started 2026-12-01 about 09:23 and ends about 09:23 on 2026-12-03. Everything heard until then is trusted, including neighbours' networks.
   The clock is wall-clock time: receiver downtime leaves gaps. Review the enrolled networks afterwards, then watch for false alerts and tune.
2. The sensor hears each channel about 8 % of the time; short events can be missed. Every deauth message states the share.
3. Why channels 149, 153, 161, 165 hear so little is unknown (see measurements).
4. `timestamp` in messages is uptime-based, not wall-clock UTC; the receiver stamps receive time.
5. The sensor's MQTT login is a Home Assistant user, and Mosquitto has no per-user topic rules for such users: it can publish anywhere. The ACL rollout is a separate pending task.
6. The firmware version entity shows "unknown" until the board resets while the receiver is running (the boot message is sent 3 s after start).
7. `PROJECT_VER` is set by hand in `CMakeLists.txt`.
8. Neighbouring networks' names and BSSIDs appear in captures, in the receiver's SQLite file and in alert texts (also in Home Assistant history). Never commit capture files or paste them into issues.

## Findings carried from phase 0
- ESP-IDF 5.5.6 supports `esp32c5`. Wi-Fi, BLE and 802.15.4 share one RF path.
- The board enumerates as native USB-Serial/JTAG and re-enumerates on every reset; the boot message is sent 3 s after start.
- The rx control block of the C5 has a 4-bit channel field, which cannot hold 5 GHz channel numbers, so the firmware records the channel it set and
  prefers the channel announced inside the frame.
- The task watchdog must be fed more often than its timeout (10 s here): the heartbeat task feeds it every second.

## Next
Wait for the baseline (2026-12-03), review it, and run the 24 h check. Then the open tests above. Optional: host tests for `ap_inventory.c`, and the add-on on the Pi once its memory and USB power are measured.
