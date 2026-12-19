#!/usr/bin/env python3
"""Song compiler: songs/*.py (see tools/mdsong.py) -> src/songs_data.c + build/songs.json

Usage: songc.py SONGDIR OUT_C OUT_JSON SAMPLES_JSON

Per-channel byte code (read by src/sound.c):
  00-7F n d   note n (C0 = 0, middle C = 48), lasts d rows
  80 d        key off, wait d rows          81 d       wait d rows (hold)
  82 i        instrument                    83 v       volume 0-15
  84 p        pan (C0 both, 80 left, 40 right)
  85 hh ll    jump to byte offset (song loop)
  86 d s w    vibrato depth, speed, delay   87 xy      arpeggio (0 = off)
  88 s        portamento speed (0 = off)    89 d       detune (signed)
  8A v        YM2612 LFO register value     8B s       pitch slide (signed)
  8C n d      legato note                   FF         end
"""
import glob
import importlib.util
import json
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mdsong  # noqa: E402
from mdsong import LANES, NOTE_RE, KIT_DAC, KIT_NOISE, note_num, SongError  # noqa: E402

OP = dict(rest=0x80, tie=0x81, ins=0x82, vol=0x83, pan=0x84, jump=0x85, vib=0x86, arp=0x87,
          porta=0x88, det=0x89, lfo=0x8A, slide=0x8B, legato=0x8C, end=0xFF)
PAN = {"L": 0x80, "R": 0x40, "C": 0xC0}


def load_module(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


# ---------------- instruments ----------------

def fm_bytes(p):
    alg, ops = p["alg"], p["ops"]
    slot_order = [0, 2, 1, 3]     # register slots +0,+4,+8,+12 hold op1, op3, op2, op4
    regs = [p["fb"] << 3 | alg, (p["ams"] << 4) | p["fms"]]

    def dt(v):
        return v if v >= 0 else 4 - v
    for key in ("dtmul", "tl", "ksar", "amd1r", "d2r", "slrr", "ssg"):
        for s in range(4):
            o = ops[slot_order[s]]
            v = {"dtmul": dt(o["dt"]) << 4 | o["mul"], "tl": o["tl"], "ksar": o["ks"] << 6 | o["ar"],
                 "amd1r": o["am"] << 7 | o["d1r"], "d2r": o["d2r"], "slrr": o["sl"] << 4 | o["rr"],
                 "ssg": o["ssg"]}[key]
            regs.append(v)
    return list(p["viz"]) + regs


def psg_bytes(p):
    v = p["vols"]
    sus = 0xFF if p["sustain"] is None else p["sustain"]
    rel = 0xFF if p["release"] is None else p["release"]
    return [len(v), sus, rel] + v


# ---------------- song compilation ----------------

class Lane:
    def __init__(self, name, kind):
        self.name = name
        self.kind = kind            # fm, dac, psg, noise
        self.events = []            # [row, cmds(list of bytes lists), op, args, dur]


def parse_lane(song, lane, kind, inst, samples):
    """Turn the lane's tokens into timed events."""
    events = []
    pending = []
    row = 0
    cur_noise_env = None
    for (r, t) in song.tokens[lane]:
        assert r == row, (song.title, lane, r, row)
        base, dur = t, 1
        m = re.match(r"^(.*?):(\d+)$", t)
        if m and not mdsong.is_command(t):
            base, dur = m.group(1), int(m.group(2))
        if mdsong.is_command(t):
            pending.append(command(song, lane, kind, t, inst))
            continue
        ev = None
        if base == ".":
            if events and not pending:
                events[-1][4] += dur
            else:
                ev = [row, pending, "tie", [], dur]
        elif base == "r":
            if events and events[-1][2] == "rest" and not pending:
                events[-1][4] += dur
            else:
                ev = [row, pending, "rest", [], dur]
        elif kind == "dac":
            name = KIT_DAC.get(base, base)
            if name not in samples:
                raise SongError("%s %s row %d: unknown sample %r" % (song.title, lane, row, base))
            ev = [row, pending, "note", [samples[name]], dur]
        elif kind == "noise":
            if base not in KIT_NOISE:
                raise SongError("%s %s row %d: unknown noise drum %r" % (song.title, lane, row, base))
            mode, envname = KIT_NOISE[base]
            if envname != cur_noise_env:
                pending = pending + [[OP["ins"], inst["psg"][envname]]]
                cur_noise_env = envname
            ev = [row, pending, "note", [mode], dur]
        else:
            m = NOTE_RE.match(base + "")
            if not m:
                raise SongError("%s %s row %d: bad token %r" % (song.title, lane, row, t))
            n = note_num(m.group(2), m.group(4), m.group(3))
            if not 0 <= n < 0x80:
                raise SongError("%s %s: note out of range %r" % (song.title, lane, t))
            ev = [row, pending, "legato" if m.group(1) else "note", [n], dur]
        if ev:
            events.append(ev)
            pending = []
        row += dur
    if pending:
        events.append([row, pending, "tie", [], 0])
    return events, row


def command(song, lane, kind, t, inst):
    if t.startswith("@"):
        name = t[1:]
        table = inst["fm"] if kind == "fm" else inst["psg"]
        if name not in table:
            raise SongError("%s %s: unknown instrument %r for a %s lane" % (song.title, lane, name, kind))
        return [OP["ins"], table[name]]
    m = re.match(r"^v(\d+)$", t)
    if m:
        return [OP["vol"], min(15, int(m.group(1)))]
    k, v = t.split("=", 1)
    a = [x for x in v.split(",")]
    if k == "pan":
        return [OP["pan"], PAN[v.upper()]]
    if k == "vib":
        a = [int(x) for x in a] + [0] * (3 - len(a))
        return [OP["vib"], a[0], a[1], a[2]]
    if k == "arp":
        if v == "0":
            return [OP["arp"], 0]
        return [OP["arp"], (int(a[0]) << 4) | int(a[1] if len(a) > 1 else 0)]
    if k == "porta":
        return [OP["porta"], int(v)]
    if k == "det":
        return [OP["det"], int(v) & 0xFF]
    if k == "slide":
        return [OP["slide"], int(v) & 0xFF]
    if k == "lfo":
        n = int(v)
        return [OP["lfo"], 0 if n == 0 else 0x08 | (n - 1)]
    raise SongError("%s %s: unknown command %r" % (song.title, lane, t))


def split_at(events, row):
    """Make sure an event starts exactly at `row`; return its index."""
    for i, e in enumerate(events):
        if e[0] == row:
            return i
        if e[0] < row < e[0] + e[4]:
            first = row - e[0]
            new = [row, [], "tie", [], e[4] - first]
            e[4] = first
            events.insert(i + 1, new)
            return i + 1
    events.append([row, [], "tie", [], 0])
    return len(events) - 1


def emit(events, loop_idx, kind):
    out = []
    loop_off = None
    state = {}

    for i, (row, cmds, op, args, dur) in enumerate(events):
        if i == loop_idx:
            # restore every setting at the loop point, so a jump back lands in
            # the same state as the first time through
            restore = []
            for key in sorted(state):
                c = state[key]
                if not any(cc[0] == c[0] for cc in cmds):
                    restore.append(c)
            loop_off = len(out)
            for c in restore:
                out += c
        for c in cmds:
            out += c
            state[c[0] if c[0] != OP["ins"] else OP["ins"]] = c
        if dur == 0:
            continue
        first = True
        while dur > 0:
            d = min(dur, 255)
            if first:
                if op == "note":
                    out += [args[0], d]
                elif op == "legato":
                    out += [OP["legato"], args[0], d]
                elif op == "rest":
                    out += [OP["rest"], d]
                else:
                    out += [OP["tie"], d]
            else:
                out += [OP["tie"], d]
            first = False
            dur -= d
    if loop_off is None:
        loop_off = len(out)
    out += [OP["jump"], loop_off >> 8, loop_off & 0xFF]
    return out


def compile_song(song, inst, samples):
    lanes = []
    lo, hi = 127, 0
    for li, lane in enumerate(LANES):
        if lane == "fm6" and song.dac:
            kind = "dac"
        elif lane.startswith("fm"):
            kind = "fm"
        elif lane == "noi":
            kind = "noise"
        else:
            kind = "psg"
        events, rows = parse_lane(song, lane, kind, inst, samples)
        if rows != song.rows:
            raise SongError("%s: lane %s is %d rows, song is %d" % (song.title, lane, rows, song.rows))
        if kind in ("fm", "psg"):
            for e in events:
                if e[2] in ("note", "legato"):
                    lo = min(lo, e[3][0])
                    hi = max(hi, e[3][0])
        idx = split_at(events, song.loop_row) if song.loop_row else 0
        lanes.append(emit(events, idx, kind))
    sp = song.speed
    frames = sum(sp[r % len(sp)] for r in range(song.rows))
    loop_frames = sum(sp[r % len(sp)] for r in range(song.loop_row))
    return dict(lanes=lanes, frames=frames, loop_frames=loop_frames, lo=lo, hi=hi)


# ---------------- tables ----------------

def tables():
    fm_clock = 7670453
    fnum = []
    for i in range(768):
        f = 261.6256 * 2 ** ((i / 64) / 12)       # C4 at block 4
        fnum.append(round(f * 144 * 2 ** 20 / fm_clock / 2 ** (4 - 1)))
    psg = []
    for i in range(768):
        f = 16.35160 * 2 ** ((i / 64) / 12)       # C0
        psg.append(min(65535, round(3579545 / 32 / f)))
    sine = [round(127 * math.sin(2 * math.pi * i / 64)) for i in range(64)]
    return fnum, psg, sine


def cstr(s):
    return '"%s"' % s.replace("\\", "\\\\").replace('"', '\\"')


def main(songdir, out_c, out_json, samples_json):
    sys.path.insert(0, songdir)
    instm = load_module(os.path.join(songdir, "instruments.py"), "instruments")
    fm_names = list(instm.FM)
    psg_names = list(instm.PSG)
    inst = {"fm": {n: i for i, n in enumerate(fm_names)}, "psg": {n: i for i, n in enumerate(psg_names)}}
    sj = json.load(open(samples_json))
    samples = {s["name"]: i for i, s in enumerate(sj["samples"])}

    files = sorted(glob.glob(os.path.join(songdir, "[0-9]*.py")))
    songs = []
    for f in files:
        m = load_module(f, os.path.basename(f)[:-3])
        s = m.song
        c = compile_song(s, inst, samples)
        songs.append((s, c, os.path.basename(f)[:-3]))

    L = ['/* Generated by tools/songc.py from songs/: do not edit. */', '#include "sound.h"', '']
    L.append("const FmPatch fm_patches[] = {")
    for n in fm_names:
        b = fm_bytes(instm.FM[n])
        L.append("    {%d, %d, {%s}}, /* %s */" % (b[0], b[1], ",".join(str(x) for x in b[2:]), n))
    L.append("};")
    for i, n in enumerate(psg_names):
        L.append("static const u8 env_%d[] = {%s}; /* %s */" % (i, ",".join(str(x) for x in psg_bytes(instm.PSG[n])), n))
    L.append("const u8 *const psg_envs[] = {%s};" % ",".join("env_%d" % i for i in range(len(psg_names))))
    L.append("const SampleInfo sample_info[] = {")
    for s in sj["samples"]:
        frames = max(1, s["length"] * 60 // sj["rate"])
        L.append("    {%d, %d, %d}, /* %s */" % (s["offset"], s["length"], max(2, min(255, 255 // frames + 1)), s["name"]))
    L.append("};")
    L.append("const u8 sample_count = %d;" % len(sj["samples"]))
    vis = {"kick": 8, "kick2": 14, "boom": 4, "tomlo": 70, "tomhi": 95, "snare": 120, "ghost": 112, "clap": 135,
           "rim": 150, "cowbell": 165, "zap": 180, "hat": 205, "ohat": 220, "crash": 245}
    L.append("const u8 sample_vispos[] = {%s};" % ",".join(str(vis.get(s["name"], 128)) for s in sj["samples"]))
    fnum, psg, sine = tables()
    L.append("const u16 fm_fnum[768] = {%s};" % ",".join(map(str, fnum)))
    L.append("const u16 psg_period[768] = {%s};" % ",".join(map(str, psg)))
    L.append("const s8 sine64[64] = {%s};" % ",".join(map(str, sine)))
    meta = []
    total = 0
    for si, (s, c, fname) in enumerate(songs):
        for li, data in enumerate(c["lanes"]):
            L.append("static const u8 s%d_l%d[] = {%s};" % (si, li, ",".join(str(x) for x in data)))
            total += len(data)
        sp = (s.speed + [0, 0, 0, 0])[:4]
        L.append("static const Song song_%d = {%s, %s, {%s}, %d, %d, %d, %d, %d, %d, %d, %d, {%s}};" % (
            si, cstr(s.title), cstr(s.sub), ",".join(map(str, sp)), len(s.speed), 1 if s.dac else 0,
            c["lo"], c["hi"], s.rows, s.loop_row, c["frames"], c["loop_frames"],
            ",".join("s%d_l%d" % (si, li) for li in range(len(LANES)))))
        meta.append(dict(file=fname, title=s.title, sub=s.sub, desc=s.desc, frames=c["frames"],
                         loop_frames=c["loop_frames"], rows=s.rows, loop_row=s.loop_row,
                         speed=s.speed, dac=s.dac, seconds=round(c["frames"] / 60.0, 1)))
    L.append("const Song *const songs[] = {%s};" % ",".join("&song_%d" % i for i in range(len(songs))))
    L.append("const u8 song_count = %d;" % len(songs))
    open(out_c, "w").write("\n".join(L) + "\n")
    json.dump(meta, open(out_json, "w"), indent=1)
    for m in meta:
        print("song %-22s %5.1fs  %d rows (loop at %d)  speed %s" % (
            m["title"], m["seconds"], m["rows"], m["loop_row"], m["speed"]))
    print("song data: %d bytes" % total)


if __name__ == "__main__":
    try:
        main(*sys.argv[1:5])
    except SongError as e:
        print("song error:", e)
        sys.exit(1)
