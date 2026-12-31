#!/usr/bin/env python3
"""Renders every screen to sim/out/*.png against a pretend Unraid server.
usage: render.py path/to/generated-schema.graphql   (needs Pillow, node with graphql, and a built preview)"""
import os, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from PIL import Image

here = os.path.dirname(os.path.abspath(__file__))
os.makedirs(f"{here}/out", exist_ok=True)
SHOTS = [  # file, scene, page
    ("1-stats", "healthy", "stats"), ("2-containers", "healthy", "containers"),
    ("3-stats-problem", "problem", "stats"), ("4-containers-problem", "problem", "containers"),
    ("5-parity-check", "check", "stats"), ("6-drives", "problem", "drives"), ("7-alerts", "problem", "alerts"), ("x-alerts-quiet", "healthy", "alerts"),
    ("8-server-lost", "healthy", "lost"), ("9-setup", "healthy", "setup"),
    ("x-wifi-lost", "healthy", "nowifi"), ("x-starting", "healthy", "start"), ("x-rebuild", "rebuild", "stats"),
    ("x-array-stopped", "stopped", "stats"), ("x-big-stats", "big", "stats"), ("x-big-containers", "big", "containers"),
    ("x-big-drives", "big", "drives"),
]
scenes = sorted({s for _, s, _ in SHOTS})
ports = {s: 4100 + i for i, s in enumerate(scenes)}
servers = [subprocess.Popen(["node", f"{here}/mock_unraid.mjs", sys.argv[1], s, str(p)]) for s, p in ports.items()]


def shot(job):
    name, scene, page = job
    raw = tempfile.mktemp()
    subprocess.run([f"{here}/build/preview", str(ports[scene]), "test-key", page, raw, f"{here}/out/icons"], check=True)
    Image.frombytes("RGB", (800, 480), open(raw, "rb").read(), "raw", "BGR;16").save(f"{here}/out/{name}.png")
    os.remove(raw)


try:
    time.sleep(3)
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(shot, SHOTS))
finally:
    for s in servers: s.terminate()
