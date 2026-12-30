#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Upload a .bin/.syx to the OXI ONE bootloader through ALSA's raw MIDI device.

The SDK's oxi_one_upload.py goes through the ALSA sequencer, where a 4 KB
page overflows the USB MIDI buffer on some Linux setups ("seq_midi: MIDI
output buffer overrun" in dmesg) and the bootloader never answers. Writing to
the raw device blocks when the buffer is full instead, so nothing is lost.

Same protocol and page format as the SDK tool (it is imported from there).
Linux only. Usage: oxi_flash_raw.py [--sdk DIR] firmware.(bin|syx)
"""
import argparse
import importlib.util
import os
import re
import select
import subprocess
import sys
import time
from pathlib import Path


def load_sdk_tool(sdk: Path):
    path = sdk / "tools" / "oxi_one_upload.py"
    spec = importlib.util.spec_from_file_location("oxi_one_upload", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def find_device(name: str) -> str:
    out = subprocess.run(["amidi", "-l"], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        m = re.search(r"hw:(\d+),(\d+),(\d+)\s+(.*)", line)
        if m and name.lower() in m.group(4).lower():
            return f"/dev/snd/midiC{m.group(1)}D{m.group(2)}"
    sys.exit(f'no raw MIDI device "{name}": put the OXI ONE in bootloader mode (hold Mute while switching on)')


class Link:
    def __init__(self, dev: str):
        self.fd = os.open(dev, os.O_RDWR)
        self.buf = bytearray()

    def send(self, msg: bytes) -> None:
        view = memoryview(msg)
        while view:
            _, w, _ = select.select([], [self.fd], [], 5)
            if not w:
                raise TimeoutError("the OXI ONE stopped accepting data")
            view = view[os.write(self.fd, view):]

    def read_message(self, timeout: float):
        """Next complete SysEx message, or None on timeout."""
        deadline = time.monotonic() + timeout
        while True:
            start = self.buf.find(0xF0)
            end = self.buf.find(0xF7, start) if start >= 0 else -1
            if start >= 0 and end >= 0:
                msg = bytes(self.buf[start:end + 1])
                del self.buf[:end + 1]
                return msg
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            r, _, _ = select.select([self.fd], [], [], left)
            if r:
                self.buf += os.read(self.fd, 4096)

    def drain(self):
        while select.select([self.fd], [], [], 0)[0]:
            os.read(self.fd, 4096)
        self.buf.clear()


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("firmware")
    ap.add_argument("--sdk", default=str(Path(__file__).resolve().parents[2] / "sdk"))
    ap.add_argument("--port", default="OXI ONE FW Update")
    args = ap.parse_args()

    sdk = load_sdk_tool(Path(args.sdk))
    messages = sdk.load_messages(Path(args.firmware))
    pages, final = messages[:-1], messages[-1]
    dev = find_device(args.port)
    print(f"Uploading {len(pages)} pages to {dev}")

    link = Link(dev)
    try:
        time.sleep(sdk.SETTLE_S)
        link.send(sdk.RESTART)
        time.sleep(sdk.SETTLE_S)
        link.drain()
        for n, page in enumerate(pages, 1):
            link.send(page)
            while True:
                reply = link.read_message(sdk.ACK_TIMEOUT_S)
                if reply is None:
                    raise RuntimeError(f"no answer to page {n} within {sdk.ACK_TIMEOUT_S:.0f} s")
                if reply == sdk.ACK:
                    break
                if reply == sdk.NACK:
                    raise RuntimeError(f"the bootloader refused page {n}")
            print(f"\rpage {n}/{len(pages)}", end="", flush=True)
        link.send(final)
        link.send(sdk.EXIT)
    except (RuntimeError, TimeoutError) as e:
        try:
            link.send(sdk.EXIT)
        except Exception:
            pass
        sys.exit(f"\nerror: {e}. Put the OXI ONE back in bootloader mode and try again.")
    finally:
        os.close(link.fd)
    print("\nDone. The OXI ONE restarts with the new firmware.")


if __name__ == "__main__":
    main()
