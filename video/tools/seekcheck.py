#!/usr/bin/env python3
"""seekcheck.py ROM: check that every seek point in an md-video ROM is
self-contained.

Decodes the frame packets the way the player does (DMA ops into a 64 KB VRAM
model, palette on frames with bit 0, name table A/B by bit 1), once linearly
from the first frame and once from each seek point with VRAM filled with
random garbage (tile 0 and the letterbox rows stay zero, as in the player).
Every frame shown from the seek point up to the next one must be identical
(name table cells, tile pixels and colours) to linear playback. Also checks
that no DMA op writes into the seek overlay's reserved tiles or the sprite
table, and that seek-table entries point at real frame packets in time order.
"""
import struct
import sys

import numpy as np

NT_A, NT_B, SAT = 0xC000, 0xE000, 0xF000
OSD_TILES = 64
OSD_BASE = NT_A // 32 - OSD_TILES


def main():
    rom = open(sys.argv[1], "rb").read()
    h = 0x10000
    magic, flags, nbanks, nframes, first = struct.unpack_from(">IHHII", rom, h)
    assert magic == 0x4D445632, "not an MDV2 clip"
    total = struct.unpack_from(">I", rom, h + 42)[0]
    img_top, img_h = struct.unpack_from(">HH", rom, h + 52)
    seek_at, nseek = struct.unpack_from(">IH", rom, h + 60)
    h40 = flags & 1
    pw, cols = (64, 40) if h40 else (32, 32)
    top_row, rows = img_top // 8, img_h // 8

    # frame list
    frames = []
    a = first
    while a:
        nxt, nops, fl, ticks, naud, pal = struct.unpack_from(">IHHHHI", rom, a)
        ops = [struct.unpack_from(">IHH", rom, a + 28 + 8 * i) for i in range(nops)]
        frames.append(dict(at=a, next=nxt, flags=fl, ticks=ticks, pal=pal, ops=ops))
        a = nxt
    assert len(frames) == nframes, (len(frames), nframes)
    index = {f["at"]: i for i, f in enumerate(frames)}
    t = 0
    for f in frames:
        f["t0"] = t
        t += f["ticks"]
    assert t == total, (t, total)

    seeks = [struct.unpack_from(">II", rom, seek_at + 8 * k) for k in range(nseek)]
    print(f"{len(frames)} frames, {total} ticks, {nseek} seek points, {'H40' if h40 else 'H32'}, "
          f"{'SSF ' if flags & 2 else ''}{len(rom) / 1048576:.2f} MB")
    prev_t = -1
    starts = []
    for phys, tick in seeks:
        assert phys in index, "seek entry 0x%X is not a frame packet" % phys
        i = index[phys]
        assert frames[i]["t0"] == tick, (tick, frames[i]["t0"])
        assert tick > prev_t
        assert frames[i]["flags"] & 1, "seek frame without palette"
        prev_t = tick
        starts.append(i)
    assert starts[0] == 0

    # reserved VRAM
    bad = 0
    for f in frames:
        for src, dst, words in f["ops"]:
            if not words:
                continue
            lo, hi = dst, dst + words * 2
            if lo < (OSD_BASE + OSD_TILES) * 32 and hi > OSD_BASE * 32:
                bad += 1
            if lo < SAT + 0x280 and hi > SAT:
                bad += 1
    print("ops into the overlay tiles / sprite table:", bad)

    def apply(vram, f):
        for src, dst, words in f["ops"]:
            if words:
                vram[dst:dst + words * 2] = np.frombuffer(rom[src:src + words * 2], np.uint8)

    def shown(vram, cram, f):
        nt = NT_B if f["flags"] & 2 else NT_A
        out = np.zeros((rows, cols, 64), np.uint16)
        for r in range(rows):
            base = nt + (top_row + r) * pw * 2
            ents = np.frombuffer(bytes(vram[base:base + cols * 2]), ">u2")
            for c, e in enumerate(ents):
                pal, tile = (int(e) >> 13) & 3, int(e) & 0x7FF
                px = vram[tile * 32:tile * 32 + 32]
                idx = np.stack([px >> 4, px & 15], 1).reshape(64)
                out[r, c] = np.where(idx == 0, 0xFFFF, cram[pal * 16 + idx])   # index 0 = backdrop
        return out

    def pal_of(f):
        return np.frombuffer(rom[f["pal"]:f["pal"] + 128], ">u2").astype(np.uint16)

    # linear playback
    rng = np.random.default_rng(1)
    vram = np.zeros(0x10000, np.uint8)
    cram = np.zeros(64, np.uint16)
    ref = []
    for f in frames:
        apply(vram, f)
        if f["flags"] & 1:
            cram = pal_of(f)
        ref.append(shown(vram, cram, f))

    worst = 0
    for k, s in enumerate(starts):
        end = starts[k + 1] + 3 if k + 1 < len(starts) else len(frames)
        end = min(end, len(frames))
        vram = rng.integers(0, 256, 0x10000, dtype=np.uint8)
        vram[0:32] = 0
        for nt in (NT_A, NT_B):                           # letterbox rows stay zero
            for r in list(range(0, top_row)) + list(range(top_row + rows, 32)):
                vram[nt + r * pw * 2:nt + (r + 1) * pw * 2] = 0
        cram = rng.integers(0, 0x1000, 64).astype(np.uint16)
        diffs = 0
        for i in range(s, end):
            f = frames[i]
            apply(vram, f)
            if f["flags"] & 1:
                cram = pal_of(f)
            d = int((shown(vram, cram, f) != ref[i]).any(2).sum())
            diffs += d
        worst = max(worst, diffs)
        print(f"  seek {k:2d}: frame {s:4d} at {frames[s]['t0'] / 59.9227:6.2f}s, "
              f"frames {s}-{end - 1}: {diffs} differing cells")
    print("RESULT:", "OK" if worst == 0 and bad == 0 else "FAIL")
    sys.exit(0 if worst == 0 and bad == 0 else 1)


if __name__ == "__main__":
    main()
