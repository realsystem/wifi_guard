#!/usr/bin/env python3
"""Fails if the firmware sources use any API that transmits or actively probes.

The security observation code must stay receive-only (design section 4). This is a guard against
accidents, not a proof: it looks for known transmit/connect/scan calls in main/*.c and *.h.
Run:  python tools/check_passive.py     (exit code 0 = clean)
"""
import pathlib
import re
import sys

FORBIDDEN = [
    r"esp_wifi_80211_tx", r"esp_wifi_internal_tx", r"esp_wifi_connect", r"esp_wifi_scan_start",
    r"esp_wifi_set_mode\s*\(\s*WIFI_MODE_(STA|AP|APSTA|NAN)\b", r"esp_now_send", r"esp_now_init",
    r"esp_wifi_ftm", r"esp_wifi_action_tx", r"esp_wifi_remain_on_channel", r"esp_wifi_send_",
    r"esp_ble_gap_start_advertising", r"esp_ble_gap_config_adv", r"esp_ble_gattc_open", r"esp_ble_gap_connect",
    r"esp_ble_gatt_", r"ble_gap_connect", r"ble_gap_adv_start", r"ble_gap_ext_adv_start", r"esp_ieee802154_transmit",
    r"esp_netif_create_default_wifi", r"esp_wifi_set_mode\s*\(\s*WIFI_MODE_NULL",  # last one allowed below
]
ALLOWED = {r"esp_wifi_set_mode\s*\(\s*WIFI_MODE_NULL"}

root = pathlib.Path(__file__).resolve().parent.parent / "main"
bad = []
for path in sorted(list(root.glob("*.c")) + list(root.glob("*.h"))):
    text = path.read_text(encoding="utf-8", errors="replace")
    # drop comments so mentions in documentation do not trigger
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    for pat in FORBIDDEN:
        if pat in ALLOWED:
            continue
        for m in re.finditer(pat, text):
            line = text.count("\n", 0, m.start()) + 1
            bad.append(f"{path.name}:{line}: {m.group(0)}")

if bad:
    print("PASSIVE CHECK FAILED: transmit/active APIs found:")
    print("\n".join(bad))
    sys.exit(1)
print(f"passive check ok ({len(list(root.glob('*.c')))} C files scanned)")
