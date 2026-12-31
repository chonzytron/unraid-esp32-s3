#!/usr/bin/env python3
"""Renders every screen to sim/out/*.png from made-up data. Needs Pillow and a built preview."""
import json, os, subprocess, sys, tempfile
from PIL import Image

here = os.path.dirname(os.path.abspath(__file__))
srv = f"{here}/../server"
sys.path.insert(0, srv)
os.makedirs(f"{here}/out", exist_ok=True)


def status(scene):
    d = tempfile.mkdtemp()
    subprocess.run([sys.executable, f"{srv}/make_sample.py", d, scene], check=True)
    os.environ.update(EMHTTP_DIR=f"{d}/emhttp", NOTIFY_DIR=f"{d}/notifications", SHARE_DIR=f"{d}/run")
    import importlib, server
    importlib.reload(server)
    s = server.status()
    s.update(up=18 * 86400, cpu={"p": 23, "t": 52}, ram={"p": 61, "u": 19.1, "tot": 31.2}, net={"rx": 84.2, "tx": 12.4})
    s["tz"] = 8 * 3600
    return s


def shot(page, data, out):
    p = tempfile.mktemp()
    json.dump(data, open(p + ".json", "w"), ensure_ascii=False)
    subprocess.run([f"{here}/build/preview", page, p + ".json", p], check=True)
    Image.frombytes("RGB", (800, 480), open(p, "rb").read(), "raw", "BGR;16").save(f"{here}/out/{out}.png")


ok, bad, chk = status("healthy"), status("problem"), status("check")
shot("overview", ok, "1-overview")
shot("overview", bad, "2-problem")
shot("overview", chk, "3-parity-check")
shot("drives", bad, "4-drives")
shot("containers", bad, "5-containers")
shot("alerts", bad, "6-alerts")
shot("lost", ok, "7-server-lost")
shot("nowifi", ok, "8-wifi-lost")
shot("start", ok, "9-starting")
shot("setup", ok, "10-setup")
# A big server, to check the layout holds
big = json.loads(json.dumps(ok))
d = [x for x in ok["drv"] if x["k"] == 1][0]
big["drv"] = ok["drv"][:2] + [dict(d, n=f"Disk {i}", s=str(i), u=(i * 37) % 100, z=int(i % 4 == 0), t=-1 if i % 4 == 0 else 30 + i % 9) for i in range(1, 22)] + ok["drv"][-1:]
big["ups"] = {"st": "ONLINE", "chg": 100, "min": 34, "load": 12, "bat": 0}
shot("overview", big, "11-24-drives")
