"""Readable view of what the Wi-Fi Guard board reports over USB: one table per completed scan, strongest signal first.

    python view.py COM3            # keep showing scans until Ctrl+C
    python view.py COM3 --once     # show one complete scan and exit
    python view.py COM3 --mask     # hide network names (for screenshots)

Only one program can use the serial port at a time: close the Arduino Serial Monitor and stop the add-on/receiver first.
Needs: pip install pyserial
"""

import json
import sys
import time

import serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
once, mask = "--once" in sys.argv, "--mask" in sys.argv


def name(m):
    if m.get("hidden"):
        return "<hidden>"
    ssid = m.get("ssid", "")
    if mask:
        return (ssid[:1] + "*" * 5) if ssid else "<hidden>"
    return "".join(c if c.isprintable() else "?" for c in ssid)[:32]


def show(rows, done, hb):
    rows = sorted(rows, key=lambda m: -m.get("rssi", -127))
    print(f"\nScan {done.get('scan_id')}  |  {done.get('network_count')} networks"
          f"{' (list truncated)' if done.get('truncated') else ''}  |  took {done.get('scan_ms', '?')} ms  |  {time.strftime('%H:%M:%S')}")
    if hb:
        print(f"Sensor: uptime {hb.get('uptime_ms', 0) // 1000} s, free heap {hb.get('free_heap')} B, "
              f"scans ok {hb.get('scans_ok')}, failures in a row {hb.get('scan_failures')}")
    print(f"{'Name':<34}{'BSSID':<19}{'Ch':>3}{'dBm':>6}  {'Security':<9}")
    print("-" * 74)
    for m in rows:
        flag = "  <-- OPEN" if m.get("auth") == "OPEN" else ""
        print(f"{name(m):<34}{m.get('bssid', '?'):<19}{m.get('channel', '?'):>3}{m.get('rssi', ''):>6}  {m.get('auth', '?'):<9}{flag}")


rows, hb = [], None
with serial.Serial(port, 115200, timeout=1) as ser:
    print(f"Listening on {port} at 115200 baud. A scan takes about 5 s and repeats every 30 s. Ctrl+C to stop.")
    try:
        while True:
            raw = ser.readline(4096)
            if not raw:
                continue
            try:
                m = json.loads(raw.decode("utf-8", errors="replace"))
            except ValueError:
                continue                      # boot-ROM noise
            if not isinstance(m, dict):
                continue
            kind = m.get("type")
            if kind == "observation":
                rows.append(m)
            elif kind == "heartbeat":
                hb = m
            elif kind == "error":
                print(f"[sensor error] {m.get('message')}")
            elif kind == "scan_complete":
                show([r for r in rows if r.get("scan_id") == m.get("scan_id")], m, hb)
                rows = []
                if once:
                    break
    except KeyboardInterrupt:
        pass
