#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Extract the raw arm64 Image from an EFI zboot vmlinuz (zstd or gzip payload).
Usage: unzboot.py <vmlinuz> <out Image>"""
import struct, subprocess, sys

d = open(sys.argv[1], "rb").read()
assert d[:2] == b"MZ" and d[4:8] == b"zimg", "not a zboot image"
off, size = struct.unpack_from("<II", d, 8)
comp = d[24:32].rstrip(b"\0").decode()
payload = d[off:off + size]
cmd = {"zstd": ["zstd", "-dc"], "gzip": ["gzip", "-dc"]}[comp]
img = subprocess.run(cmd, input=payload, stdout=subprocess.PIPE, check=True).stdout
assert img[56:60] == b"ARM\x64", "payload is not an arm64 Image"
open(sys.argv[2], "wb").write(img)
print("%s: %s payload %d -> Image %d bytes" % (sys.argv[1], comp, size, len(img)))
