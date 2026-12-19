#!/usr/bin/env python3
"""midi2song.py IN.mid OUT.py --title T --sub S [--patches p,p,p,p,p] [--max-sec N]: a MIDI transcription -> a
Mega Drive song (md-music songs/*.py). The notes are the transcriber's, not guessed from audio.

  grid     16th notes on the MIDI's own beats (tempo changes follow the beats; the chip plays one even tempo)
  drums    GM drum notes -> DAC kit (kick, snare, clap, toms, crash, cowbell, rim) and PSG noise (hats, ride)
  bass     the bass track (GM 32-39, else the lowest track), one note at a time
  lead     the melody: a voice/lead/sax/flute/brass track that is mostly one note at a time and high
  counter  the next melodic line, on PSG square 1
  chords   everything else, up to 3 notes a row on FM 3-5, struck where the transcription strikes them
Needs pretty_midi and numpy (python3 -m pip install pretty_midi numpy)."""
import argparse, sys
import numpy as np

NAMES = ["c", "c#", "d", "d#", "e", "f", "f#", "g", "g#", "a", "a#", "b"]
DAC = {35: "k", 36: "k", 38: "s", 40: "s", 39: "c", 37: "rm", 41: "tl", 43: "tl", 45: "tl", 47: "t", 48: "t", 50: "t",
       49: "x", 52: "x", 55: "x", 57: "x", 56: "cb", 54: "rm", 31: "rm", 75: "rm", 85: "rm", 76: "rm", 77: "rm",
       60: "t", 61: "tl", 62: "t", 63: "t", 64: "tl", 58: "rm", 27: "c", 28: "s", 29: "c", 30: "c"}
NOI = {42: "h", 44: "h", 51: "h", 59: "h", 53: "h", 46: "o", 26: "o", 69: "h", 70: "h", 82: "h", 80: "t", 81: "t", 54: "h"}
PRIO = {"s": 6, "k": 5, "c": 5, "x": 4, "t": 3, "tl": 3, "rm": 2, "cb": 2}


def n2s(n):
    return "%s%d" % (NAMES[n % 12], n // 12 - 1)


def compress(toks):
    out, i = [], 0
    while i < len(toks):
        t, j = toks[i], i + 1
        while j < len(toks) and toks[j] == (t if t == "r" else ".") and j - i < 200: j += 1
        out.append(t if j - i == 1 else "%s:%d" % (t, j - i))
        i = j
    return " ".join(out)


def lane_tokens(cells):
    toks = []
    for c in cells:
        if c is None: toks.append("r")
        else: toks.append(n2s(c[0]) if c[1] or not toks or toks[-1] == "r" else ".")
    return compress(toks)


def drum_tokens(cells):
    toks = []
    for h in cells:
        toks.append(h if h else ("." if toks and toks[-1] != "r" else "r"))
    return compress(toks)


def fit(cells, lo, hi):
    ps = [c[0] for c in cells if c]
    if not ps: return cells
    sh = 12 * int(round(((lo + hi) / 2 - np.median(ps)) / 12))
    out = []
    for c in cells:
        if not c: out.append(None); continue
        p = c[0] + sh
        while p < lo: p += 12
        while p > hi: p -= 12
        out.append((p, c[1]))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mid"); ap.add_argument("out")
    ap.add_argument("--title", required=True); ap.add_argument("--sub", default="")
    ap.add_argument("--patches", default="pbass,brass,epiano,epiano,pad")
    ap.add_argument("--max-sec", type=float, default=240)
    ap.add_argument("--bpm", type=float, default=0, help="play at this tempo (the record's) instead of the MIDI's")
    ap.add_argument("--shift", type=int, default=0, help="semitones to move every pitched note (match the record's key)")
    ap.add_argument("--lead", type=int, default=None, help="instrument index to use as the melody")
    a = ap.parse_args()
    import pretty_midi
    m = pretty_midi.PrettyMIDI(a.mid)
    for ins in m.instruments:
        if not ins.is_drum:
            for nt in ins.notes: nt.pitch = min(127, max(0, nt.pitch + a.shift))
    log = lambda *x: print(*x, file=sys.stderr)

    # grid: 4 rows a beat on the file's beats (8 if the beat is very slow)
    beats = m.get_beats()
    end = min(m.get_end_time(), a.max_sec)
    period = float(np.median(np.diff(beats)))
    sub = 4
    bpm = 60 / period
    while bpm < 80: bpm *= 2; sub *= 2
    while bpm > 190 and sub > 2: bpm /= 2; sub //= 2
    if a.bpm:                       # the record's tempo, in the same octave as the grid's
        o = a.bpm
        while o < bpm / 1.5: o *= 2
        while o > bpm * 1.5: o /= 2
        bpm = o
    beats = np.concatenate([beats, beats[-1] + period * np.arange(1, 4)])
    grid = []
    for t0, t1 in zip(beats[:-1], beats[1:]):
        grid.extend(t0 + (t1 - t0) * np.arange(sub) / sub)
    grid = np.array([g for g in grid if g < end + 0.5])
    # the first note: start a bar before it at most (MIDI files often have silent count-ins)
    first = min(n.start for i in m.instruments for n in i.notes)
    r0 = max(0, int(np.searchsorted(grid, first - 0.02)) // (4 * sub) * (4 * sub))
    grid = grid[r0:]
    n = len(grid)
    step = np.median(np.diff(grid))
    f = 900.0 / bpm
    sp, acc = [], 0.0
    for _ in range(4):
        acc += f
        sp.append(max(2, int(round(acc)) - sum(sp)))
    real = 900.0 * 4 / sum(sp)
    log("tempo %.1f -> speed %s (%.1f bpm), %d rows, %d rows/beat" % (bpm, sp, real, n, sub))

    def row(t):
        i = int(np.searchsorted(grid, t - step / 2))
        return min(max(i, 0), n)

    def cells_of(inst, prefer):
        """one note a row: (pitch, struck here)"""
        best = [None] * n
        for nt in inst.notes:
            ra, rb = row(nt.start), row(nt.end)
            if ra >= n: continue
            rb = max(rb, ra + 1)
            for r in range(ra, min(rb, n)):
                c = best[r]
                key = (r == ra, nt.pitch if prefer == "high" else -nt.pitch)
                if c is None or key > c[2]:
                    best[r] = (nt.pitch, r == ra, key)
        return [(c[0], c[1]) if c else None for c in best]

    pitched = [i for i in m.instruments if not i.is_drum and i.notes]
    stats = []
    for k, ins in enumerate(pitched):
        ps = np.array([x.pitch for x in ins.notes])
        cov = sum(min(x.end, end) - x.start for x in ins.notes if x.start < end)
        # how often notes overlap (chords) vs one at a time
        on = sorted((x.start, x.end) for x in ins.notes if x.start < end)
        poly = sum(1 for (s0, e0), (s1, _) in zip(on, on[1:]) if s1 < e0 - 0.03) / max(1, len(on))
        stats.append(dict(k=k, ins=ins, mean=float(ps.mean()), n=len(ps), cov=cov, poly=poly,
                          prog=ins.program, name=(ins.name or "").lower()))
    # bass
    bass = [s for s in stats if 32 <= s["prog"] <= 39 or "bass" in s["name"]]
    bass = max(bass, key=lambda s: s["n"]) if bass else min(stats, key=lambda s: s["mean"])
    rest = [s for s in stats if s is not bass]
    # other bass tracks double the bass: never the melody or the counter line
    isbass = lambda s: 32 <= s["prog"] <= 39 or "bass" in s["name"]
    if any(not isbass(s) for s in rest): rest = [s for s in rest if not isbass(s)]
    # lead: one note at a time, high, sung/lead-ish, and present through the song
    def lead_score(s):
        p = s["prog"]
        kind = 1.6 if (52 <= p <= 54 or p == 85 or "voc" in s["name"] or "melod" in s["name"] or "lead" in s["name"]
                       or "voice" in s["name"] or "sing" in s["name"]) else \
            1.3 if (56 <= p <= 79 or 80 <= p <= 87) else 1.0
        return kind * (1 - min(1, s["poly"] * 2)) * min(1, s["cov"] / (0.25 * end)) * (s["mean"] / 60)
    if a.lead is not None:
        lead = [s for s in stats if s["k"] == a.lead][0]
    else:
        lead = max(rest, key=lead_score) if rest else None
    rest = [s for s in rest if s is not lead]
    counter = max(rest, key=lead_score) if rest else None
    if counter and lead_score(counter) < 0.25: counter = None
    harm = [s for s in rest if s is not counter]
    if not harm and counter: harm, counter = [counter], None
    log("bass %s, lead %s, counter %s, harmony %d tracks" % (
        pretty_midi.program_to_instrument_name(bass["prog"]),
        pretty_midi.program_to_instrument_name(lead["prog"]) if lead else "-",
        pretty_midi.program_to_instrument_name(counter["prog"]) if counter else "-", len(harm)))

    bl = fit(cells_of(bass["ins"], "low"), 28, 55)
    ll = fit(cells_of(lead["ins"], "high"), 60, 86) if lead else [None] * n
    cl = fit(cells_of(counter["ins"], "high"), 60, 84) if counter else [None] * n

    # chords: notes sounding in the harmony tracks, up to 3, mid range, held voices
    sounding = [dict() for _ in range(n)]
    for s in harm:
        for nt in s["ins"].notes:
            ra, rb = row(nt.start), max(row(nt.end), row(nt.start) + 1)
            for r in range(ra, min(rb, n)):
                p = nt.pitch
                while p < 52: p += 12
                while p > 76: p -= 12
                sounding[r][p] = sounding[r].get(p, False) or r == ra
    vo = [[None] * n for _ in range(3)]
    prev = None
    for r in range(n):
        if not sounding[r]:
            prev = None; continue
        ps = sorted(sounding[r])
        lp = ll[r][0] % 12 if ll[r] else None
        # distinct pitch classes, the lead's own note left out when there is enough else
        pick = []
        for p in sorted(ps, key=lambda p: (not sounding[r][p], abs(p - 64))):
            if any(p % 12 == q % 12 for q in pick): continue
            if lp is not None and p % 12 == lp and len(ps) > 2: continue
            pick.append(p)
            if len(pick) == 3: break
        pick.sort()
        struck = any(sounding[r][p] for p in pick) or prev != pick
        for i, p in enumerate(pick):
            vo[i][r] = (p, struck)
        prev = pick

    # drums
    dac, noi = [None] * n, [None] * n
    for ins in m.instruments:
        if not ins.is_drum: continue
        for nt in ins.notes:
            r = row(nt.start)
            if r >= n: continue
            d = DAC.get(nt.pitch)
            if d:
                cur = dac[r]
                if cur is None or PRIO[d] > PRIO[cur] or (cur == "s" and d == "k" and (r % (4 * sub)) in (0, 2 * sub)):
                    dac[r] = d
            h = NOI.get(nt.pitch)
            if h and noi[r] != "o": noi[r] = h
    log("drums: %d dac hits, %d hats" % (sum(1 for d in dac if d), sum(1 for h in noi if h)))

    P = a.patches.split(",")
    lanes = {
        "fm1": "@%s v14 " % P[0] + lane_tokens(bl),
        "fm2": "@%s v15 vib=6,5,12 " % P[1] + lane_tokens(ll),
        "fm3": "@%s v9 pan=L " % P[2] + lane_tokens(vo[0]),
        "fm4": "@%s v9 pan=R " % P[3] + lane_tokens(vo[1]),
        "fm5": "@%s v8 " % P[4] + lane_tokens(vo[2]),
        "dac": drum_tokens(dac),
        "sq1": "@p_pluck v8 " + lane_tokens(cl),
        "noi": "v8 " + drum_tokens(noi),
    }
    with open(a.out, "w") as fo:
        fo.write('"""%s - from a MIDI transcription (%s) by md-chip/midi2song.py. Tempo %.1f BPM, %d rows."""\n'
                 % (a.title, a.mid.split("/")[-1], real, n))
        fo.write("from mdsong import Song\n\n")
        fo.write("song = Song(%r, %r, speed=%r, dac=True)\n" % (a.title, a.sub, tuple(sp)))
        fo.write("song.add(%d,\n" % n)
        for k, v in lanes.items():
            fo.write("    %s=%r,\n" % (k, v))
        fo.write(")\n")
    # where the song starts in the MIDI (for comparisons)
    log("starts %.2f s" % grid[0])
    np.save(a.out + ".grid.npy", grid)


if __name__ == "__main__":
    main()
