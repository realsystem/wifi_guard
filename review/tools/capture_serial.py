import json, sys, time, serial, collections
port, secs, out = sys.argv[1], int(sys.argv[2]), sys.argv[3]
ser = serial.Serial(port, 115200, timeout=1)
ser.dtr = False; ser.rts = True; time.sleep(0.1); ser.rts = False   # pulse reset (EN) like esptool
t0 = time.time(); lines = []
with open(out, "w", encoding="utf-8") as f:
    while time.time() - t0 < secs:
        raw = ser.readline()
        if raw:
            s = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            f.write(f"{time.time()-t0:7.2f} {s}\n"); lines.append((time.time()-t0, s))
ser.close()
kinds = collections.Counter(); bad = []; obs = []; scans = {}; up = []
for t, s in lines:
    try: m = json.loads(s)
    except Exception: bad.append(s[:60]); continue
    if not isinstance(m, dict): bad.append(s[:60]); continue
    k = m.get("type"); kinds[k] += 1
    if "uptime_ms" in m: up.append(m["uptime_ms"])
    if k == "observation": obs.append(m)
    if k == "scan_complete": scans[m["scan_id"]] = (t, m["network_count"])
print("lines:", len(lines), "| by type:", dict(kinds), "| not valid JSON:", len(bad), bad[:5])
print("boot:", [json.loads(s) for t, s in lines if s.startswith('{"type":"boot"')][:1])
print("uptime_ms monotonic (no reboot):", all(b >= a for a, b in zip(up, up[1:])), "| first", up[:1], "last", up[-1:])
print("scans completed:", len(scans), "| networks per scan:", [v[1] for v in scans.values()], "| seconds at which each completed:", [round(v[0], 1) for v in scans.values()])
per = collections.Counter(m["scan_id"] for m in obs)
print("observation lines per scan:", dict(per), "(must equal the scan_complete counts)")
print("channels seen:", sorted(collections.Counter(m["channel"] for m in obs).items()))
print("auth modes:", dict(collections.Counter(m["auth"] for m in obs)), "| hidden:", sum(1 for m in obs if m["hidden"]), "| distinct BSSIDs:", len({m["bssid"] for m in obs}))
print("rssi range:", min((m["rssi"] for m in obs), default=None), "to", max((m["rssi"] for m in obs), default=None))
hb = [json.loads(s) for t, s in lines if s.startswith('{"type":"heartbeat"')]
print("free_heap in heartbeats:", [h["free_heap"] for h in hb][:8])
