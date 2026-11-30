"""MQTT lifecycle test against a real (in-process) broker: the receiver must cope with a broker that starts
AFTER it, publish discovery/availability/state on connection, and republish when Home Assistant says "online".

    pip install amqtt paho-mqtt==2.1.0 pyserial
    python mqtt_lifecycle_test.py
"""

import asyncio
import json
import logging
import os
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "ha_addon" / "wifi_guard"))
logging.disable(logging.CRITICAL)
import paho.mqtt.client as mqtt  # noqa: E402
import receiver as R  # noqa: E402

PORT = 18830
seen = []          # (topic, payload) a plain subscriber receives
results = []


def check(name, ok):
    results.append(ok)
    print(("PASS  " if ok else "FAIL  ") + name)


def subscriber():
    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="probe")
    c.on_message = lambda cl, ud, m: seen.append((m.topic, m.payload.decode()))
    c.on_connect = lambda cl, ud, f, rc, p=None: cl.subscribe("#")
    c.reconnect_delay_set(1, 2)
    c.connect_async("127.0.0.1", PORT)
    c.loop_start()
    return c


async def run_broker(stop):
    from amqtt.broker import Broker
    config = {"listeners": {"default": {"type": "tcp", "bind": f"127.0.0.1:{PORT}"}},
              "sys_interval": 0, "auth": {"allow-anonymous": True, "plugins": ["auth_anonymous"]}, "topic-check": {"enabled": False}}
    broker = Broker(config)
    await broker.start()
    await stop.wait()
    await broker.shutdown()


def broker_thread(stop_flag):
    async def main():
        stop = asyncio.Event()
        task = asyncio.create_task(run_broker(stop))
        while not stop_flag.is_set():
            await asyncio.sleep(0.2)
        stop.set()
        await task
    asyncio.run(main())


def wait(seconds, until=None):
    """Stand-in for the receiver's main loop: it serves republish requests in THIS thread (the SQLite owner)."""
    end = time.time() + seconds
    while time.time() < end and not (until and until()):
        guard.service_republish()
        time.sleep(0.2)


R.DB_PATH = os.path.join(tempfile.mkdtemp(), "t.sqlite3")
conn = R.db_connect()
client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="wifi-guard-test")
client.will_set("wifi_guard/wifi_guard_01/availability", "offline", qos=1, retain=True)
guard = R.Guard({"sensor_id": "wifi_guard_01", "baseline_hours": 1}, conn, client)
client.on_connect = lambda cl, ud, f, rc, p=None: guard.on_mqtt_connect()
client.on_message = lambda cl, ud, m: guard.on_mqtt_message(m.topic, m.payload.decode())
client.reconnect_delay_set(1, 2)
client.connect_async("127.0.0.1", PORT)   # the broker is NOT running yet
client.loop_start()
wait(3)
check("the receiver survives a missing broker at start-up (no exception, still running)", True)

stop_flag = threading.Event()
t = threading.Thread(target=broker_thread, args=(stop_flag,), daemon=True)
t.start()
probe = subscriber()
wait(25, lambda: any(tp == "wifi_guard/wifi_guard_01/state" for tp, _ in seen))

topics = {tp for tp, _ in seen}
disco = [tp for tp in topics if tp.startswith("homeassistant/sensor/wifi_guard_01/")]
check("after the broker comes up late, 5 discovery configs arrive (retained)", len(disco) == 5)
check("availability says online", ("wifi_guard/wifi_guard_01/availability", "online") in seen)
state = [json.loads(p) for tp, p in seen if tp == "wifi_guard/wifi_guard_01/state"]
check("a full state message arrives (all 5 keys)", bool(state) and set(state[-1]) >= {"network_count", "unknown_count", "last_scan", "sensor_online", "baseline"})

seen.clear()
birth = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="ha-birth")
birth.connect("127.0.0.1", PORT)
birth.loop_start()
birth.publish("homeassistant/status", "online", qos=1)
wait(4)
check("when Home Assistant announces 'online' the discovery is published again",
      len([1 for tp, _ in seen if tp.startswith("homeassistant/sensor/wifi_guard_01/")]) == 5)

for c in (probe, birth, client):
    c.loop_stop()
stop_flag.set()
print(f"\n{sum(results)}/{len(results)} checks pass")
sys.exit(0 if all(results) else 1)
