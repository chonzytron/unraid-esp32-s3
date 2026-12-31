#!/usr/bin/env python3
"""Unraid dashboard helper. Standard library only, read-only.

Runs in one of two modes, each in its own container:

  server.py gate   Holds the Docker socket and has NO network. Every 10 s it
                   writes container names and states to /run/dash/containers.json.
  server.py web    Has a network port and NO Docker socket. Reads Unraid's own
                   status files (mounted read-only) and answers GET /status.

There is no endpoint that changes anything.
"""
import glob, html, http.client, json, os, re, socket, struct, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

env = os.environ.get
EMHTTP = env("EMHTTP_DIR", "/host/emhttp")
NOTIFY = env("NOTIFY_DIR", "/host/notifications")
SYS = env("SYS_DIR", "/host/sys")
PROC = env("PROC_DIR", "/proc")
SHARE = env("SHARE_DIR", "/run/dash")
PORT = int(env("PORT", "8788"))
# Drives or containers you never want flagged, e.g. "Parity 2,radarr".
IGNORE = {x.strip().lower() for x in env("IGNORE", "").split(",") if x.strip()}
# Temperature limits in Celsius: Unraid's own defaults, unless a disk has its own.
HDD_HOT, HDD_MAX = int(env("HDD_HOT", "45")), int(env("HDD_MAX", "55"))
SSD_HOT, SSD_MAX = int(env("SSD_HOT", "60")), int(env("SSD_MAX", "70"))
SMART_IDS = {"5": "reallocated sectors", "187": "uncorrectable errors",
             "197": "pending sectors", "198": "offline uncorrectable sectors"}
OK, WARN, BAD = 0, 1, 2


# ---------- small helpers ----------
def read(path, default=""):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return default


def num(v, default=0):
    try:
        return int(float(v))
    except (TypeError, ValueError):
        return default


def clean(s, limit=110):
    """Plain text the screen's font can draw."""
    s = html.unescape(re.sub(r"<br\s*/?>", ", ", str(s), flags=re.I))
    s = re.sub(r"<[^>]*>", "", s)
    s = "".join(" " if c.isspace() or c == "\u2009" else c for c in s)
    s = "".join(c for c in s if " " <= c <= "~" or "\u00a1" <= c <= "\u00ff")
    s = re.sub(r"\s+", " ", s).strip()
    return s if len(s) <= limit else s[:limit - 3].rstrip() + "..."


def parse_ini(text):
    """Unraid's ini files: key="value", with ["section"] headers in some."""
    top, cur = {}, None
    cur = top
    for line in text.splitlines():
        line = line.strip()
        if line.startswith("[") and line.endswith("]"):
            cur = top.setdefault(line[1:-1].strip('"'), {})
        elif "=" in line:
            k, v = line.split("=", 1)
            cur[k.strip()] = v.strip().strip('"')
    return top


def plural(n, word):
    return f"{n} {word}" + ("" if n == 1 else "s")


# ---------- drives and array ----------
def pretty(name, two_parity):
    if name == "parity":
        return ("Parity 1", "P1") if two_parity else ("Parity", "P")
    m = re.fullmatch(r"([A-Za-z_-]+?)(\d+)", name)
    if m and m[1] == "parity":
        return f"Parity {m[2]}", f"P{m[2]}"
    if m and m[1] == "disk":
        return f"Disk {m[2]}", m[2]
    if m:
        return f"{m[1].capitalize()} {m[2]}", clean(name, 18).capitalize()[:7]
    return clean(name, 18).capitalize(), clean(name, 18).capitalize()[:7]


def smart_warnings(name, acked):
    """Bad-sector counters Unraid already collected, minus ones acknowledged there."""
    out = []
    for line in read(f"{EMHTTP}/smart/{name}").splitlines():
        f = line.split()
        if len(f) < 10 or f[0] not in SMART_IDS:
            continue
        raw = num(re.sub(r"\D.*", "", f[9]))
        seen = num(acked.get(f"{name}.{f[0]}"), 0)
        if raw > 0 and not (f"{name}.ack" in acked and raw <= seen):
            out.append(f"{raw} {SMART_IDS[f[0]]}")
    return out


def drives(var, disks, monitor, issues):
    out, pools = [], {}
    rebuilding = var.get("mdResyncAction", "").startswith("recon") and num(var.get("mdResyncPos")) > 0
    present = [d for d in disks.values() if isinstance(d, dict)
               and d.get("type") in ("Parity", "Data", "Cache") and d.get("status") != "DISK_NP"]
    present.sort(key=lambda d: {"Parity": 0, "Data": 1, "Cache": 2}[d["type"]])
    two = any(d.get("name") == "parity2" for d in present)
    acked = monitor.get("smart", {}) if isinstance(monitor.get("smart"), dict) else {}
    for d in present:
        name = d.get("name", "?")
        long, short = pretty(name, two)
        status, color = d.get("status", ""), d.get("color", "")
        temp = num(d["temp"]) if d.get("temp", "*").isdigit() else -1
        asleep = d.get("spundown") == "1" or color.endswith("blink")
        size, used = num(d.get("fsSize")), num(d.get("fsUsed"))
        pct = round(100 * used / size) if size else -1
        if d["type"] == "Cache":
            base = re.sub(r"\d+$", "", name)
            if pct >= 0:
                pools[name] = pct
            else:
                pct = pools.get(base, -1)
        ssd = d.get("rotational") == "0"
        hot = num(d.get("hotTemp"), -1) if num(d.get("hotTemp"), -1) > 0 else (SSD_HOT if ssd else HDD_HOT)
        crit = num(d.get("maxTemp"), -1) if num(d.get("maxTemp"), -1) > 0 else (SSD_MAX if ssd else HDD_MAX)
        errors = num(d.get("numErrors"))
        smart = smart_warnings(name, acked)
        level, state = OK, "Asleep" if asleep else "OK"
        if "DSBL" in status:
            level, state = BAD, "Missing" if status == "DISK_NP_DSBL" else "Disabled"
            text = f"{long} is {'missing or removed' if state == 'Missing' else 'disabled'}"
        elif rebuilding and status == "DISK_INVALID":
            level, state, text = WARN, "Rebuilding", f"{long} is rebuilding"
        elif status not in ("DISK_OK", "") or color.startswith("red"):
            level, state = BAD, {"DISK_INVALID": "Invalid", "DISK_WRONG": "Wrong drive",
                                 "DISK_NEW": "New", "DISK_NP_MISSING": "Missing"}.get(status, "Fault")
            text = f"{long}: {state.lower()}"
        elif temp >= crit:
            level, state, text = BAD, "Too hot", f"{long} is too hot, {temp}\u00b0C"
        elif errors > 0:
            level, state, text = WARN, plural(errors, "error"), f"{long} has {plural(errors, 'read error')}"
        elif smart:
            level, state, text = WARN, "SMART", f"{long} has {smart[0]}"
        elif temp >= hot:
            level, state, text = WARN, "Hot", f"{long} is hot, {temp}\u00b0C"
        if long.lower() in IGNORE:
            level = OK
        if level:
            issues.append((level, text))
        out.append({"n": long, "s": short, "k": {"Parity": 0, "Data": 1, "Cache": 2}[d["type"]],
                    "l": level, "st": state, "z": int(asleep), "t": temp, "u": pct,
                    "tb": round(num(d.get("size")) * 1024 / 1e12, 2),
                    "fr": round(num(d.get("fsFree")) * 1024 / 1e12, 2) if size else -1,
                    "e": errors, "m": clean(d.get("id", "").rsplit("_", 1)[0].replace("_", " "), 30)})
    for name, pct in pools.items():
        if pct >= 90:
            issues.append((WARN, f"{pretty(name, two)[0]} pool is {pct}% full"))
    return out


def array(var, disks, issues):
    state = var.get("fsState") or var.get("mdState", "").capitalize() or "Unknown"
    data = [d for d in disks.values() if isinstance(d, dict) and d.get("type") == "Data" and num(d.get("fsSize"))]
    total = sum(num(d["fsSize"]) for d in data) * 1024 / 1e12
    used = sum(num(d.get("fsUsed")) for d in data) * 1024 / 1e12
    if state != "Started":
        issues.append((BAD if state == "Stopped" else WARN, f"Array is {state.lower()}"))
    elif total and used / total >= 0.95:
        issues.append((WARN, f"Array is {round(100 * used / total)}% full"))
    check = None
    pos, size = num(var.get("mdResyncPos")), num(var.get("mdResyncSize"))
    if pos > 0 and size:
        dt, db = num(var.get("mdResyncDt")), num(var.get("mdResyncDb"))
        kind = var.get("mdResyncAction", "").split(" ")[0]
        label = {"check": "Parity check", "recon": "Rebuild", "clear": "Clearing"}.get(kind, "Sync")
        check = {"n": label, "p": round(100 * pos / size, 1), "pause": int(dt == 0),
                 "eta": int((size - pos) / (db / dt)) if dt and db else -1,
                 "mbs": round(db / dt * 1024 / 1e6) if dt else 0, "e": num(var.get("sbSyncErrs"))}
    last = None
    if num(var.get("sbSynced2")) and not check:
        errs, code = num(var.get("sbSyncErrs")), num(var.get("sbSyncExit"))
        last = {"at": num(var["sbSynced2"]), "e": errs, "ok": int(code == 0)}
        if errs > 0:
            issues.append((WARN, f"Last parity check found {plural(errs, 'error')}"))
    return {"st": state, "tb": round(total, 2), "fr": round(total - used, 2), "chk": check, "last": last}


# ---------- containers ----------
def container_row(c):
    state, status = c.get("state", ""), c.get("status", "")
    m = re.match(r"Exited \((\d+)\)", status)
    code = int(m[1]) if m else 0
    recent = not re.search(r"\b(day|days|week|weeks|month|months|year|years)\b", status)
    if state == "running":
        if "(unhealthy)" in status:
            return WARN, 1, "Unhealthy"
        return OK, 1, "Paused" if "(Paused)" in status else "Running"
    if state == "paused":
        return OK, 1, "Paused"
    if state == "restarting":
        return WARN, 0, "Restarting"
    if state == "dead" or (code not in (0, 130, 137, 143) and recent):
        return WARN, 0, f"Crashed ({code})"
    return OK, 0, "Stopped"


def containers(issues):
    path = f"{SHARE}/containers.json"
    try:
        if time.time() - os.path.getmtime(path) > 90:
            return None
        raw = json.loads(read(path))
    except (OSError, ValueError):
        return None
    rows = []
    for c in raw:
        name = clean(c.get("name", ""), 28)
        level, running, text = container_row(c)
        if name.lower() in IGNORE:
            level = OK
        if level:
            issues.append((level, f"{name} is {text.lower()}" if "Crash" not in text else f"{name} stopped with an error"))
        rows.append({"n": name, "l": level, "r": running, "st": text})
    rows.sort(key=lambda r: (-r["l"], r["r"], r["n"].lower()))
    return {"run": sum(r["r"] for r in rows), "all": len(rows), "list": rows[:96]}


# ---------- notifications ----------
def notifications(issues):
    rows, counts = [], [0, 0, 0]
    for path in glob.glob(f"{NOTIFY}/unread/*.notify"):
        n = {}
        for line in read(path).splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                n.setdefault(k.strip(), v.strip().strip('"'))
        level = {"alert": BAD, "warning": WARN}.get(n.get("importance"), OK)
        counts[level] += 1
        subject = re.sub(r"^(Notice|Warning|Alert) \[[^\]]*\] - ", "", n.get("subject", ""))
        rows.append({"l": level, "at": num(n.get("timestamp")), "t": clean(subject or n.get("event", ""), 90),
                     "d": clean(n.get("description", ""), 100)})
    rows.sort(key=lambda r: (-r["l"], -r["at"]))
    if counts[BAD]:
        issues.append((WARN, f"{plural(counts[BAD], 'unread alert')} in Unraid"))
    return {"alert": counts[BAD], "warn": counts[WARN], "info": counts[OK], "list": rows[:12]}


# ---------- CPU, memory, network, UPS ----------
class Sampler(threading.Thread):
    """Keeps short-lived rates so a request never has to wait."""
    daemon = True

    def __init__(self):
        super().__init__()
        self.cpu, self.rx, self.tx, self.ups = 0, 0, 0, None

    def cpu_times(self):
        f = [int(x) for x in read(f"{PROC}/stat").split("\n", 1)[0].split()[1:9]] or [0] * 8
        return sum(f), f[3] + f[4]

    def nic_bytes(self):
        want, rx, tx = env("NET_IF"), 0, 0
        for d in glob.glob(f"{SYS}/class/net/*"):
            # Physical ports only, so bridges and containers are not counted twice.
            if (want and os.path.basename(d) == want) or (not want and os.path.exists(f"{d}/device")):
                rx += num(read(f"{d}/statistics/rx_bytes"))
                tx += num(read(f"{d}/statistics/tx_bytes"))
        return rx, tx

    def run(self):
        tick, t0 = 0, time.monotonic()
        total0, idle0 = self.cpu_times()
        rx0, tx0 = self.nic_bytes()
        while True:
            if tick % 6 == 0:
                self.ups = read_ups()
            tick += 1
            time.sleep(4)
            now, (total, idle), (rx, tx) = time.monotonic(), self.cpu_times(), self.nic_bytes()
            if total > total0:
                self.cpu = round(100 * (1 - (idle - idle0) / (total - total0)))
            self.rx = max(0, (rx - rx0) * 8 / 1e6 / (now - t0))
            self.tx = max(0, (tx - tx0) * 8 / 1e6 / (now - t0))
            t0, total0, idle0, rx0, tx0 = now, total, idle, rx, tx


def cpu_temp():
    for d in glob.glob("/sys/class/hwmon/hwmon*") + glob.glob(f"{SYS}/class/hwmon/hwmon*"):
        if read(f"{d}/name").strip() in ("coretemp", "k10temp", "zenpower"):
            t = num(read(f"{d}/temp1_input"), -1)
            if t > 0:
                return round(t / 1000)
    return -1


def memory():
    m = {k: num(v.split()[0]) for k, v in
         (l.split(":", 1) for l in read(f"{PROC}/meminfo").splitlines() if ":" in l)}
    total, free = m.get("MemTotal", 0), m.get("MemAvailable", 0)
    gb = 1024 * 1024
    return {"p": round(100 * (total - free) / total) if total else 0,
            "u": round((total - free) / gb, 1), "tot": round(total / gb, 1)}


def gateway():
    for line in read("/proc/net/route").splitlines()[1:]:
        f = line.split()
        if len(f) > 2 and f[1] == "00000000":
            return socket.inet_ntoa(struct.pack("<L", int(f[2], 16)))
    return None


def read_ups():
    """Unraid's built-in UPS service (apcupsd) on its standard status port."""
    host = env("UPS_HOST") or gateway()
    if not host or env("UPS_HOST") == "off":
        return None
    try:
        with socket.create_connection((host, 3551), 2) as s:
            s.settimeout(2)
            s.sendall(struct.pack(">H", 6) + b"status")
            f, buf = {}, s.makefile("rb")
            while True:
                head = buf.read(2)
                if len(head) < 2 or head == b"\0\0":
                    break
                k, _, v = buf.read(struct.unpack(">H", head)[0]).decode("ascii", "replace").partition(":")
                f[k.strip()] = v.strip()
    except OSError:
        return None
    if "STATUS" not in f:
        return None
    n = lambda k: num(f.get(k, "0").split(" ")[0])
    return {"st": f["STATUS"], "chg": n("BCHARGE"), "min": n("TIMELEFT"), "load": n("LOADPCT"),
            "bat": int("ONBATT" in f["STATUS"])}


sampler = Sampler()


def status():
    issues = []
    var = parse_ini(read(f"{EMHTTP}/var.ini"))
    disks = parse_ini(read(f"{EMHTTP}/disks.ini"))
    if not var or not disks:
        issues.append((BAD, "Can't read Unraid's status files"))
        arr, drv = {"st": "Unknown", "tb": 0, "fr": 0, "chk": None, "last": None}, []
    else:
        drv = drives(var, disks, parse_ini(read(f"{EMHTTP}/monitor.ini")), issues)
        arr = array(var, disks, issues)
    ups = sampler.ups
    if ups and ups["bat"]:
        issues.append((BAD, f"On battery power, {ups['min']} min left"))
    elif ups and "COMMLOST" in ups["st"]:
        issues.append((WARN, "Lost contact with the UPS"))
    ct, notes = containers(issues), notifications(issues)
    issues.sort(key=lambda i: -i[0])
    now = time.time()
    return {"v": 1, "now": int(now), "tz": time.localtime(now).tm_gmtoff,
            "host": clean(var.get("NAME", "Unraid"), 20), "ver": clean(var.get("version", ""), 14),
            "up": num(read(f"{PROC}/uptime").split(" ")[0]), "lvl": issues[0][0] if issues else OK,
            "issues": [{"l": l, "t": clean(t, 70)} for l, t in issues[:8]], "ni": len(issues),
            "arr": arr, "drv": drv[:32],
            "cpu": {"p": sampler.cpu, "t": cpu_temp()}, "ram": memory(),
            "net": {"rx": round(sampler.rx, 1), "tx": round(sampler.tx, 1)},
            "ct": ct, "ups": ups, "notes": notes}


class Handler(BaseHTTPRequestHandler):
    server_version, sys_version = "unraid-dash", ""
    timeout = 10

    def do_GET(self):
        if self.path.split("?")[0] not in ("/status", "/"):
            return self.send_error(404)
        try:
            body = json.dumps(status(), separators=(",", ":"), ensure_ascii=False).encode()
        except Exception as e:  # one odd file must not take the whole screen down
            print("status failed:", repr(e), flush=True)
            return self.send_error(500)
        self.send_response(200)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):
        pass


# ---------- gate mode ----------
class UnixHTTP(http.client.HTTPConnection):
    def connect(self):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(8)
        self.sock.connect("/var/run/docker.sock")


def gate():
    while True:
        try:
            c = UnixHTTP("docker")
            c.request("GET", "/containers/json?all=1")
            rows = [{"name": x["Names"][0].lstrip("/"), "state": x["State"], "status": x["Status"]}
                    for x in json.loads(c.getresponse().read())
                    if not x["Names"][0].startswith("/unraid-dash")]
            c.close()
            tmp = f"{SHARE}/.containers.tmp"
            with open(tmp, "w") as f:
                json.dump(rows, f)
            os.replace(tmp, f"{SHARE}/containers.json")
        except Exception as e:
            print("docker read failed:", repr(e), flush=True)
        time.sleep(10)


if __name__ == "__main__":
    if sys.argv[1:] == ["gate"]:
        gate()
    elif sys.argv[1:] == ["web"]:
        sampler.start()
        print(f"listening on {PORT}", flush=True)
        ThreadingHTTPServer(("0.0.0.0", PORT), Handler).serve_forever()
    else:
        sys.exit("usage: server.py web|gate")
