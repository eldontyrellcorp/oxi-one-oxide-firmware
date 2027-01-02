# SPDX-License-Identifier: GPL-3.0-or-later
"""Backup and restore, against the firmware's own code built for the computer (test/backup_pipe.c).

    python3 test_backup.py PATH_TO/backup_pipe
"""
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import oxide_core as core  # noqa: E402


class PipeLink:
    def __init__(self, exe, projects):
        self.p = subprocess.Popen([exe, str(projects)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)

    def send(self, msg):
        self.p.stdin.write(msg)

    def read(self, timeout):
        msg = bytearray()
        while not msg.endswith(b"\xf7"):
            b = self.p.stdout.read(1)
            if not b:
                return None
            msg += b
        return bytes(msg)

    def close(self):
        pass            # the "unit" stays on; stop() switches it off

    def stop(self):
        self.p.stdin.close()
        assert self.p.wait(10) == 0


def main(exe):
    assert core.unpack7(core.pack7(bytes(range(256)))) == bytes(range(256))
    tmp = tempfile.mkdtemp()
    a, b = os.path.join(tmp, "a.oxbackup"), os.path.join(tmp, "b.oxbackup")

    unit = PipeLink(exe, 3)
    assert core.backup_projects(a, unit) == 3
    unit.stop()
    saved = core.load_backup(a)
    assert [p["name"] for p in saved] == ["SONG 1", "SONG 2", "SONG 3"]

    # onto an empty unit, then a second time over what is now there
    unit = PipeLink(exe, 0)
    assert core.restore_projects(saved, unit) == 3
    assert core.restore_projects(saved, unit) == 3
    assert core.backup_projects(b, unit) == 3
    assert core.load_backup(b) == saved

    # a damaged project is refused and the slot keeps what it had
    bad = [{**saved[0], "sectors": dict(saved[0]["sectors"])}]
    main_sector = bytearray(bad[0]["sectors"][0])
    main_sector[40] ^= 1
    bad[0]["sectors"][0] = bytes(main_sector)
    try:
        core.restore_projects(bad, unit)
        raise AssertionError("a damaged project was accepted")
    except core.InstallError:
        pass
    assert core.backup_projects(b, unit) == 3 and core.load_backup(b) == saved
    unit.stop()

    with open(a, "w") as f:
        f.write('{"format": "something else"}')
    try:
        core.load_backup(a)
        raise AssertionError("a foreign file was accepted")
    except core.InstallError:
        pass
    print("backup tests passed")


if __name__ == "__main__":
    main(sys.argv[1])
