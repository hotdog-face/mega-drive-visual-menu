"""Song-writing DSL for the music disk. Song files in songs/ import this.

A song is a list of sections. A section gives each lane (channel) a phrase
string in tracker style: one token per row (a row is a 16th note unless the
song says otherwise), whitespace between tokens, '|' bar lines ignored.

Lanes:  fm1 fm2 fm3 fm4 fm5   FM channels 1-5
        fm6 / dac             FM channel 6, or the DAC sample channel when the
                              song is made with dac=True
        sq1 sq2 sq3           PSG square channels
        noi                   PSG noise channel

Row tokens (each takes one row, or N rows with a :N suffix):
    c4  f#3  bb5  C-4        note (octave 4 holds middle C)
    ~e4                      legato: change pitch without re-attacking
    .                        hold the previous note / rest one more row
    r                        key off (rest)
    k s h ...                drum names on the dac and noi lanes (see KIT_*)
Command tokens (take no time, apply from the next note on):
    @name                    instrument (FM patch or PSG envelope)
    v0..v15                  channel volume
    pan=L|R|C                stereo (FM / DAC)
    vib=depth,speed[,delay]  vibrato (depth in 1/64 semitone)
    arp=x,y | arp=0          fast chord arpeggio (semitones)
    porta=n | porta=0        glide between notes, n/16 semitone per frame
    det=n                    fine detune, 1/64 semitone
    slide=n                  pitch sweep per frame after each note, n/16 semitone
    lfo=0..8                 YM2612 global LFO (0 = off)
"""
import re

LANES = ["fm1", "fm2", "fm3", "fm4", "fm5", "fm6", "sq1", "sq2", "sq3", "noi"]
NOTE_RE = re.compile(r"^(~?)([a-gA-G])([#b]?)-?(\d)(?::(\d+))?$")
SEMI = {"c": 0, "d": 2, "e": 4, "f": 5, "g": 7, "a": 9, "b": 11}

# DAC kit aliases -> sample names in tools/mksamples.py
KIT_DAC = {"k": "kick", "s": "snare", "c": "clap", "h": "hat", "o": "ohat", "x": "crash",
           "t": "tomhi", "tl": "tomlo", "cb": "cowbell", "rm": "rim", "b": "boom",
           "g": "ghost", "z": "zap", "k2": "kick2"}
# Noise kit: name -> (noise mode, PSG envelope). Mode bit 2 = white noise, bits 0-1 = rate.
KIT_NOISE = {"h": (4, "n_hat"), "o": (4, "n_ohat"), "s": (5, "n_snare"), "k": (6, "n_kick"),
             "x": (4, "n_crash"), "t": (4, "n_tick"), "p": (5, "n_snare_soft"), "w": (6, "n_sweep")}


def note_num(name, octave, acc):
    n = SEMI[name.lower()] + int(octave) * 12
    if acc == "#":
        n += 1
    elif acc == "b":
        n -= 1
    return n


class SongError(Exception):
    pass


class Song:
    def __init__(self, title, sub, speed=(7,), dac=True, desc=""):
        self.title = title
        self.sub = sub
        self.desc = desc
        self.speed = list(speed) if isinstance(speed, (list, tuple)) else [speed]
        self.dac = dac
        self.rows = 0
        self.loop_row = 0
        self.tokens = {l: [] for l in LANES}     # (row, token)

    def add(self, rows, **parts):
        """Append a section `rows` long. Lanes left out rest for the section."""
        for k in parts:
            lk = "fm6" if k == "dac" else k
            if lk not in LANES:
                raise SongError("%s: unknown lane %r" % (self.title, k))
        for lane in LANES:
            src = parts.get(lane, parts.get("dac") if lane == "fm6" else None)
            toks = tokenize(src) if src else ["r:%d" % rows]
            n = 0
            for t in toks:
                self.tokens[lane].append((self.rows + n, t))
                n += token_rows(t)
            if n != rows:
                raise SongError("%s: section at row %d, lane %s has %d rows, expected %d"
                                % (self.title, self.rows, lane, n, rows))
        self.rows += rows

    def loop(self):
        """The song loops back here when it reaches the end."""
        self.loop_row = self.rows


def tokenize(s):
    if isinstance(s, (list, tuple)):
        s = " ".join(s)
    return [t for t in s.replace("|", " ").split() if t]


def token_rows(t):
    if is_command(t):
        return 0
    m = re.match(r"^(.*?)(?::(\d+))?$", t)
    return int(m.group(2)) if m.group(2) else 1


def is_command(t):
    return t.startswith("@") or "=" in t or re.match(r"^v\d+$", t) is not None


# ---------- helpers for writing phrases ----------

def rep(s, n):
    return " ".join([s] * n)


def transpose(s, semis):
    """Shift every note in a phrase string by `semis` semitones."""
    out = []
    for t in tokenize(s):
        m = NOTE_RE.match(t)
        if not m:
            out.append(t)
            continue
        n = note_num(m.group(2), m.group(4), m.group(3)) + semis
        out.append("%s%s%d%s" % (m.group(1), NAMES[n % 12], n // 12,
                                 ":" + m.group(5) if m.group(5) else ""))
    return " ".join(out)


NAMES = ["c", "c#", "d", "d#", "e", "f", "f#", "g", "g#", "a", "a#", "b"]


def n2s(n, dur=1):
    return "%s%d%s" % (NAMES[n % 12], n // 12, ":%d" % dur if dur > 1 else "")


def s2n(s):
    m = NOTE_RE.match(s)
    return note_num(m.group(2), m.group(4), m.group(3))


def arp_line(chords, pattern, rows_per_chord, octave_shift=0):
    """Broken-chord line: for each chord (list of note names) play `pattern`
    (indexes into the chord, 'r' or '.') cycled over rows_per_chord rows."""
    out = []
    pt = tokenize(pattern)
    for ch in chords:
        notes = [s2n(x) + 12 * octave_shift for x in ch]
        for i in range(rows_per_chord):
            p = pt[i % len(pt)]
            if p in ("r", "."):
                out.append(p)
            else:
                k = int(p)
                out.append(n2s(notes[k % len(notes)] + 12 * (k // len(notes))))
    return " ".join(out)


def voice(chords, i, rhythm):
    """Voice `i` (0 = lowest) of each chord, played to `rhythm`.

    chords: list of chords, each a list of note names ("g4 b4 d5" also accepted)
    rhythm: one rhythm string per chord or a single string reused for all;
            tokens: x = strike the note, . = hold, r = rest, ~ = slide (legato)
    """
    out = []
    rhythms = rhythm if isinstance(rhythm, (list, tuple)) else [rhythm] * len(chords)
    for ch, rh in zip(chords, rhythms):
        notes = ch.split() if isinstance(ch, str) else ch
        n = notes[min(i, len(notes) - 1)]
        for t in tokenize(rh):
            out.append(n if t == "x" else ("~" + n if t == "~" else t))
    return " ".join(out)


def bars(*parts):
    """Join phrase strings."""
    return " ".join(p for p in parts if p)


def harmonize(s, steps, key="c", mode=(0, 2, 4, 5, 7, 9, 11)):
    """Move every note `steps` scale degrees, e.g. -2 = a diatonic third below."""
    root = SEMI[key[0].lower()] + (1 if key[1:] == "#" else -1 if key[1:] == "b" else 0)
    out = []
    for t in tokenize(s):
        m = NOTE_RE.match(t)
        if not m:
            out.append(t)
            continue
        rel = note_num(m.group(2), m.group(4), m.group(3)) - root
        d = max(i for i in range(7) if mode[i] <= rel % 12)
        diff = rel % 12 - mode[d]
        o, dd = divmod(rel // 12 * 7 + d + steps, 7)
        nn = root + 12 * o + mode[dd] + diff
        out.append("%s%s%d%s" % (m.group(1), NAMES[nn % 12], nn // 12, ":" + m.group(5) if m.group(5) else ""))
    return " ".join(out)
