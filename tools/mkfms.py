#!/usr/bin/env python3
"""mkfms.py: mdsong songs (md-music / md-chip) -> FM tracks for the Jukebox (.FMS).

  mkfms.py OUT_DIR                    the chip covers: ../md-chip/songs/<disc>_*.py, in songs.tsv order
  mkfms.py OUT_DIR song.py song2.py   these songs, in this order
  mkfms.py --tables src/fm_data.c     the player's ROM tables (pitch, kit) from assets/fm/samples.json

Writes OUT_DIR/F01.FMS, F02.FMS ... and OUT_DIR/TRACKS.TXT ("F01.FMS|Title|Artist").
Options: --append      keep the tracks already in TRACKS.TXT (PCM ones from mkmusic.py too)
         --songc DIR   the song compiler's tools/ (default ../md-chip/disc/tools)
         --inst FILE   instruments.py (default: next to the songs, else ../md-chip/disc/songs)
         --max N       at most N songs
Demo / playtest build: OUT_DIR = assets/demo_music (tools/mkdemo.py embeds it).
Real card: OUT_DIR = /Volumes/<card>/VMENU/MUSIC (with --append to keep PCM tracks).

The song is compiled by the music disk's own compiler (songc.py) into its
per-channel byte code, then interleaved here into ONE stream in the order the
player reads it: row by row, channel 1..10, each channel's next event when its
wait runs out. The player (src/fmplay.c, a port of md-music's src/sound.c)
then reads the file front to back through a 256-byte ring, so only one file is
ever open and no seeking is needed. The song plays once (no loop).

.FMS layout (big-endian):
   0  "FMS1"
   4  u16 header length (= offset of the stream)
   6  u16 rows
   8  u32 frames (60 Hz) for the whole song
  12  u8 speed[4] (frames per row, cycled), u8 nspeed, u8 dac (1: channel 6 = drums)
  18  u8 lowest, highest note (for the visualiser)
  20  u8 FM patches, u8 PSG envelopes, u16 pool bytes
  24  u32 stream bytes
  28  u16 kit id (CRC-16 of the kit's samples.json), u16 0
  32  pool: FM patches (32 bytes each: decay on, decay off, B0, B4, 7 regs x 4 slots),
      then PSG envelopes ([len, sustain, release, levels...] each)
      stream: songc byte code (opcodes in songc.py), instruments renumbered to the pool
"""
import glob
import importlib.util
import json
import math
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
CHIP = os.path.join(ROOT, "..", "md-chip")
MUSIC = os.path.join(ROOT, "music")         # the public repo keeps songc.py, mdsong.py and instruments.py here
KIT_JSON = os.environ.get("VMENU_FM_KIT") or os.path.join(ROOT, "assets", "fm", "samples.json")
POOL_MAX = 320          # src/fmplay.h FM_POOL
FM_MAX = 12
PSG_MAX = 16

OP_REST, OP_TIE, OP_INS, OP_VOL, OP_PAN, OP_JUMP, OP_VIB, OP_ARP = 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87
OP_PORTA, OP_DET, OP_LFO, OP_SLIDE, OP_LEGATO, OP_END = 0x88, 0x89, 0x8A, 0x8B, 0x8C, 0xFF
ARGS = {OP_REST: 1, OP_TIE: 1, OP_INS: 1, OP_VOL: 1, OP_PAN: 1, OP_JUMP: 2, OP_VIB: 3, OP_ARP: 1,
        OP_PORTA: 1, OP_DET: 1, OP_LFO: 1, OP_SLIDE: 1, OP_LEGATO: 2}


def load_module(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def kit_id():
    return zlib.crc32(open(KIT_JSON, "rb").read()) & 0xFFFF


def interleave(lanes, rows, dac, fm_map, psg_map):
    """The bytes each chan_row() call of src/fmplay.c reads, in the order it reads them."""
    pos = [0] * 10
    wait = [1] * 10
    out = bytearray()
    worst = 0
    for row in range(rows):
        start = len(out)
        for c in range(10):
            if wait[c] > 1:
                wait[c] -= 1
                continue
            lane = lanes[c]
            fm = c < 5 or (c == 5 and not dac)
            while True:
                b = lane[pos[c]]
                if b == OP_JUMP:                    # the song plays once: never taken inside `rows`
                    pos[c] = (lane[pos[c] + 1] << 8) | lane[pos[c] + 2]
                    continue
                if b < 0x80:
                    out += bytes(lane[pos[c]:pos[c] + 2])
                    wait[c] = lane[pos[c] + 1]
                    pos[c] += 2
                    break
                n = ARGS[b]
                arg = list(lane[pos[c] + 1:pos[c] + 1 + n])
                if b == OP_INS:
                    if c == 5 and dac:
                        arg = [0]
                    else:
                        table = fm_map if fm else psg_map
                        arg = [table.setdefault(arg[0], len(table))]
                out += bytes([b] + arg)
                pos[c] += 1 + n
                if b in (OP_REST, OP_TIE):
                    wait[c] = arg[0]
                    break
                if b == OP_LEGATO:
                    wait[c] = arg[1]
                    break
        worst = max(worst, len(out) - start)
    return out, worst


def compile_one(path, songc, inst_mod, inst, samples):
    m = load_module(path, "song_" + os.path.basename(path)[:-3].replace("-", "_"))
    s = m.song
    c = songc.compile_song(s, inst, samples)
    fm_map, psg_map = {}, {}
    stream, worst = interleave(c["lanes"], s.rows, s.dac, fm_map, psg_map)
    fm_names = list(inst_mod.FM)
    psg_names = list(inst_mod.PSG)
    pool = bytearray()
    for g, l in sorted(fm_map.items(), key=lambda kv: kv[1]):
        b = songc.fm_bytes(inst_mod.FM[fm_names[g]])
        assert len(b) == 32
        pool += bytes(b)
    for g, l in sorted(psg_map.items(), key=lambda kv: kv[1]):
        pool += bytes(songc.psg_bytes(inst_mod.PSG[psg_names[g]]))
    if len(pool) & 1:
        pool.append(0)                      # even: the cart reads whole words best
    if len(stream) & 1:
        stream.append(OP_END)               # never reached: the song ends after `rows`
    if len(fm_map) > FM_MAX or len(psg_map) > PSG_MAX or len(pool) > POOL_MAX:
        raise SystemExit("%s: %d FM patches, %d PSG envelopes, %d pool bytes (max %d, %d, %d)" % (
            path, len(fm_map), len(psg_map), len(pool), FM_MAX, PSG_MAX, POOL_MAX))
    sp = (list(s.speed) + [0, 0, 0, 0])[:4]
    hl = 32 + len(pool)
    hdr = b"FMS1" + struct.pack(">HHI4BBBBBBBHIHH", hl, s.rows, c["frames"], *sp, len(s.speed),
                                1 if s.dac else 0, max(0, c["lo"]), min(127, c["hi"]),
                                len(fm_map), len(psg_map), len(pool), len(stream), kit_id(), 0)
    assert len(hdr) == 32
    data = hdr + pool + stream
    return s, c, data, worst, len(pool)


def clean(t):
    return " ".join(str(t).replace("|", "/").split())[:60]


def chip_songs():
    """md-chip's arranged songs, in songs.tsv order (same names as build_discs.sh)."""
    out = []
    lines = open(os.path.join(CHIP, "songs.tsv"), encoding="utf-8").read().splitlines()[1:]
    for ln in lines:
        f = ln.split("\t")
        if len(f) < 2:
            continue
        stem = os.path.splitext(f[1])[0]
        name = "".join(ch for ch in stem if ch.isalnum())[:30]
        p = os.path.join(CHIP, "songs", "%s_%s.py" % (f[0], name))
        if os.path.exists(p):
            out.append(p)
        else:
            print("  (not arranged yet: %s)" % stem, file=sys.stderr)
    return out


def tables(out_c):
    kit = json.load(open(KIT_JSON))
    fm_clock = 7670453
    fnum = [round(261.6256 * 2 ** ((i / 64) / 12) * 144 * 2 ** 20 / fm_clock / 2 ** 3) for i in range(768)]
    psg = [min(65535, round(3579545 / 32 / (16.35160 * 2 ** ((i / 64) / 12)))) for i in range(768)]
    sine = [round(127 * math.sin(2 * math.pi * i / 64)) for i in range(64)]
    vis = {"kick": 8, "kick2": 14, "boom": 4, "tomlo": 70, "tomhi": 95, "snare": 120, "ghost": 112, "clap": 135,
           "rim": 150, "cowbell": 165, "zap": 180, "hat": 205, "ohat": 220, "crash": 245}
    L = ["/* Generated by tools/mkfms.py --tables from assets/fm/samples.json: do not edit. */",
         '#include "fmplay.h"', ""]
    L.append("const FmSample fm_samples[] = {")
    for s in kit["samples"]:
        frames = max(1, s["length"] * 60 // kit["rate"])
        L.append("    {%d, %d, %d, %d}, /* %s */" % (s["offset"], s["length"], max(2, min(255, 255 // frames + 1)),
                                                  vis.get(s["name"], 128), s["name"]))
    L.append("};")
    L.append("const u8 fm_sample_count = %d;" % len(kit["samples"]))
    L.append("const u16 fm_kit_id = %d;" % kit_id())
    L.append("const u16 fm_fnum[768] = {%s};" % ",".join(map(str, fnum)))
    L.append("const u16 fm_psgper[768] = {%s};" % ",".join(map(str, psg)))
    L.append("const s8 fm_sine[64] = {%s};" % ",".join(map(str, sine)))
    open(out_c, "w").write("\n".join(L) + "\n")
    print("%s: %d samples, kit %04X" % (out_c, len(kit["samples"]), kit_id()))


def main():
    a = sys.argv[1:]
    if a[:1] == ["--tables"]:
        return tables(a[1])
    opt = {"--songc": MUSIC if os.path.isdir(MUSIC) else os.path.join(CHIP, "disc", "tools"), "--inst": None, "--max": None}
    append = False
    rest = []
    i = 0
    while i < len(a):
        if a[i] in opt:
            opt[a[i]] = a[i + 1]
            i += 2
        elif a[i] == "--append":
            append = True
            i += 1
        else:
            rest.append(a[i])
            i += 1
    if not rest:
        raise SystemExit(__doc__)
    out_dir, songs = rest[0], rest[1:]
    if not songs:
        songs = chip_songs()
    if opt["--max"]:
        songs = songs[:int(opt["--max"])]
    if not songs:
        raise SystemExit("no songs")
    sys.path.insert(0, opt["--songc"])
    import songc
    inst_path = opt["--inst"]
    if not inst_path:
        here = os.path.join(os.path.dirname(os.path.abspath(songs[0])), "instruments.py")
        inst_path = here if os.path.exists(here) else os.path.join(MUSIC, "instruments.py") if os.path.isdir(MUSIC) \
            else os.path.join(CHIP, "disc", "songs", "instruments.py")
    sys.path.insert(0, os.path.dirname(os.path.abspath(inst_path)))
    inst_mod = load_module(inst_path, "instruments")
    inst = {"fm": {n: k for k, n in enumerate(inst_mod.FM)}, "psg": {n: k for k, n in enumerate(inst_mod.PSG)}}
    kit = json.load(open(KIT_JSON))
    samples = {s["name"]: k for k, s in enumerate(kit["samples"])}

    os.makedirs(out_dir, exist_ok=True)
    list_path = os.path.join(out_dir, "TRACKS.TXT")
    lines = []
    if append and os.path.exists(list_path):
        lines = [l for l in open(list_path, encoding="utf-8").read().splitlines()
                 if l.strip() and not l.upper().split("|")[0].endswith(".FMS")]
    else:
        for old in glob.glob(os.path.join(out_dir, "F[0-9][0-9].FMS")):
            os.remove(old)
    total = 0
    for k, p in enumerate(songs):
        s, c, data, worst, pool = compile_one(p, songc, inst_mod, inst, samples)
        fn = "F%02d.FMS" % (k + 1)
        open(os.path.join(out_dir, fn), "wb").write(data)
        lines.append("%s|%s|%s" % (fn, clean(s.title), clean(s.sub).title() if s.sub.isupper() else clean(s.sub)))
        total += len(data)
        print("%s %-26s %5.1fs %6d bytes (pool %3d, busiest row %3d bytes)" % (
            fn, s.title[:26], c["frames"] / 60.0, len(data), pool, worst))
    open(list_path, "w", encoding="utf-8").write("".join(l + "\n" for l in lines))
    print("%s: %d tracks, %d KB of FM songs" % (list_path, len(lines), total // 1024))


if __name__ == "__main__":
    main()
