#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""preview/out/*.fb -> PNG (OLED look, 5x zoom). Usage: to_png.py out_dir"""
import sys, glob, os
from PIL import Image
S = 5
for fb in sorted(glob.glob(os.path.join(sys.argv[1], "*.fb"))):
    d = open(fb, "rb").read()
    img = Image.new("RGB", (128 * S + 2 * S, 64 * S + 2 * S), (4, 6, 10))
    px = img.load()
    for page in range(8):
        for x in range(128):
            b = d[page * 128 + x]
            for bit in range(8):
                if b >> bit & 1:
                    y = page * 8 + bit
                    for dy in range(S - 1):
                        for dx in range(S - 1):
                            px[S + x * S + dx, S + y * S + dy] = (120, 215, 255)
    img.save(fb[:-3] + ".png")
    print(fb[:-3] + ".png")
