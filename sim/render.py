#!/usr/bin/env python3
"""Renders every screen to sim/out/*.png against a pretend Unraid server.
usage: [WEATHER=weather.json PHOTO=any.jpg] render.py path/to/generated-schema.graphql   (needs Pillow, node with graphql, and a built preview)"""
import os, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from PIL import Image

here = os.path.dirname(os.path.abspath(__file__))
os.makedirs(f"{here}/out", exist_ok=True)
SHOTS = [  # file, scene, page
    ("1-stats", "healthy", "stats"), ("2-containers", "healthy", "containers"),
    ("3-usage", "healthy", "usage"), ("w-weather", "healthy", "weather"), ("p-photos", "healthy", "photos"), ("t-todos", "healthy", "todos"), ("c-calendar", "healthy", "calendar"), ("x-todos-empty", "healthy", "todos-empty"), ("x-todos-problem", "problem", "todos-problem"), ("x-photos-problem", "problem", "photos"), ("4-one-container", "healthy", "box:photos"), ("5-are-you-sure", "healthy", "sure:photos"),
    ("6-stats-problem", "problem", "stats"), ("7-containers-problem", "problem", "containers"), ("8-alerts", "problem", "alerts"),
    ("x-busy", "healthy", "busy:photos"), ("x-denied", "healthy", "denied:photos"), ("x-stopped", "problem", "box:downloads"), ("x-unwell", "problem", "box:cameras"),
    ("x-parity-check", "check", "stats"), ("x-drives", "problem", "drives"), ("x-alerts-quiet", "healthy", "alerts"),
    ("x-server-lost", "healthy", "lost"), ("x-setup", "healthy", "setup"),
    ("x-wifi-lost", "healthy", "nowifi"), ("x-starting", "healthy", "start"), ("x-rebuild", "rebuild", "stats"),
    ("x-array-stopped", "stopped", "stats"), ("x-big-stats", "big", "stats"), ("x-big-containers", "big", "containers"),
    ("x-big-drives", "big", "drives"), ("x-big-usage", "big", "usage"),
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
