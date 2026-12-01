#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Flip one byte inside the marker block of the test file in a disk image.
Usage: damage.py <disk.img>"""
import sys

marker = b"VERITYMARKER#42!"
with open(sys.argv[1], "r+b") as f:
    data = f.read()
    hits = []
    i = data.find(marker)
    while i >= 0:
        hits.append(i)
        i = data.find(marker, i + 1)
    # The block is 256 consecutive markers; report distinct 4K blocks.
    blocks = sorted({h // 4096 * 4096 for h in hits})
    print("marker blocks at", [hex(b) for b in blocks])
    if len(blocks) != 1:
        sys.exit("expected exactly one marker block")
    off = blocks[0] + 100
    f.seek(off)
    b = f.read(1)
    f.seek(off)
    f.write(bytes([b[0] ^ 0xFF]))
    print("flipped byte at", hex(off))
