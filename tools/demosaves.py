#!/usr/bin/env python3
"""demosaves.py ROM DIR: append save states for the emulator build (src/fs_demo.c fs_info/fs_map).
DIR holds <game file>/<NN>.SAV[.date] as on the card under MEGA/gamedata; only the first 0x20240
bytes of each (VRAM, registers, CRAM, VSRAM: what the picker draws) are kept. A file DIR/dates.txt
can give "game/NN.SAV YYYY-MM-DD HH:MM" lines for the FAT dates (default: now)."""
import os, struct, sys, time
rom_p, d = sys.argv[1:3]
rom = bytearray(open(rom_p, "rb").read())
BASE = 0x300000
assert len(rom) <= BASE, "demo ROM reaches 0x300000"
rom += b"\0" * (BASE - len(rom))
dates = {}
if os.path.exists(os.path.join(d, "dates.txt")):
    for l in open(os.path.join(d, "dates.txt")):
        if l.strip():
            k, dt = l.rstrip("\n").rsplit(" ", 2)[0], " ".join(l.split()[-2:])
            dates[k] = time.strptime(dt, "%Y-%m-%d %H:%M")
files = []
for g in sorted(os.listdir(d)):
    if os.path.isdir(os.path.join(d, g)):
        for f in sorted(os.listdir(os.path.join(d, g))):
            if f.upper().endswith(".SAV"):
                files.append((g, f))
KEEP = 0x20240
head = b"VMSV" + struct.pack(">H", len(files)) + b"\0\0"
data_at = BASE + 8 + 128 * len(files)
data_at = (data_at + 0xFF) & ~0xFF
recs, blobs = b"", b""
for g, f in files:
    blob = open(os.path.join(d, g, f), "rb").read()[:KEEP]
    t = dates.get(g + "/" + f, time.localtime())
    fd = ((t.tm_year - 1980) << 9) | (t.tm_mon << 5) | t.tm_mday
    ft = (t.tm_hour << 11) | (t.tm_min << 5)
    path = ("/MEGA/gamedata/" + g + "/" + f).encode()
    assert len(path) < 112, path
    at = data_at + len(blobs)
    recs += path + b"\0" * (112 - len(path)) + struct.pack(">IIHH", at, len(blob), fd, ft) + b"\0" * 4
    blobs += blob + b"\0" * ((-len(blob)) % 256)
rom += head + recs
rom += b"\0" * (data_at - len(rom))
rom += blobs
assert len(rom) <= 0x400000, hex(len(rom))
rom[0x1A4:0x1A8] = struct.pack(">I", len(rom) - 1)    # header ROM end: emulators map only this far
open(rom_p, "wb").write(rom)
print(len(files), "saves, ROM", hex(len(rom)))
