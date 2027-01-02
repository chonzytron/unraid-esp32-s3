#!/usr/bin/env python3
"""Puts the Unraid dashboard on the ESP32-8048S050C board over USB, then sets it up. For Fedora and other Linux.

  python3 <(curl -fsSL https://raw.githubusercontent.com/chonzytron/unraid-esp32-s3/cursor/joplin-todo-page-7f73/flash.py)

Run the same command to update. Saved settings are kept.
  --options    also change the API key, the weather, the picture frame, Joplin or the page order, and keep the rest
  --town TOWN  also set the town for the weather, without asking
  --setup      change the settings. Press Enter to keep one that is already saved
  --pixel-clock N  only change the panel timing, 10 to 20 MHz, for a blank or shifted picture (16 is normal)
  --port PATH  use this serial port instead of looking for one
Everything is downloaded to a temporary folder and removed at the end. Nothing is installed on this PC.
"""
import argparse, fcntl, getpass, glob, hashlib, json, os, platform, re, select, shutil, socket, struct, subprocess, sys
import tarfile, tempfile, termios, time, tty, urllib.error, urllib.parse, urllib.request

REPO = "https://raw.githubusercontent.com/chonzytron/unraid-esp32-s3/cursor/joplin-todo-page-7f73/prebuilt/"
IMAGE = "unraid-dashboard-full.bin"
ESPTOOL = "https://github.com/espressif/esptool/releases/download/v5.1.0/esptool-v5.1.0-linux-amd64.tar.gz"
ESPTOOL_SHA256 = "49d572d50f6b1f089d1d81d3bd3bd357fbcc40f4f8fd4874f2dc51ad534abb01"
SYS = "/sys"
CHIPS = {"1a86": "CH340", "303a": "ESP32-S3", "10c4": "CP210x"}  # USB makers of the serial chips on these boards
MAKE_KEY = ('unraid-api apikey --create --name "ESP32 Dashboard" --roles GUEST --permissions '
            '"ARRAY:READ_ANY,DOCKER:READ_ANY,INFO:READ_ANY,NOTIFICATIONS:READ_ANY" --json | cut -d\'"\' -f4')
DROP_KEY = 'unraid-api apikey --delete --name "ESP32 Dashboard" --json >/dev/null; '
MAKE_CONTROL_KEY = MAKE_KEY.replace("DOCKER:READ_ANY,", "DOCKER:READ_ANY,DOCKER:UPDATE_ANY,")
NEEDS = {"ARRAY": "array { state }", "INFO": "info { os { hostname } }",
         "DOCKER": "docker { containers { id } }", "NOTIFICATIONS": "notifications { overview { unread { total } } }"}


class Stop(Exception):
    """Ends the script with a message."""


def say(t=""):
    print(t, flush=True)


def yes(question, default=True):
    a = input(f"{question} [{'Y/n' if default else 'y/N'}] ").strip().lower()
    return default if not a else a.startswith("y")


def read(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return ""


# ---------- finding the board ----------
def ports():
    """Serial ports whose USB chip is one these boards use."""
    out = []
    for t in sorted(glob.glob(f"{SYS}/class/tty/ttyUSB*") + glob.glob(f"{SYS}/class/tty/ttyACM*")):
        d = os.path.realpath(t + "/device")
        while len(d) > 1 and not os.path.exists(d + "/idVendor"):
            d = os.path.dirname(d)
        if read(d + "/idVendor") in CHIPS:
            out.append(("/dev/" + os.path.basename(t), CHIPS[read(d + "/idVendor")]))
    return out


def usb_without_port():
    """Boards that are plugged in but have no serial port, and whether another program has taken them."""
    found, taken = False, False
    for d in glob.glob(f"{SYS}/bus/usb/devices/*"):
        if read(d + "/idVendor") in CHIPS:
            found = True
            taken |= any(os.path.basename(os.path.realpath(x)) == "usbfs" for x in glob.glob(d + "/*:*/driver"))
    return found, taken


def free_from_brltty(undo):
    rules = [os.path.basename(p) for p in glob.glob("/usr/lib/udev/rules.d/*brltty*.rules")]
    say("\nFedora's braille display service (brltty) has taken the board's USB port, as it uses the same USB chip.")
    say("I can stop brltty and tell it to ignore new USB devices until this script ends.")
    say("Nothing is uninstalled. It needs your sudo password. Say no if you use a braille display.")
    if not rules or not yes("Go ahead?"):
        raise Stop("Stopped, and nothing was changed.")
    paths = " ".join(f"/run/udev/rules.d/{r}" for r in rules if not os.path.lexists(f"/run/udev/rules.d/{r}"))
    undo.append(["sudo", "sh", "-c", f"rm -f {paths}; udevadm control --reload"])
    links = "; ".join(f"ln -s /dev/null {p}" for p in paths.split())
    if subprocess.run(["sudo", "sh", "-c", f"mkdir -p /run/udev/rules.d; {links}; udevadm control --reload; "
                       "systemctl stop 'brltty*' 2>/dev/null; pkill -x brltty; true"]).returncode:
        raise Stop("That didn't work, so nothing more was done.")
    input("Unplug the board, plug it back in, then press Enter. ")
    for _ in range(20):
        if ports():
            return
        time.sleep(0.5)
    raise Stop("The board's serial port still hasn't appeared. Try another USB port, then run this again.")


def find_port(undo):
    if not ports():
        found, taken = usb_without_port()
        if taken:
            free_from_brltty(undo)
        elif found:
            time.sleep(2)  # it may only just have been plugged in
            if not ports():
                raise Stop("The board is plugged in, but Linux made no serial port for it. Try: sudo modprobe ch341")
        else:
            raise Stop("No board found. Plug it in with a USB cable that carries data (many only charge), then run this again.")
    p = ports()
    if len(p) > 1:
        raise Stop("More than one possible board is plugged in:\n" + "\n".join(f"  {a}  ({b})" for a, b in p) +
                   "\nUnplug the others, or add --port and the one to use.")
    return p[0][0]


def open_up(port):
    if not os.path.exists(port):
        raise Stop(f"{port} isn't there.")
    if os.access(port, os.R_OK | os.W_OK):
        return
    say(f"\nYour user can't use {port} yet. I'll allow it with sudo, only until the board is unplugged.")
    user = getpass.getuser()
    if not (shutil.which("setfacl") and subprocess.run(["sudo", "setfacl", "-m", f"u:{user}:rw", port]).returncode == 0):
        subprocess.run(["sudo", "chown", user, port])
    if not os.access(port, os.R_OK | os.W_OK):
        raise Stop(f"Still no access to {port}.")


# ---------- flashing ----------
def fetch(url):
    try:
        with urllib.request.urlopen(url, timeout=60) as r:
            return r.read()
    except OSError as e:
        raise Stop(f"Couldn't download {url.rsplit('/', 1)[1]}: {e}")


def download(tmp):
    if platform.machine() != "x86_64":
        raise Stop("This script only knows how to flash from a 64-bit Intel or AMD PC.")
    say("Downloading the dashboard and Espressif's flashing tool...")
    image, sums = fetch(REPO + IMAGE), fetch(REPO + "SHA256SUMS").decode()
    want = dict(reversed(l.split()) for l in sums.splitlines() if l.strip()).get(IMAGE)
    if hashlib.sha256(image).hexdigest() != want:
        raise Stop("The dashboard file doesn't match its checksum. If it was updated just now, try again in five minutes.")
    tool = fetch(ESPTOOL)
    if hashlib.sha256(tool).hexdigest() != ESPTOOL_SHA256:
        raise Stop("The flashing tool doesn't match its checksum, so I won't run it.")
    with open(f"{tmp}/t.tgz", "wb") as f:
        f.write(tool)
    with tarfile.open(f"{tmp}/t.tgz") as t, open(f"{tmp}/esptool", "wb") as f:
        f.write(t.extractfile("esptool-linux-amd64/esptool").read())
    os.chmod(f"{tmp}/esptool", 0o755)
    # In two parts, to step over 0x9000 to 0x10000 where the board keeps its settings.
    for name, part in (("a.bin", image[:0x9000]), ("b.bin", image[0x10000:])):
        with open(f"{tmp}/{name}", "wb") as f:
            f.write(part)


def flash(tmp, port):
    tool = [f"{tmp}/esptool", "--chip", "esp32s3", "--port", port]
    write = ["write-flash", "0x0", f"{tmp}/a.bin", "0x10000", f"{tmp}/b.bin"]
    say("Connecting to the board...")
    probe = subprocess.run(tool + ["flash-id"], capture_output=True, text=True)
    if probe.returncode == 0:
        if "16MB" not in probe.stdout:
            raise Stop("This board doesn't have 16 MB of flash, so it isn't the one this was made for. Nothing was written.")
        if subprocess.run(tool + ["--baud", "460800"] + write).returncode == 0:
            return False
        say("\nThat didn't finish. Trying once more, slower.")
        if subprocess.run(tool + write).returncode == 0:
            return False
        raise Stop("Flashing failed twice. Try another USB cable or port, then run this again.")
    if "This chip is" in probe.stdout + probe.stderr:
        raise Stop("That isn't an ESP32-S3 board. Nothing was written.")
    for _ in range(3):
        input("\nThe board didn't answer. Hold its BOOT button, tap RST, let go of BOOT, then press Enter here. ")
        if subprocess.run(tool + ["--before", "no-reset"] + write).returncode == 0:
            return True
    raise Stop("Still no answer from the board. Try another USB cable or port, then run this again.")


# ---------- talking to the board ----------
class Board:
    def __init__(self, port):
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        tty.setraw(self.fd)
        a = termios.tcgetattr(self.fd)
        a[2] = (a[2] | termios.CLOCAL | termios.CREAD) & ~termios.HUPCL
        a[4] = a[5] = termios.B115200
        termios.tcsetattr(self.fd, termios.TCSANOW, a)
        try:  # both lines off, so the board neither resets nor waits for a flash
            fcntl.ioctl(self.fd, termios.TIOCMBIC, struct.pack("I", termios.TIOCM_DTR | termios.TIOCM_RTS))
        except OSError:
            pass
        self.buf = b""

    def send(self, line):
        data = line.encode() + b"\n"
        while data:
            select.select([], [self.fd], [], 5)
            data = data[os.write(self.fd, data[:64]):]
            time.sleep(0.01)

    def answer(self, seconds):
        """The next thing the board says to us, or None."""
        end = time.time() + seconds
        while True:
            while b"\n" in self.buf:
                line, self.buf = self.buf.split(b"\n", 1)
                if line.startswith(b"DASH "):
                    return line[5:].decode(errors="replace").strip()
            left = end - time.time()
            if left <= 0 or not select.select([self.fd], [], [], left)[0]:
                return None
            try:
                self.buf += os.read(self.fd, 4096)
            except BlockingIOError:
                pass

    def state(self, seconds, done):
        """Asks how it's going until done(state) is true. Returns the last state heard."""
        last, end = None, time.time() + seconds
        while time.time() < end:
            self.send("DASH ?")
            a = self.answer(1.5)
            if a and a.startswith("state "):
                last = a[6:]
                if done(last):
                    return last
                time.sleep(1)
        return last


# ---------- settings ----------
def this_wifi():
    try:
        out = subprocess.run(["nmcli", "-t", "-f", "active,ssid", "dev", "wifi", "list", "--rescan", "no"],
                             capture_output=True, text=True, timeout=5).stdout
    except (OSError, subprocess.SubprocessError):
        return ""
    return next((re.sub(r"\\(.)", r"\1", l[4:]) for l in out.splitlines() if l.startswith("yes:")), "")


def time_zone():
    """This PC's time zone, in the form the board's clock takes: the last line of its zone file."""
    try:
        with open("/etc/localtime", "rb") as f:
            z = f.read().rstrip(b"\n").rsplit(b"\n", 1)[1].decode("ascii")
        return z if re.fullmatch(r"[A-Za-z0-9<>+\-:.,/]{3,55}", z) else ""
    except (OSError, IndexError, UnicodeDecodeError):
        return ""


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a):
        return None


def ask_unraid(server, key, query):
    """One read-only query. Never follows a redirect, so the key goes nowhere else."""
    base = server if server.startswith("https://") else "http://" + server
    r = urllib.request.Request(base + "/graphql", json.dumps({"query": "{ %s }" % query}).encode(),
                               {"Content-Type": "application/json", "x-api-key": key})
    with urllib.request.build_opener(NoRedirect).open(r, timeout=8) as f:
        return json.loads(f.read())


def check(server, key):
    """Returns (what is wrong or None, which setting to ask for again, a better address or None)."""
    missing = []
    for need, query in NEEDS.items():
        try:
            text = json.dumps(ask_unraid(server, key, query).get("errors") or "").lower()
        except urllib.error.HTTPError as e:
            if e.code in (301, 302, 307, 308):
                u = urllib.parse.urlsplit(e.headers.get("Location") or "")
                return "Unraid only accepts https there.", "server", f"https://{u.netloc}" if u.scheme == "https" and u.netloc else None
            if e.code in (401, 403):
                return "Unraid refused that key.", "key", None
            text = e.read(4000).decode(errors="replace").lower()
            if '"errors"' not in text:
                return f"No Unraid API at that address (it answered {e.code}). It needs Unraid 7.2 or later.", "server", None
        except (OSError, ValueError) as e:
            return f"Couldn't reach Unraid's API there: {getattr(e, 'reason', e)}", "server", None
        if "api key" in text or "unauthenticated" in text or "unauthorized" in text:
            return "Unraid refused that key.", "key", None
        if "forbidden" in text:
            missing.append(need)
    if missing:
        return (f"That key can't read {', '.join(missing)}. Delete it in Unraid under Settings > Management Access > API Keys, "
                "then make it again with the command below."), "key", None
    return None, None, None


def clean_server(s, port=None):
    """Drops http:// and any path, and turns a name into its number, since the board can't look up local names."""
    s = s.strip()
    u = urllib.parse.urlsplit(s if "://" in s else "http://" + s)
    if u.scheme == "https":
        return f"https://{u.netloc}"
    try:
        ip = socket.gethostbyname(u.hostname or "")
    except (OSError, UnicodeError):
        return u.netloc
    port = u.port or port
    return ip + (f":{port}" if port else "")


def ask_settings(town, keep=False):
    say("\nNow the settings. They go straight down the USB cable to the board, and aren't kept on this PC.")
    say("To do this from your phone instead, press Ctrl+C and follow the board's screen.")
    if keep:
        say("Press Enter to keep a setting that is already saved. Passwords and keys stay hidden.")
    say()
    mine = this_wifi()
    ssid = ""
    while not ssid:
        hint = "Enter keeps the saved one" if keep else mine
        ssid = input(f"Wi-Fi name, 2.4 GHz{f' [{hint}]' if hint else ''}: ").strip() or ("" if keep else mine)
        if keep:
            break
    password = getpass.getpass("Wi-Fi password (hidden as you type, Enter keeps the saved one): " if keep else "Wi-Fi password (hidden as you type): ")
    server = key = None
    while True:
        if server is None:
            typed = input("Unraid's address, such as 192.168.1.10" + (" (Enter keeps the saved one)" if keep else "") + ": ")
            if keep and not typed.strip():
                server = ""
            else:
                server = clean_server(typed)
                if server in ("", "https://"):
                    server = None
                    continue
        if key is None:
            if not keep:
                say(f"\nUnraid API key. To make one, paste this in Unraid's terminal. It prints the key:\n\n{MAKE_KEY}\n")
            key = getpass.getpass("Paste the key (hidden, Enter keeps the saved one): " if keep else "Paste the key (hidden): ").strip()
            if not key and not keep:
                key = None
                continue
        if server and key:
            say("Checking them with Unraid...")
            wrong, again, better = check(server, key)
            if not wrong:
                say("Unraid accepted the key.")
                break
            say(wrong)
            if better and yes(f"Use {better} instead?"):
                server = better
                continue
            if yes("Use these anyway?", False):
                break
            server, key = (None, key) if again == "server" else (server, None)
        else:
            break
    say("\nOptional pages. Press Enter to skip any of them.")
    s = {"tz": time_zone(), **ask_extras(town)}
    if ssid:
        s["ssid"] = ssid
    if password or (ssid and not keep):
        s["pass"] = password
    if server:
        s["server"] = server
    if key:
        s["key"] = key
    return s


def immich_problem(server, key, album):
    """Tries what the picture frame will do. Returns what is wrong, and which setting to ask for again."""
    base = (server if server.startswith("https://") else "http://" + server) + "/api"

    def ask(path, body=None):
        r = urllib.request.Request(base + path, json.dumps(body).encode() if body else None, {"Content-Type": "application/json", "x-api-key": key})
        with urllib.request.build_opener(NoRedirect).open(r, timeout=8) as f:
            return json.loads(f.read())

    try:
        names = [x["albumName"] for x in ask("/albums")] if album else []
        found = ask("/search/random", {"size": 1, "type": "IMAGE", "visibility": "timeline"})
    except urllib.error.HTTPError as e:
        if e.code == 401:
            return "Immich refused that key.", "key"
        if e.code == 403:
            return "That key needs asset.read, asset.view and album.read.", "key"
        return f"No Immich at that address (it answered {e.code}).", "server"
    except (OSError, ValueError, KeyError, TypeError) as e:
        return f"Couldn't reach Immich there: {getattr(e, 'reason', e)}", "server"
    if album and album.lower() not in [n.lower() for n in names]:
        return "Immich has no album with that name.", "album"
    return (None, None) if found else ("Immich found no photos to show.", "album")


def joplin_problem(server, user, key):
    """Tries what the to-do page will do. Returns what is wrong, and which setting to ask for again."""
    base = server if server.startswith("https://") else "http://" + server

    def ask(path, body=None, headers=None):
        r = urllib.request.Request(base + path, json.dumps(body).encode() if body else None, headers or {})
        with urllib.request.build_opener(NoRedirect).open(r, timeout=8) as f:
            return f.read()

    try:
        ping = ask("/ping").decode(errors="replace")
    except (OSError, ValueError, urllib.error.HTTPError):
        ping = ""
    if "JoplinClipperServer" in ping:
        if user:
            return "That address is Joplin's Data API, which uses a token and no email.", "user"
        try:
            found = json.loads(ask("/search?query=" + urllib.parse.quote("type:todo iscompleted:0") + "&fields=id,title&limit=1&token=" + urllib.parse.quote(key)))
        except urllib.error.HTTPError as e:
            return ("Joplin refused that token." if e.code in (401, 403) else f"No Joplin Data API at that address (it answered {e.code})."), "key" if e.code in (401, 403) else "server"
        except (OSError, ValueError) as e:
            return f"Couldn't reach Joplin there: {getattr(e, 'reason', e)}", "server"
        return (None, None) if isinstance(found, dict) else ("Joplin didn't answer as expected.", "server")
    try:
        ping = json.loads(ask("/api/ping"))
    except urllib.error.HTTPError as e:
        return f"No Joplin at that address (it answered {e.code}).", "server"
    except (OSError, ValueError) as e:
        return f"Couldn't reach Joplin there: {getattr(e, 'reason', e)}", "server"
    if not isinstance(ping, dict) or ping.get("status") != "ok":
        return "That address isn't Joplin Server or Joplin's Data API.", "server"
    if not user:
        return "Joplin Server needs the account email.", "user"
    try:
        session = json.loads(ask("/api/sessions", {"email": user, "password": key}, {"Content-Type": "application/json"}))
        token = session.get("id")
        if not token:
            return "Joplin refused that email or password.", "key"
        kids = json.loads(ask("/api/items/root:/:/children?limit=1", headers={"X-API-AUTH": token}))
    except urllib.error.HTTPError as e:
        return ("Joplin refused that email or password." if e.code in (401, 403) else f"Joplin answered {e.code}."), "key" if e.code in (401, 403) else "server"
    except (OSError, ValueError, AttributeError) as e:
        return f"Couldn't read Joplin there: {getattr(e, 'reason', e)}", "server"
    return (None, None) if isinstance(kids, dict) else ("Joplin didn't answer as expected.", "server")


def ask_extras(town=None):
    """The optional pages. Returns only what was answered."""
    s = {}
    town = town or input("Town for the weather page, such as Sydney: ").strip()
    if town:
        s["town"] = "" if town == "-" else town
    server = input("Immich's address for the picture frame, such as 192.168.1.10:2283: ").strip()
    if server == "-":
        s["immich"] = ""
    elif server:
        server, key, album = clean_server(server, 2283), None, None
        while True:
            if not server:
                server = clean_server(input("Immich's address: "), 2283)
                continue
            if not key:
                say("\nIn Immich, open Account Settings > API Keys > New API Key, and tick only asset.read, asset.view and album.read.\n")
                key = getpass.getpass("Paste that key (hidden): ").strip()
                continue
            if album is None:
                album = input("Album to show, or Enter for photos from everywhere: ").strip()
            say("Checking them with Immich...")
            wrong, again = immich_problem(server, key, album)
            if not wrong:
                say("Immich accepted the key.")
                break
            say(wrong)
            if yes("Use these anyway?", False):
                break
            server, key, album = (None if again == "server" else server), (None if again == "key" else key), (None if again == "album" else album)
        s.update(immich=server, ikey=key, album=album)
    server = input("Joplin's address for the to-do list, such as 192.168.1.10:22300: ").strip()
    if server == "-":
        s["joplin"] = ""
    elif server:
        server, user, key = clean_server(server, 22300), None, None
        while True:
            if not server:
                server = clean_server(input("Joplin's address: "), 22300)
                continue
            if user is None:
                user = input("Joplin email, or Enter if this is the Data API: ").strip()
                continue
            if not key:
                if user:
                    key = getpass.getpass("Joplin password (hidden): ").strip()
                else:
                    say("\nIn Joplin, open Tools > Options > Web Clipper, turn the service on, and copy the token.\n")
                    key = getpass.getpass("Paste that token (hidden): ").strip()
                continue
            say("Checking them with Joplin...")
            wrong, again = joplin_problem(server, user, key)
            if not wrong:
                say("Joplin accepted them.")
                break
            say(wrong)
            if yes("Use these anyway?", False):
                break
            server, user, key = (None if again == "server" else server), (None if again == "user" else user), (None if again == "key" else key)
        s.update(joplin=server, juser=user, jkey=key)
    return s


def ask_order():
    """The order of the pages. Returns nothing when it stays as it is."""
    say("\nThe pages are stats, containers, usage, todos, calendar, weather and photos. The first one you list comes up when the screen starts.")
    say("Pages you leave out are hidden, except stats. Type - for the usual order.")
    while True:
        order = input("Page order, such as photos, weather, stats: ").strip().lower()
        if order in ("", "-"):
            return {"pages": ""} if order else {}
        names = re.split(r"[,\s]+", order.strip(", "))
        odd = [n for n in names if n not in ("stats", "containers", "usage", "todos", "calendar", "weather", "photos")]
        if not odd:
            return {"pages": ", ".join(dict.fromkeys(names))}
        say(f"There's no page called {odd[0]}.")


def change_options(board, town, ask):
    """Changes only what is answered. Everything else on the board stays as it is."""
    if not ask:
        change(board, {"town": "" if town == "-" else town})
        return
    say("\nPress Enter to leave something as it is on the board, or type - to turn a page off.")
    say(f"\nTo start and stop containers from the screen, make a new key with this in Unraid's terminal:\n\n{DROP_KEY}{MAKE_CONTROL_KEY}\n")
    say(f"Or one that can only read:\n\n{DROP_KEY}{MAKE_KEY}\n")
    key = getpass.getpass("Paste the new Unraid key (hidden): ").strip()
    s = {**({"key": key} if key else {}), **ask_extras(town), **ask_order()}
    if town:
        say(f"\nThe weather is set to {town}.")
    if not s:
        say("Nothing to change.")
        return
    change(board, s)


def change(board, s):
    # Settings can only be changed while the board is on its setup screen, so it goes there and back.
    board.send("DASH setup")
    time.sleep(1)
    board.buf = b""
    if board.state(30, lambda x: x == "setup") != "setup":
        raise Stop("The board didn't go to its setup screen. Tap its RST button and run this again.")
    save(board, s)
    say("Saved. Waiting for the board to connect...")
    time.sleep(3)
    report(board, 60)


def save(board, settings):
    board.send("DASH set " + urllib.parse.urlencode(settings))
    a = board.answer(8)
    while a and a.startswith("state "):
        a = board.answer(8)
    if a != "saved":
        raise Stop(f"The board didn't take the settings: {a or 'no answer'}. You can use the steps on its screen instead.")


def set_up(board, town, keep=False):
    while True:
        s = ask_settings(town, keep)
        save(board, s)
        say("Saved. Waiting for the board to connect...")
        time.sleep(3)
        if report(board, 60) or not yes("\nEnter the settings again?"):
            return
        board.send("DASH setup")
        if board.state(30, lambda x: x == "setup") != "setup":
            raise Stop("The board didn't go back to its setup screen. Hold a finger on it for 6 seconds, then run this with --setup.")


def report(board, seconds):
    failing = []

    def done(x):  # give the Wi-Fi 20 seconds of failing before saying so
        failing[:] = (failing or [time.time()]) if x.startswith("nowifi") else []
        return x.startswith("ok") or bool(failing and time.time() - failing[0] > 20)

    st = board.state(seconds, done) or ""
    if st.startswith("ok"):
        say(f"\nDone. The dashboard is showing {st[3:] or 'your server'}. Container icons fill in over the first minute or so.")
        return True
    word = st.split(" ")
    if word[0] == "nowifi":
        why = "it can't see that network. It only sees 2.4 GHz" if word[1:] == ["201"] else "the password may be wrong"
        say(f"\nThe board can't join the Wi-Fi: {why}.")
    elif word[0] == "unraid":
        say("\nThe board is on the Wi-Fi but can't read Unraid yet. Its screen says why.")
    else:
        say("\nThe board hasn't connected yet. Its screen shows how it's going.")
    return False


def main():
    p = argparse.ArgumentParser(description="Flashes and sets up the Unraid dashboard screen.")
    p.add_argument("--setup", action="store_true", help="only change the settings")
    p.add_argument("--options", "--key", action="store_true", help="also change the API key, the weather, the picture frame, Joplin or the page order, and keep the rest")
    p.add_argument("--town", metavar="TOWN", help="also set the town for the weather, such as \"Sydney, New South Wales\"")
    p.add_argument("--pixel-clock", type=int, choices=range(10, 21), metavar="N", help="only change the panel timing, 10 to 20 MHz")
    p.add_argument("--port", help="serial port to use")
    a = p.parse_args()
    a.setup = a.setup or bool(a.pixel_clock)
    undo, tmp = [], tempfile.mkdtemp(prefix="unraid-dashboard-")
    try:
        port = a.port or find_port(undo)
        say(f"Found the board on {port}.")
        open_up(port)
        by_hand = False
        if not a.setup:
            download(tmp)
            by_hand = flash(tmp, port)
            say("\nFlashed.")
            if by_hand:
                input("Tap the board's RST button, then press Enter. ")
        board = Board(port)
        if a.setup:
            board.send("DASH setup")
            time.sleep(1)
            board.buf = b""
        st = board.state(30, lambda x: x == "setup" or (not a.setup and x.startswith("ok")))
        if st is None:
            raise Stop("The board isn't answering over USB. Tap its RST button and follow its screen.")
        if st == "setup" and a.pixel_clock:
            board.send(f"DASH set pclk={a.pixel_clock}")
            while (r := board.answer(8)) and r.startswith("state "):
                pass
            say("Saved. The screen is restarting." if r == "saved" else f"The board didn't take it: {r or 'no answer'}.")
        elif st == "setup":
            set_up(board, a.town, a.setup)
        elif a.options or a.town:
            say("Your settings were kept.")
            change_options(board, a.town, a.options)
        elif not a.setup:
            say("Your settings were kept.")
            report(board, 45)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
        for c in undo:
            subprocess.run(c)


if __name__ == "__main__":
    try:
        main()
    except Stop as e:
        sys.exit(f"\n{e}")
    except (KeyboardInterrupt, EOFError):
        sys.exit("\nStopped.")
