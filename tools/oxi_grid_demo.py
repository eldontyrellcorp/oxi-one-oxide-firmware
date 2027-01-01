#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Demo / test of OXIDE's Grid page (Config > GRID) over USB MIDI.

Sweeps a rainbow over the 16 x 8 pads, then lights a pad while you hold it and prints the presses and the encoder turns.
Needs python-rtmidi (pip install python-rtmidi). Ctrl+C to quit. See the README, "Grid page".

Protocol (MIDI channel 16): pad (column x 0-15, row y 0-7, top row first) = note y*16+x.
  unit -> host: note on 127 / note off for the pads, CC 16-19 (64 + turn) for the encoders
  host -> unit: note on, velocity = hue (bits 4-6) * 16 + level (bits 0-3, 0 = off); note off = off; CC 0 = all off
"""
import sys
import time

import rtmidi

CH = 15


def find(io):
    for i in range(io.get_port_count()):
        name = io.get_port_name(i)
        if "OXI ONE" in name and "Update" not in name:
            return i
    sys.exit("No OXI ONE MIDI port found (is the unit running and connected by USB?)")


out, inp = rtmidi.MidiOut(), rtmidi.MidiIn()
out.open_port(find(out))
inp.open_port(find(inp))
inp.ignore_types(sysex=True, timing=True, active_sense=True)


def light(x, y, hue, level):
    out.send_message([0x90 | CH, y * 16 + x, (hue << 4) | level])


out.send_message([0xB0 | CH, 0, 0])
for x in range(16):
    for y in range(8):
        light(x, y, 1 + (x + y) % 7, 15)
    time.sleep(0.04)
time.sleep(0.5)
out.send_message([0xB0 | CH, 0, 0])
print("Hold pads on the unit; turn the encoders. Ctrl+C to quit.")
try:
    while True:
        m = inp.get_message()
        if m is None:
            time.sleep(0.002)
            continue
        msg = m[0]
        if len(msg) != 3 or msg[0] & 0x0F != CH:
            continue
        kind, a, b = msg[0] & 0xF0, msg[1], msg[2]
        if kind == 0x90 and b:
            print(f"pad x={a % 16} y={a // 16} down")
            light(a % 16, a // 16, 4, 15)
        elif kind in (0x80, 0x90):
            print(f"pad x={a % 16} y={a // 16} up")
            light(a % 16, a // 16, 0, 0)
        elif kind == 0xB0 and 16 <= a <= 19:
            print(f"encoder {a - 15}: {b - 64:+d}")
except KeyboardInterrupt:
    out.send_message([0xB0 | CH, 0, 0])
