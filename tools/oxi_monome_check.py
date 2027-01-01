#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Test of OXIDE's monome grid mode (Config > GRID MONOME) without serialosc: does the host side of the monome handshake.

Linux, standard library only. It finds the serial port (/dev/serial/by-id/*monome*), asks what the device is (query, id, size, as
libmonome does), sweeps the LEDs and prints key presses. Ctrl+C to quit. See the README, "Monome grid mode".
"""
import glob
import os
import select
import sys
import termios
import time


def open_port():
    ports = glob.glob("/dev/serial/by-id/*monome*") or sys.argv[1:2]
    if not ports:
        sys.exit("No monome serial port found. Is the unit in GRID MONOME mode and connected by USB? (or give the port as an argument)")
    fd = os.open(ports[0], os.O_RDWR | os.O_NOCTTY)
    attrs = termios.tcgetattr(fd)
    attrs[0] = attrs[1] = attrs[3] = 0                      # raw
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    attrs[4] = attrs[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    print("port:", ports[0])
    return fd


def read(fd, timeout=0.4):
    data = b""
    while select.select([fd], [], [], timeout)[0]:
        chunk = os.read(fd, 256)
        if not chunk:
            break
        data += chunk
        timeout = 0.05
    return data


fd = open_port()
for name, msg in (("query", b"\x00"), ("id", b"\x01"), ("size", b"\x05"), ("version", b"\x0f")):
    os.write(fd, msg)
    print(f"{name:8}", read(fd))
os.write(fd, b"\x12")                                       # all off
for x in range(16):                                         # a moving column, then a level ramp
    os.write(fd, bytes([0x16, x, 0, 0xFF]))
    time.sleep(0.04)
    os.write(fd, bytes([0x16, x, 0, 0x00]))
os.write(fd, b"\x19\x03")                                   # all dim
print("Press pads; Ctrl+C to quit.")
try:
    buf = b""
    while True:
        buf += read(fd, 0.2)
        while len(buf) >= 3:
            if buf[0] in (0x20, 0x21):
                print(f"key x={buf[1]} y={buf[2]} {'down' if buf[0] == 0x21 else 'up'}")
                os.write(fd, bytes([0x18, buf[1], buf[2], 15 if buf[0] == 0x21 else 3]))
                buf = buf[3:]
            else:
                buf = buf[1:]
except KeyboardInterrupt:
    os.write(fd, b"\x12")
