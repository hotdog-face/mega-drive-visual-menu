#!/usr/bin/env python3
"""Decode .vma pictures back to images (for checking what the console will show)."""
import struct
from PIL import Image

LEVELS = [0, 52, 87, 116, 144, 172, 206, 255]


def decode(blob):
    assert blob[:4] == b"VMA1"
    w, h = blob[4], blob[5]
    pals = []
    for p in range(3):
        cols = struct.unpack(">16H", blob[8 + p * 32:8 + p * 32 + 32])
        pals.append([(LEVELS[(c >> 1) & 7], LEVELS[(c >> 5) & 7], LEVELS[(c >> 9) & 7]) for c in cols])
    tmap = struct.unpack(f">{w * h}H", blob[104:104 + w * h * 2])
    tiles = blob[104 + w * h * 2:]
    im = Image.new("RGB", (w * 8, h * 8))
    px = im.load()
    for i, m in enumerate(tmap):
        pal, t = (m >> 13) & 3, m & 0x7FF
        tx, ty = i % w, i // w
        for y in range(8):
            for x in range(8):
                b = tiles[t * 32 + y * 4 + x // 2]
                ci = (b >> 4) if x % 2 == 0 else (b & 15)
                px[tx * 8 + x, ty * 8 + y] = pals[pal][ci]
    return im
