#!/usr/bin/env python3
"""Writes made-up Unraid status files, for testing without a server.
usage: make_sample.py OUT_DIR healthy|problem|check|stopped"""
import json, os, sys, time

out, scene = sys.argv[1], sys.argv[2]
TB = 976562500  # KB in one decimal TB
now = int(time.time())


def disk(sec, typ, size, temp, used=None, **kw):
    d = dict(idx="0", name=sec, device="sdx", id=kw.pop("id"), transport="ata", rotational="1",
             size=int(size * TB), status="DISK_OK", temp=temp, spundown="0", numErrors="0",
             type=typ, color="green-on")
    if used is not None:
        d.update(fsType="xfs", fsStatus="Mounted", fsSize=int(size * TB), fsUsed=int(used * TB),
                 fsFree=int((size - used) * TB))
    d.update(kw)
    return f'["{sec}"]\n' + "".join(f'{k}="{v}"\n' for k, v in d.items())


p2 = dict(id="ST8000DM004-2CX188_ZCT0AAAA")
if scene == "problem":
    p2.update(status="DISK_DSBL", color="red-on")
sleep = dict(spundown="1", color="green-blink")
disks = [
    disk("parity", "Parity", 8, "36", id="ST8000VN004-3CP101_WWZ0AAAA"),
    disk("disk1", "Data", 8, "35", 6.1, id="ST8000VN004-3CP101_WWZ0BBBB"),
    disk("disk2", "Data", 8, "47" if scene == "problem" else "37", 7.2, id="TOSHIBA_HDWG480_71A0AAAA"),
    disk("disk3", "Data", 4, "*", 2.9, id="WDC_WD40EFRX-68N32N0_WD-WCC7AAAA", **sleep),
    disk("disk4", "Data", 4, "*", 0.8, id="WDC_WD40EFRX-68N32N0_WD-WCC7BBBB", **sleep),
    disk("disk5", "Data", 0, "*", id="", status="DISK_NP", color="grey-off"),
    disk("parity2", "Parity", 8, "39", **p2),
    disk("cache", "Cache", 1, "41", 0.46, id="Samsung_SSD_980_1TB_S64DAAAA", rotational="0", transport="nvme"),
    disk("flash", "Flash", 0.03, "*", 0.001, id="SanDisk_Ultra_Fit"),
]
var = dict(version="7.2.3", NAME="Tower", fsState="Started", mdState="STARTED", sbSynced=now - 900000,
           sbSynced2=now - 850000, sbSyncErrs=0, sbSyncExit=0, mdResyncPos=0, mdResyncSize=8 * TB,
           mdResyncDt=0, mdResyncDb=0, mdResyncAction="check P Q", csrf_token="SAMPLE")
if scene == "check":
    var.update(mdResyncPos=int(3.4 * TB), mdResyncDt=30, mdResyncDb=30 * 158000)
if scene == "stopped":
    var.update(fsState="Stopped", mdState="STOPPED")

names = ("plex sonarr radarr prowlarr sabnzbd overseerr tautulli bazarr nextcloud nextcloud-db photos photos-db "
         "photos-cache music homeassistant mqtt zigbee cameras reverse-proxy dns grafana prometheus notes wiki").split()
ct = [dict(name=n, state="running", status="Up 6 days (healthy)" if n.startswith("photos") else "Up 6 days") for n in names]
ct.append(dict(name="handbrake", state="exited", status="Exited (0) 2 weeks ago"))
if scene == "problem":
    ct[2] = dict(name="radarr", state="exited", status="Exited (1) 2 hours ago")
    ct[17] = dict(name="cameras", state="running", status="Up 6 days (unhealthy)")

notes = [("normal", 7200, "Notice [TOWER] - Version update 2026.12.28", "A new version of Community Applications is available", "Plugin update")]
if scene == "problem":
    notes += [("alert", 5400, "Alert [TOWER] - Parity 2 in error state (disk dsbl)", "ST8000DM004-2CX188 (sdx)", "Unraid Parity disk error"),
              ("warning", 3600, "Warning [TOWER] - Disk 2 is hot (47&#8201;&#176;C)", "TOSHIBA HDWG480 (sdx)", "Unraid Disk 2 temperature")]

for d in ("emhttp/smart", "notifications/unread", "run"):
    os.makedirs(f"{out}/{d}", exist_ok=True)
w = lambda p, s: open(f"{out}/{p}", "w").write(s)
w("emhttp/var.ini", "".join(f'{k}="{v}"\n' for k, v in var.items()))
w("emhttp/disks.ini", "".join(disks))
w("run/containers.json", json.dumps(ct))
for i, (imp, ago, subj, desc, ev) in enumerate(notes):
    w(f"notifications/unread/n{i}.notify", f"timestamp={now - ago}\nevent={ev}\nsubject={subj}\ndescription={desc}\nimportance={imp}\n")
