# SPDX-License-Identifier: GPL-3.0-or-later
"""OXIDE installer: the parts that do not need a screen.

Finds releases of the OXIDE firmware on GitHub, downloads and checks one, and
uploads it to an OXI ONE (MK1) that is in bootloader mode over USB MIDI.

The update protocol (SysEx page format, ACK/NACK handshake) is the one of the
official OXI ONE MK1 SDK, https://github.com/OXI-Instruments/OXI-ONE-MK1-SDK
(MIT licence, Copyright (c) 2026 OXI Instruments), tools/oxi_one_upload.py.
This file re-implements it so the installer can ship as a single program.
Installing only ever talks to the bootloader's firmware-update channel. Backing up
and restoring projects talks to a running OXIDE that has Config > BACKUP switched on.
"""

import base64
import hashlib
import json
import os
import queue
import re
import select
import shutil
import struct
import subprocess
import sys
import threading
import time
import zipfile
import urllib.error
import urllib.parse
import urllib.request

REPO = "eldontyrellcorp/oxi-one-oxide-firmware"
API = f"https://api.github.com/repos/{REPO}/releases"
ALLOWED_HOSTS = ("github.com", "githubusercontent.com")
USER_AGENT = "OXIDE-Installer"

# --- protocol (same constants as the SDK tool) ------------------------------
HEADER = bytes([0xF0, 0x00, 0x21, 0x5B, 0x00, 0x01])
CMD_PAGE = bytes([0x00, 0x7E])
CMD_RESET = bytes([0x00, 0x7F])
END = 0xF7
RESTART = HEADER + bytes([0x00, 0x55, END])
EXIT = HEADER + bytes([0x00, 0x52, END])
ACK = HEADER + bytes([0x00, 0x53, END])
NACK = HEADER + bytes([0x00, 0x54, END])
PAGE_SIZE = 2048
APP_BASE = 0x08004000
APP_MAX_SIZE = 512 * 1024 - 16 * 1024
RAM_START, RAM_END = 0x20000000, 0x20020000
BOOTLOADER_PORT = "OXI ONE FW Update"
SETTLE_S = 0.2
ACK_TIMEOUT_S = 4.0
PAGE_MSG_LEN = len(HEADER) + len(CMD_PAGE) + (PAGE_SIZE + 1) * 2 + 1


class InstallError(Exception):
    pass


# --- releases ---------------------------------------------------------------
def _get(url, timeout=20):
    parts = urllib.parse.urlparse(url)
    host = parts.hostname or ""
    if parts.scheme != "https" or not any(host == h or host.endswith("." + h) for h in ALLOWED_HOSTS):
        raise InstallError(f"refusing to download from {url}")
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT, "Accept": "application/vnd.github+json"})
    try:
        return urllib.request.urlopen(req, timeout=timeout)
    except urllib.error.HTTPError as e:
        raise InstallError(f"GitHub answered {e.code} for {parts.path}") from e
    except (urllib.error.URLError, OSError) as e:
        raise InstallError("could not reach GitHub: check your internet connection") from e


def list_releases(limit=10):
    """Newest first. Each: {tag, name, notes, date, syx:{name,url,size}|None, bin:..., sums:...}."""
    with _get(f"{API}?per_page={limit}") as r:
        data = json.load(r)
    out = []
    for rel in data:
        if rel.get("draft"):
            continue
        assets = {}
        for a in rel.get("assets", []):
            n = a["name"].lower()
            info = {"name": a["name"], "url": a["browser_download_url"], "size": a.get("size", 0)}
            if n.endswith(".syx"):
                assets["syx"] = info
            elif n.endswith(".bin") and "installer" not in n:
                assets["bin"] = info
            elif n.endswith(".zip") and "bt-chip" in n:
                assets["bt"] = info
            elif n == "sha256sums":
                assets["sums"] = info
        if "syx" not in assets and "bin" not in assets:
            continue
        out.append({
            "tag": rel["tag_name"],
            "name": rel.get("name") or rel["tag_name"],
            "notes": rel.get("body") or "",
            "date": (rel.get("published_at") or "")[:10],
            "prerelease": bool(rel.get("prerelease")),
            **assets,
        })
    return out


def download(info, dest_dir, progress=None, cancel=None):
    path = os.path.join(dest_dir, os.path.basename(info["name"]))
    done = 0
    with _get(info["url"], timeout=30) as r, open(path, "wb") as f:
        total = int(r.headers.get("Content-Length") or info.get("size") or 0)
        while True:
            if cancel is not None and cancel.is_set():
                raise InstallError("cancelled")
            chunk = r.read(65536)
            if not chunk:
                break
            f.write(chunk)
            done += len(chunk)
            if progress and total:
                progress(done, total)
    return path


def expected_sha256(sums_text, filename):
    for line in sums_text.splitlines():
        m = re.match(r"^([0-9a-fA-F]{64})\s+\*?(.+?)\s*$", line)
        if m and m.group(2) == filename:
            return m.group(1).lower()
    return None


def bt_from_zip(zip_path):
    """The Bluetooth chip updater inside OXIDE-BT-chip-*.zip. Reads one member into memory (never extracts files)."""
    try:
        with zipfile.ZipFile(zip_path) as z:
            names = [i for i in z.infolist() if i.filename.lower().endswith(".syx") and "/" not in i.filename and not i.filename.startswith("..")]
            if len(names) != 1 or names[0].file_size > 1024 * 1024:
                raise InstallError("this zip does not hold exactly one Bluetooth chip .syx file")
            data = z.read(names[0])
    except zipfile.BadZipFile as e:
        raise InstallError("the Bluetooth chip zip is damaged") from e
    return names[0].filename, data


def fetch_bt_chip(release, dest_dir, progress=None, cancel=None):
    """Download the release's Bluetooth chip zip, check it, return (name, messages, note)."""
    info = release.get("bt")
    if not info:
        raise InstallError("this release has no Bluetooth chip firmware")
    path = download(info, dest_dir, progress, cancel)
    note = "no checksum file in this release"
    if release.get("sums"):
        sums_path = download(release["sums"], dest_dir)
        with open(sums_path, encoding="utf-8", errors="replace") as f:
            want = expected_sha256(f.read(), info["name"])
        if want is None:
            raise InstallError(f"{info['name']} is not listed in the release's checksums")
        if hashlib.sha256(open(path, "rb").read()).hexdigest() != want:
            raise InstallError("the download is damaged (checksum mismatch); try again")
        note = "checksum OK"
    name, data = bt_from_zip(path)
    inner = os.path.join(dest_dir, "bt-" + os.path.basename(name))
    with open(inner, "wb") as f:
        f.write(data)
    return name, load_messages(inner), note


def fetch_firmware(release, dest_dir, progress=None, cancel=None):
    """Download the release's firmware and check it. Returns (path, messages, note)."""
    info = release.get("syx") or release.get("bin")
    path = download(info, dest_dir, progress, cancel)
    note = "no checksum file in this release"
    if release.get("sums"):
        sums_path = download(release["sums"], dest_dir)
        with open(sums_path, encoding="utf-8", errors="replace") as f:
            want = expected_sha256(f.read(), info["name"])
        if want is None:
            raise InstallError(f"{info['name']} is not listed in the release's checksums")
        got = hashlib.sha256(open(path, "rb").read()).hexdigest()
        if got != want:
            raise InstallError("the download is damaged (checksum mismatch); try again")
        note = "checksum OK"
    return path, load_messages(path), note


# --- firmware file checks ---------------------------------------------------
def _nibbles(data):
    out = bytearray()
    for b in data:
        out += bytes((b >> 4, b & 15))
    return bytes(out)


def _check_image(image):
    if len(image) < 8 or len(image) > APP_MAX_SIZE:
        raise InstallError("this is not an OXI ONE firmware (wrong size)")
    stack, reset = struct.unpack_from("<II", image)
    if not RAM_START < stack <= RAM_END or not (reset & 1) or not APP_BASE <= (reset & ~1) < APP_BASE + APP_MAX_SIZE:
        raise InstallError("this is not an OXI ONE MK1 firmware image")


def build_messages(image):
    _check_image(image)
    msgs = []
    for off in range(0, len(image), PAGE_SIZE):
        page = image[off:off + PAGE_SIZE].ljust(PAGE_SIZE, b"\0")
        msgs.append(HEADER + CMD_PAGE + _nibbles(page + bytes([sum(page) & 0xFF])) + bytes([END]))
    msgs.append(HEADER + CMD_RESET + bytes([END]))
    return msgs


def split_syx(data):
    msgs, start = [], None
    for i, b in enumerate(data):
        if b == 0xF0:
            start = i
        elif b == END and start is not None:
            msgs.append(data[start:i + 1])
            start = None
    return msgs


def verify_messages(msgs):
    """Every page well-formed with a correct checksum, ending with the reset message."""
    if len(msgs) < 2 or msgs[-1] != HEADER + CMD_RESET + bytes([END]):
        raise InstallError("this file is not an OXI ONE update (.syx)")
    first = None
    for n, m in enumerate(msgs[:-1], 1):
        if len(m) != PAGE_MSG_LEN or not m.startswith(HEADER + CMD_PAGE) or any(b > 0x7F for b in m[1:-1]):
            raise InstallError(f"page {n} of the update file is malformed")
        body = m[len(HEADER) + 2:-1]
        page = bytes((body[i] << 4) | body[i + 1] for i in range(0, len(body), 2))
        if sum(page[:PAGE_SIZE]) & 0xFF != page[PAGE_SIZE]:
            raise InstallError(f"page {n} of the update file is corrupt")
        if first is None:
            first = page[:PAGE_SIZE]
    if (len(msgs) - 1) * PAGE_SIZE > APP_MAX_SIZE:
        raise InstallError("the update is too big for the OXI ONE")
    _check_image(first)


def load_messages(path):
    with open(path, "rb") as f:
        data = f.read()
    if path.lower().endswith(".syx"):
        msgs = split_syx(data)
    else:
        msgs = build_messages(data)
    verify_messages(msgs)
    return msgs


# --- talking to the OXI ONE -------------------------------------------------
def _import_rtmidi():
    try:
        import rtmidi
        return rtmidi
    except ImportError:
        return None


def _amidi_device(name=BOOTLOADER_PORT):
    """Linux: the raw MIDI device of the bootloader (or of the port with `name`), or None."""
    if not sys.platform.startswith("linux") or not shutil.which("amidi"):
        return None
    try:
        out = subprocess.run(["amidi", "-l"], capture_output=True, text=True, timeout=5).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    for line in out.splitlines():
        m = re.search(r"hw:(\d+),(\d+),(\d+)\s+(.*)", line)
        if m and name.lower() in m.group(4).lower():
            dev = f"/dev/snd/midiC{m.group(1)}D{m.group(2)}"
            return dev if os.path.exists(dev) else None
    return None


def bootloader_present():
    """True when an OXI ONE in bootloader mode is connected."""
    if _amidi_device():
        return True
    rt = _import_rtmidi()
    if rt is None:
        return False
    try:
        m = rt.MidiOut()
        found = any(BOOTLOADER_PORT.lower() in p.lower() for p in m.get_ports())
        m.delete() if hasattr(m, "delete") else None
        return found
    except Exception:
        return False


def midi_support_problem():
    """A sentence to show the user when uploading cannot work at all, else None."""
    if _amidi_device() or _import_rtmidi() is not None:
        return None
    if sys.platform.startswith("linux"):
        return "Install python-rtmidi (pip install python-rtmidi) or alsa-utils (amidi)."
    return "The MIDI library (python-rtmidi) is missing."


class _RawLink:
    """Linux raw MIDI device: blocks when the USB buffer is full instead of losing data."""

    def __init__(self, dev):
        self.fd = os.open(dev, os.O_RDWR)
        self.buf = bytearray()

    def send(self, msg):
        view = memoryview(msg)
        while view:
            _, w, _ = select.select([], [self.fd], [], 5)
            if not w:
                raise InstallError("the OXI ONE stopped accepting data")
            view = view[os.write(self.fd, view):]

    def read(self, timeout):
        end = time.monotonic() + timeout
        while True:
            s = self.buf.find(0xF0)
            e = self.buf.find(0xF7, s) if s >= 0 else -1
            if s >= 0 and e >= 0:
                msg = bytes(self.buf[s:e + 1])
                del self.buf[:e + 1]
                return msg
            left = end - time.monotonic()
            if left <= 0:
                return None
            if select.select([self.fd], [], [], left)[0]:
                self.buf += os.read(self.fd, 4096)

    def drain(self):
        while select.select([self.fd], [], [], 0)[0]:
            os.read(self.fd, 4096)
        self.buf.clear()

    def close(self):
        os.close(self.fd)


class _RtLink:
    def __init__(self, rt, name=BOOTLOADER_PORT, missing="the OXI ONE is not in bootloader mode"):
        self.out, self.inp = rt.MidiOut(), rt.MidiIn()
        self.inp.ignore_types(sysex=False)
        self.q = queue.Queue()
        for midi in (self.out, self.inp):
            ports = midi.get_ports()
            idx = [i for i, p in enumerate(ports) if name.lower() in p.lower()]
            if not idx:
                raise InstallError(missing)
            midi.open_port(idx[0])
        self.inp.set_callback(lambda ev, _d: self.q.put(bytes(ev[0])))

    def send(self, msg):
        self.out.send_message(list(msg))

    def read(self, timeout):
        try:
            return self.q.get(timeout=timeout)
        except queue.Empty:
            return None

    def drain(self):
        while not self.q.empty():
            self.q.get_nowait()

    def close(self):
        for midi in (self.inp, self.out):
            try:
                midi.close_port()
            except Exception:
                pass


def open_link():
    dev = _amidi_device()
    if dev:
        try:
            return _RawLink(dev)
        except OSError:
            pass  # no permission on the raw device: try the sequencer-free rtmidi route
    rt = _import_rtmidi()
    if rt is None:
        raise InstallError(midi_support_problem() or "no MIDI support")
    return _RtLink(rt)


def upload(msgs, progress=None, cancel=None, link=None):
    """Send verified messages to the bootloader. progress(done, total)."""
    pages, final = msgs[:-1], msgs[-1]
    link = link or open_link()
    try:
        time.sleep(SETTLE_S)
        link.send(RESTART)  # restart the page counter after an interrupted upload
        time.sleep(SETTLE_S)
        link.drain()
        for n, page in enumerate(pages, 1):
            if cancel is not None and cancel.is_set():
                raise InstallError("cancelled")
            link.send(page)
            while True:
                reply = link.read(ACK_TIMEOUT_S)
                if reply is None:
                    raise InstallError(f"no answer to page {n} within {ACK_TIMEOUT_S:.0f} s")
                if reply == ACK:
                    break
                if reply == NACK:
                    raise InstallError(f"the OXI ONE refused page {n}")
            if progress:
                progress(n, len(pages))
        link.send(final)
        link.send(EXIT)
    except BaseException:
        try:
            link.send(EXIT)
        except Exception:
            pass
        raise
    finally:
        try:
            link.close()
        except Exception:
            pass


# --- project backup and restore (the protocol of src/backup.c) ---------------
APP_PORT = "OXIDE"
BK_HEADER = bytes([0xF0, 0x7D, ord("O"), ord("X")])
BK_HELLO, BK_INFO, BK_READ, BK_BEGIN, BK_PREPARE, BK_WRITE, BK_END = range(1, 8)
BK_OK, BK_EMPTY, BK_LOCKED, BK_BUSY, BK_FAIL, BK_OFF, BK_RUNNING, BK_BAD = range(8)
BK_CHUNK, BK_SECTOR = 128, 4096
BK_BUSY_WAIT_S = 16.0       # the unit limits how often it erases: one more sector every 15 s
BK_BUSY_TRIES = 8
_BK_ERRORS = {
    BK_LOCKED: "that slot holds data that is not OXIDE's; it was left alone",
    BK_FAIL: "the OXI ONE could not write or check the data",
    BK_OFF: "switch on Config > BACKUP on the OXI ONE",
    BK_RUNNING: "stop the sequencer on the OXI ONE first",
    BK_BAD: "the OXI ONE did not accept the request (was a project saved on it meanwhile?)",
}


def pack7(data):
    out = bytearray()
    for i in range(0, len(data), 7):
        group = data[i:i + 7]
        out.append(sum((b >> 7) << k for k, b in enumerate(group)))
        out += bytes(b & 0x7F for b in group)
    return bytes(out)


def unpack7(data):
    out = bytearray()
    for i in range(0, len(data), 8):
        high = data[i]
        out += bytes(b | (((high >> k) & 1) << 7) for k, b in enumerate(data[i + 1:i + 8]))
    return bytes(out)


def open_app_link():
    """The MIDI port of a running OXIDE."""
    missing = "no OXI ONE running OXIDE was found: switch it on and connect it over USB"
    dev = _amidi_device(APP_PORT)
    if dev:
        try:
            return _RawLink(dev)
        except OSError:
            pass
    rt = _import_rtmidi()
    if rt is None:
        raise InstallError(midi_support_problem() or missing)
    return _RtLink(rt, APP_PORT, missing)


def _ask(link, cmd, *args, data=b"", timeout=3.0, tries=3):
    """One request; returns (status, payload). Every request may safely be sent again."""
    msg = BK_HEADER + bytes([cmd, *args]) + data + bytes([END])
    for _ in range(tries):
        link.send(msg)
        end = time.monotonic() + timeout
        while True:
            reply = link.read(max(0.0, end - time.monotonic()))
            if reply is None:
                break
            reply = bytes(b for b in reply if b < 0xF8)     # clock and the like may arrive in between
            if reply.startswith(BK_HEADER + bytes([cmd | 0x40])) and len(reply) >= 7:
                return reply[5], reply[6:-1]
            if time.monotonic() >= end:
                break
    raise InstallError("the OXI ONE did not answer (is this the latest OXIDE, with Config > BACKUP on?)")


def _check(status):
    if status != BK_OK:
        raise InstallError(_BK_ERRORS.get(status, f"the OXI ONE answered with error {status}"))


def _patiently(link, cmd, *args, cancel=None, waiting=None):
    """A request that erases: wait out the unit's erase limit."""
    for _ in range(BK_BUSY_TRIES):
        status, payload = _ask(link, cmd, *args)
        if status != BK_BUSY:
            _check(status)
            return payload
        if waiting:
            waiting()
        stop = time.monotonic() + BK_BUSY_WAIT_S
        while time.monotonic() < stop:
            if cancel is not None and cancel.is_set():
                raise InstallError("cancelled")
            time.sleep(min(0.2, BK_BUSY_WAIT_S))
    raise InstallError("the OXI ONE keeps refusing to erase; try again in a few minutes")


def list_projects(link):
    """[{slot, name, units}] of the slots that hold a project, plus the number of slots."""
    status, hello = _ask(link, BK_HELLO)
    _check(status)
    if len(hello) < 3 or hello[0] != 1:
        raise InstallError("this OXIDE speaks a newer backup protocol: update the installer")
    out = []
    for slot in range(hello[1]):
        status, info = _ask(link, BK_INFO, slot)
        if status in (BK_EMPTY, BK_LOCKED):
            continue
        _check(status)
        mask = info[0] | info[1] << 7
        out.append({"slot": slot, "name": info[2:].decode("ascii", "replace"),
                    "units": [u for u in range(hello[2]) if mask >> u & 1]})
    return out


def backup_projects(path, link=None, progress=None, cancel=None):
    """Save every project on the unit to a file. Returns how many."""
    link = link or open_app_link()
    try:
        projects = list_projects(link)
        if not projects:
            raise InstallError("there is no saved project on the OXI ONE")
        total = sum(len(p["units"]) for p in projects)
        done = 0
        saved = []
        for p in projects:
            _ask(link, BK_INFO, p["slot"])                   # selects the copy that READ reads
            sectors = {}
            for u in p["units"]:
                data = bytearray()
                for chunk in range(BK_SECTOR // BK_CHUNK):
                    if cancel is not None and cancel.is_set():
                        raise InstallError("cancelled")
                    status, payload = _ask(link, BK_READ, p["slot"], u, chunk)
                    _check(status)
                    part = unpack7(payload)
                    if len(part) != BK_CHUNK:
                        raise InstallError("a reply was damaged; try again")
                    data += part
                sectors[str(u)] = base64.b64encode(bytes(data).rstrip(b"\xff")).decode("ascii")
                done += 1
                if progress:
                    progress(done, total)
            saved.append({"slot": p["slot"], "name": p["name"], "sectors": sectors})
        tmp = path + ".part"
        with open(tmp, "w", encoding="ascii") as f:
            json.dump({"format": "oxide-backup", "version": 1, "projects": saved}, f)
        os.replace(tmp, path)
        return len(saved)
    finally:
        link.close()


def load_backup(path):
    """The projects of a backup file: [{slot, name, sectors: {unit: bytes}}]."""
    try:
        if os.path.getsize(path) > 8 * 1024 * 1024:
            raise ValueError
        with open(path, encoding="ascii") as f:
            doc = json.load(f)
        if doc["format"] != "oxide-backup" or doc["version"] != 1:
            raise ValueError
        out = []
        for p in doc["projects"]:
            sectors = {int(u): base64.b64decode(v, validate=True) for u, v in p["sectors"].items()}
            if not 0 <= p["slot"] < 128 or 0 not in sectors or any(not 0 <= u < 14 or not 0 < len(d) <= BK_SECTOR for u, d in sectors.items()):
                raise ValueError
            out.append({"slot": int(p["slot"]), "name": str(p["name"])[:12], "sectors": sectors})
        if not out or len({p["slot"] for p in out}) != len(out):
            raise ValueError
        return out
    except (ValueError, KeyError, TypeError, AttributeError, UnicodeDecodeError) as e:
        raise InstallError("this is not an OXIDE backup file, or it is damaged") from e


def restore_projects(projects, link=None, progress=None, cancel=None, waiting=None):
    """Write the projects of load_backup() into their slots, replacing what is there. Returns how many."""
    link = link or open_app_link()
    try:
        status, _ = _ask(link, BK_HELLO)
        _check(status)
        total = sum(len(p["sectors"]) for p in projects)
        done = 0
        for p in projects:
            _patiently(link, BK_BEGIN, p["slot"], cancel=cancel, waiting=waiting)
            # The pattern pool and spill first, the project's own sector last: until END the slot's old project counts.
            for u in sorted(p["sectors"], reverse=True):
                _patiently(link, BK_PREPARE, u, cancel=cancel, waiting=waiting)
                data = p["sectors"][u]
                data = data.ljust((len(data) + BK_CHUNK - 1) // BK_CHUNK * BK_CHUNK, b"\xff")
                for chunk in range(len(data) // BK_CHUNK):
                    if cancel is not None and cancel.is_set():
                        raise InstallError("cancelled")
                    status, _ = _ask(link, BK_WRITE, u, chunk, data=pack7(data[chunk * BK_CHUNK:(chunk + 1) * BK_CHUNK]))
                    _check(status)
                done += 1
                if progress:
                    progress(done, total)
            _patiently(link, BK_END, cancel=cancel, waiting=waiting)
        return len(projects)
    finally:
        link.close()


def run_in_thread(fn, *args):
    t = threading.Thread(target=fn, args=args, daemon=True)
    t.start()
    return t
