# Wi-Fi Guard standalone: phone link design (draft, 2026-11-28)

Goal: after a scan, the ESP8266 hands the list to the owner's Android phone, with no computer and no internet service.
The ESP8266 has Wi-Fi only (no Bluetooth/BLE), so the phone link is Wi-Fi.

## Flow

```
press FLASH -> passive scan (STA only, LEDs blink fast, ~5 s)
            -> results kept in RAM (last scan only)
            -> access point "WG-xxxx" comes up for 120 s (LEDs blink slowly: "ready for the phone")
phone app   -> asks Android to join WG-xxxx (system dialog) -> GET /scan -> shows/stores the list -> POST /done
ESP         -> access point goes down, LEDs dark; the next scan starts from STA-only mode again
```

The access point never runs during a scan (an AP+scan combination hops channels and drops clients), and it never runs
longer than the window.

## Security decisions

| Decision | Why |
|---|---|
| WPA2-PSK access point, random passphrase of 16+ characters, chosen per device and typed into the app once | The air link is encrypted; nobody nearby can join without it. |
| `max_connection = 1` | While the phone is connected nobody else can join. |
| AP only for 120 s after a scan, or until `POST /done` | Small exposure window; the AP is visible to every scanner in range, so keep it short. |
| A second secret in the HTTP header (`X-WG-Key`), same value check on every request | Stops any other app on the phone that happens to be bound to that network. |
| Optional: response signed with HMAC-SHA256 over (nonce from the app + JSON) | The app can prove the data is fresh and untampered. Add only if wanted: the PSK already gives confidentiality. |
| The ESP keeps only the last scan, in RAM; nothing about networks is written to flash | A lost board reveals no history. History and the baseline live on the phone. |
| No internet, no cloud, no Telegram token on the board | Nothing valuable to extract from the flash except the AP passphrase (rotate by reflashing). |
| Timestamps come from the phone | The ESP has no clock. |

## ESP interface (HTTP, 192.168.4.1, cleartext inside the WPA2 link)

- `GET /scan` -> `{"scan_id":N,"age_ms":...,"truncated":false,"networks":[{"ssid":"..","bssid":"..","channel":6,"rssi":-62,"auth":"WPA2","hidden":false}, ...]}`
  streamed in chunks (about 8 KB for 64 networks; do not build one big String).
- `GET /status` -> `{"state":"ready|scanning|idle","scan_id":N,"free_heap":...}`
- `POST /done` -> closes the AP at once.
- Everything else: 404. All requests need `X-WG-Key`.

## Android app

- Kotlin, one screen: "Scan now" hint, "Fetch", the table (strongest first), a "new since last time" marker, history list.
- Joins with `WifiNetworkSpecifier` + `ConnectivityManager.requestNetwork` (Android 10+; the user confirms a system dialog),
  then `bindProcessToNetwork` so HTTP goes through the ESP's Wi-Fi although it has no internet.
- Cleartext HTTP to 192.168.4.1 only (network security config), nothing else.
- Passphrase and `X-WG-Key` in Android Keystore-backed storage.
- The baseline/diff logic is the receiver's rules ported to the app: trusted after learning, new BSSID after two scans,
  open network outside the baseline, same name on another BSSID.
- Permissions to check against the current Android docs at build time: internet, network-state/change-network-state
  (and Wi-Fi/nearby-devices or location, depending on the Android version).

## Phases

1. Firmware: AP + the three endpoints; test from the phone's browser (no app): join WG-xxxx, open `http://192.168.4.1/scan`.
2. App: join + fetch + table.
3. App: history, baseline and diff.
4. Optional: HMAC signing, long press to toggle timed scanning.

## Known cautions

- Do not start the AP from the scan callback or while a scan runs; bring it up from `loop()` after results are copied.
- The AP name is visible to scanners (including this device's own scans); use a neutral name, not "wifi_guard".
- Android may drop a Wi-Fi network that has no internet; binding the process to the requested network avoids that.
- Test with the phone: this PC's only Wi-Fi adapter must stay on its own network.
