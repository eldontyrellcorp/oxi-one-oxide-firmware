# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for oxide_core that need no hardware and no network:
   python3 test_core.py FIRMWARE.syx FIRMWARE.bin"""
import sys, threading
import oxide_core as c

syx, binf = sys.argv[1], sys.argv[2]
a, b = c.load_messages(syx), c.load_messages(binf)
assert a == b, ".bin and .syx must give the same messages"

# damaged files are refused
raw = bytearray(open(syx, "rb").read())
raw[100] ^= 1
open("bad.syx", "wb").write(raw)
try:
    c.load_messages("bad.syx"); raise SystemExit("corrupt file accepted")
except c.InstallError:
    pass
open("bad2.syx", "wb").write(open(syx, "rb").read()[:5000])
try:
    c.load_messages("bad2.syx"); raise SystemExit("truncated file accepted")
except c.InstallError:
    pass
open("bad3.bin", "wb").write(b"\0" * 5000)
try:
    c.load_messages("bad3.bin"); raise SystemExit("junk accepted")
except c.InstallError:
    pass

# checksum file parsing
sums = "%s  OXIDE-1.1.syx\n%s *other.bin\n" % ("a" * 64, "b" * 64)
assert c.expected_sha256(sums, "OXIDE-1.1.syx") == "a" * 64
assert c.expected_sha256(sums, "other.bin") == "b" * 64
assert c.expected_sha256(sums, "nope") is None

# host allow-list
for url in ("http://github.com/x", "https://evil.example/x", "https://github.com.evil.example/x"):
    try:
        c._get(url); raise SystemExit("url accepted: " + url)
    except c.InstallError:
        pass

class Fake:
    def __init__(self, mode): self.sent, self.mode, self.closed = [], mode, False
    def send(self, m): self.sent.append(m)
    def drain(self): pass
    def close(self): self.closed = True
    def read(self, t):
        if self.mode == "nack" and len(self.sent) == 4: return c.NACK
        if self.mode == "silent" and len(self.sent) == 3: return None
        return c.ACK
c.SETTLE_S = 0; c.ACK_TIMEOUT_S = 0

f = Fake("ok"); seen = []
c.upload(a, lambda n, t: seen.append((n, t)), link=f)
assert f.sent[0] == c.RESTART and f.sent[1:-2] == a[:-1] and f.sent[-2] == a[-1] and f.sent[-1] == c.EXIT
assert seen[-1] == (len(a) - 1, len(a) - 1) and f.closed

for mode in ("nack", "silent"):
    f = Fake(mode)
    try:
        c.upload(a, link=f); raise SystemExit(mode + " not detected")
    except c.InstallError:
        assert f.sent[-1] == c.EXIT and f.closed   # always leaves the bootloader in a clean state

ev = threading.Event(); ev.set(); f = Fake("ok")
try:
    c.upload(a, cancel=ev, link=f); raise SystemExit("cancel ignored")
except c.InstallError:
    assert f.sent[-1] == c.EXIT

# Bluetooth chip zip: one .syx member, read in memory
import zipfile, os, tempfile
d = tempfile.mkdtemp()
def mk(name, members):
    with zipfile.ZipFile(os.path.join(d, name), "w") as z:
        for n, b in members: z.writestr(n, b)
    return os.path.join(d, name)
good = mk("ok.zip", [("README.txt", b"x"), ("OXIDE-BT-chip-1.9.syx", open(syx, "rb").read())])
n, data = c.bt_from_zip(good)
assert n == "OXIDE-BT-chip-1.9.syx" and data == open(syx, "rb").read()
for bad in (mk("none.zip", [("a.txt", b"x")]), mk("two.zip", [("a.syx", b"1"), ("b.syx", b"2")]),
            mk("dir.zip", [("../evil.syx", b"1")]), mk("sub.zip", [("x/a.syx", b"1")])):
    try:
        c.bt_from_zip(bad); raise SystemExit("bad zip accepted: " + bad)
    except c.InstallError:
        pass
open(os.path.join(d, "junk.zip"), "wb").write(b"not a zip")
try:
    c.bt_from_zip(os.path.join(d, "junk.zip")); raise SystemExit("junk zip accepted")
except c.InstallError:
    pass
print("installer core tests passed")
