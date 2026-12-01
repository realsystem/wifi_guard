# UNODE Wi-Fi Guard C5: development log

Passive-only wireless security observation on the ESP32-C5, this repository's only sensor (the ESP8266 version was removed).
Design base: the owner's implementation prompt (phases 0-7). The security observation subsystem never transmits.

## Owner decisions (2026-11-29)
- Board: a generic ESP32-C5 dev board (brand not confirmed as Espressif). 4 MB flash, no PSRAM, no SD card assumed.
- 5 GHz: default channel list (non-DFS only) is acceptable.
- Rogue-AP trust: reuse the existing 48 h baseline-learning approach of the add-on, not a hand-written trusted list.
- MQTT: enable it earlier than phase 6. It stays an explicit opt-in per device (default boot mode remains USB-only, receive-only).
- Repository: https://github.com/realsystem/wifi_guard (this firmware lives in `firmware/wifi_guard_c5/`).

## Status

| Phase | State |
|---|---|
| 0 Inspection | Done |
| 1 Foundation | Done, verified on hardware (merged, PR #1) |
| 2 Wi-Fi inventory | **Built and verified on hardware 2026-11-29; host tests pass in CI (106 checks, ASan + UBSan)** (PR #2) |
| 3 HA integration | Receiver tested on a PC (17 tests, replay of a real capture); **not yet run inside Home Assistant** |
| 4 Security detection | Deauth/disassoc detection built, run on the board; rogue-AP checks come from the add-on's baseline events. Per-client tracking deliberately not built (see Scope decisions) |
| 5 BLE | **Not built** (see Scope decisions) |
| 6 MQTT from the board | **Not built** (see Scope decisions). MQTT is published by the add-on |
| 7 Hardening | Serial configuration (GET/SET/SAVE/RESET/REBOOT) built and verified on the board, persistence across reboot verified. 24 h soak, Home Assistant run and USB replug tests still open |

## Scope decisions (2026-12-01, made while finishing the C5-only repository: owner to confirm or reverse)
- **No MQTT from the board.** The board must not associate with a network: while associated the radio stays on the access point's channel, so hopping
  and therefore monitoring stop, and "never connects" is a safety rule of this project. The add-on already publishes to MQTT. This replaces the earlier
  decision to enable MQTT early; a second, separate board (or Ethernet) would be needed for it.
- **No BLE.** Wi-Fi, BLE and 802.15.4 share one radio path: BLE scanning would cut the already small listening share (about 8 % per channel) and does
  not help protect the Wi-Fi network. Recommendation: a second board if BLE awareness is ever wanted.
- **No per-client tracking.** Probe and association requests are only counted (`wifi` counters). Client MAC addresses are randomised by modern phones, and
  storing them would track people in the house and neighbours without helping detection.
### Phase 2: what exists
- `frame_parser` (pure C, no ESP-IDF): management header, beacon/probe response (SSID, channel from DS/HT elements, RSN/WPA security,
  PMF flags), probe request, association/reassociation request, deauth/disassoc. Strict mode and a lenient mode for cut-off copies
  (`partial`, security stays UNKNOWN rather than guessing OPEN). `wg_sanitize_ssid` makes SSIDs valid UTF-8 before they go into JSON.
- `wifi_monitor`: Wi-Fi driver in null mode, band mode auto (2.4 + 5 GHz), country US, promiscuous filter = management frames only, callback copies
  up to 448 bytes into a 16-slot queue (never blocks; drops are counted).
- `ap_inventory`: 256 entries (96 overflowed: 264 evictions in 82 min), keyed by BSSID, least-recently-seen replacement, no dynamic allocation.
- `wifi_pipeline`: parse, update inventory, emit `event` (`wifi.ap.observed`, `wifi.ap.changed`), `inventory` snapshots every 60 s.
- `channel_scheduler`: channels 1, 6, 11 and 36, 40, 44, 48, 149, 153, 157, 161, 165 (non-DFS, US); dwell 2000 ms (config 100-10000);
  a `diagnostic` message after every cycle with per-channel visits, frames, dwell time and failures.
- `tools/check_passive.py`: fails if the sources use a transmit, connect, active-scan, ESP-NOW, BLE-advertise/connect or 802.15.4-transmit API.
  Verified to catch a deliberately planted violation.
- Config schema 2 adds `wifi_enabled`, `wifi_band_24`, `wifi_band_5`, `channel_dwell_ms`. Partition table: one 3 MB app slot (the Wi-Fi build is 0.89 MB,
  BLE and MQTT are still to come); no OTA.

### Phase 2: measured on the board (COM8), 100 s run
- 65 APs in the inventory (42 on 2.4 GHz, 23 on 5 GHz); 2059 management frames received, 1636 beacons, 123 probe responses;
  0 dropped (queue), 0 parse errors, 291 frames (14 %) longer than the 448-byte copy and handled by the lenient parser.
- Cycle time 24 009 ms against 24 000 ms expected (12 channels x 2000 ms). 5 GHz channels 149, 161 and 165 heard no frames and 153 only 4 in this run,
  so either nothing transmits there nearby or those channels are heard poorly; not distinguishable with this data.
- Reference check (hardware test 4): the PC's own adapter listed two networks. Both were in the C5 inventory with identical BSSID, channel, security
  (WPA2; WPA3 with management-frame protection required) and hidden-SSID status. Two is a small reference; the C5 saw 65 where the PC saw 2.
- 27 of the 65 entries have no visible SSID (hidden or extra BSSIDs of multi-SSID access points). This is plausible but was not checked individually.
- Heap with Wi-Fi running: 183 212 bytes free, minimum 175 376, flat over the 100 s (it was 323 060 before Wi-Fi started). Tasks: 7.

### Phase 4: deauth detection
- Firmware: `deauth_tracker` counts deauth/disassoc frames per (sender, receiver, kind, protected) in a 16-entry table; once per hop cycle
  (about 24 s) the pipeline sends one `wifi.deauth.summary` event per entry (and `wifi.deauth.overflow` for frames that did not fit). A flood costs
  at most 17 lines per cycle. Host tests in CI.
- Add-on thresholds (per summary, so per 2 s of listening on one channel): 10+ unprotected frames from one sender to one receiver = warning,
  30+ = high; 3+ to broadcast = high; 20+ frames beyond the 16 tracked pairs in a cycle = `deauth_flood` (forged senders). Protected (802.11w) frames
  are ignored: they cannot be forged. Every message carries the listening share (about 8 % per channel).
- Measured on the board, 10 min of ordinary traffic: 7 summaries, 35 frames, all unprotected, all sent by access points to clients, mostly
  reason 7 (routine). One burst of 15 frames (reason 2, channel 36): it would have been a false high alert at the first threshold (10 = high), so
  10-29 is only a warning. No attack was simulated: the thresholds are not validated against a real deauth attack, and sending one is outside this
  project (the sensor never transmits); test it only on your own network with your own equipment.
- A deauth with a forged AP address looks like the AP's own frame. Only protected-management-frame networks (WPA3 or PMF) resist it.

### Not verified yet
- Host unit tests cover only the parser. They have not run on the dev PC (no compiler); they run in GitHub Actions. Not covered by any test: `ap_inventory`, the pipeline, the scheduler (hardware-checked only).
- NVS-corrupt fallback. (Save/load across reboot and reset to defaults: verified on the board 2026-12-01 through the serial commands.)
- Long-run stability (design asks for 24 h), USB unplug/replug behaviour, behaviour with a very busy RF environment (queue drops).
- Real 802.11w deauth, association and probe-request traffic parsing on live air (the counters exist; only beacons and probe responses were seen).

## Findings carried from phase 0
- Reusable from `ha_addon/wifi_guard/`: options schema, MQTT discovery + availability, SQLite inventory, 48 h baseline, "seen in N scans" confirmation.
- ESP-IDF 5.5.6 supports `esp32c5`. Wi-Fi, BLE and 802.15.4 share one RF path, so Wi-Fi and BLE monitoring must take turns.
- The board enumerates as native USB-Serial/JTAG and re-enumerates on every reset; the boot message is sent 3 s after start.
- The rx control block of the C5 has a 4-bit channel field, which cannot hold 5 GHz channel numbers, so the firmware records the channel it set and
  prefers the channel announced inside the frame.

## Unresolved issues and open questions
1. **No host compiler on this PC.** A throwaway `pip install ziglang` was declined by the permission system, so the parser tests run in CI
   (`.github/workflows/host-tests.yml`: gcc, AddressSanitizer + UBSan, then `check_passive.py`): 106 checks, 0 failed on PR #2.
   `ap_inventory.c` is also pure C and should get host tests next (eviction, hidden-SSID handling, change detection).
2. `timestamp` is the chip's retained RTC time, not wall-clock UTC. Phase 3: the add-on stamps receive time, or add time sync.
3. Serial configuration exists (docs/serial-protocol.md). The first command after opening the port can be lost because opening the port resets the board: wait about 5 s.
4. Hop timing means any one channel is heard only 2 s of every 24 s. Short events (a deauth burst of a few frames) can be missed entirely.
   Phase 4 must report the coverage fraction next to any "no deauth seen" statement.
5. 5 GHz channel list and the US country code are assumptions, not confirmed with the owner.
6. MQTT credentials for a direct-from-device mode need a broker user and the ACL rollout that is still pending for the UNODE nodes.
7. `PROJECT_VER` is set by hand in `CMakeLists.txt`.
8. Neighbouring networks' names and BSSIDs appear in captures. Never commit capture files or paste them into issues.

## Next
Phase 3 (HA integration): extend the existing add-on to read this protocol (serial discovery, inventory, availability, entities), or first fix
issue 1 so the parser is covered by tests that actually run.
