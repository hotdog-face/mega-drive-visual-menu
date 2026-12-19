"""Instrument bank shared by all songs.

FM patches: fm(name, alg, fb, [op1, op2, op3, op4], ams, fms, viz)
  ops are in the YM2612's logical operator order (op1 has the feedback;
  which ops are carriers depends on the algorithm):
    alg 0: 1>2>3>4            alg 4: 1>2 + 3>4
    alg 1: (1+2)>3>4          alg 5: 1>(2,3,4)
    alg 2: (1 + 2>3)>4        alg 6: 1>2 + 3 + 4
    alg 3: (1>2 + 3)>4        alg 7: 1 + 2 + 3 + 4
  op(): mul 0-15 (0 = x0.5), dt -3..3, tl 0-127 (0 = loudest), ar 0-31,
        d1r 0-31, sl 0-15, d2r 0-31, rr 0-15, ks 0-3, am 0/1
  Carrier TLs are the levels at full channel volume (v15); the driver adds
  attenuation for lower volumes.
  viz = (decay per frame while held, after release) for the level meters.

PSG envelopes: psg(name, [volumes 0-15 per frame], sustain=index, release=index)
  While the note is held the envelope stops at `sustain`; on key-off it jumps
  to `release` and plays to the end.
"""

FM = {}
PSG = {}


def op(mul=1, dt=0, tl=0, ar=31, d1r=0, sl=0, d2r=0, rr=8, ks=0, am=0, ssg=0):
    return dict(mul=mul, dt=dt, tl=tl, ar=ar, d1r=d1r, sl=sl, d2r=d2r, rr=rr, ks=ks, am=am, ssg=ssg)


def fm(name, alg, fb, ops, ams=0, fms=0, viz=(3, 12)):
    FM[name] = dict(alg=alg, fb=fb, ops=ops, ams=ams, fms=fms, viz=viz)


def psg(name, vols, sustain=None, release=None):
    PSG[name] = dict(vols=vols, sustain=sustain, release=release)


def ramp(a, b, n):
    return [round(a + (b - a) * i / (n - 1)) for i in range(n)]


# ---------------- basses ----------------
# Funk slap: a bright high-ratio "pop" operator over a fed-back body.
fm("slap", 3, 6, [
    op(mul=1, tl=27, ar=31, d1r=12, sl=4, d2r=5, rr=9),
    op(mul=2, tl=33, ar=31, d1r=14, sl=5, d2r=6, rr=9),
    op(mul=9, tl=31, ar=31, d1r=22, sl=15, d2r=0, rr=15),
    op(mul=1, tl=2, ar=31, d1r=5, sl=3, d2r=4, rr=10, ks=1),
], viz=(6, 20))

# Round electric bass with a little growl.
fm("fbass", 0, 4, [
    op(mul=1, tl=38, ar=31, d1r=6, sl=3, d2r=2, rr=8),
    op(mul=1, tl=34, ar=31, d1r=8, sl=4, d2r=2, rr=8),
    op(mul=1, tl=30, ar=31, d1r=6, sl=3, d2r=2, rr=8),
    op(mul=1, tl=0, ar=31, d1r=3, sl=1, d2r=1, rr=9, ks=1),
], viz=(2, 18))

# Punchy chip-style bass: fast filter-like decay of the modulator.
fm("pbass", 4, 5, [
    op(mul=1, tl=22, ar=31, d1r=10, sl=6, d2r=4, rr=10),
    op(mul=1, tl=2, ar=31, d1r=4, sl=2, d2r=3, rr=11),
    op(mul=2, tl=34, ar=31, d1r=12, sl=8, d2r=4, rr=10),
    op(mul=1, dt=1, tl=8, ar=31, d1r=4, sl=2, d2r=3, rr=11),
], viz=(4, 22))

# Sub bass: near-sine, a touch of 2nd harmonic.
fm("sub", 0, 0, [
    op(mul=1, tl=127, rr=15),
    op(mul=1, tl=127, rr=15),
    op(mul=2, tl=48, ar=31, d1r=4, sl=4, rr=8),
    op(mul=1, tl=0, ar=31, d1r=1, sl=1, d2r=0, rr=8),
], viz=(1, 16))

# Reese: two fed-back saw pairs detuned against each other, slow LFO wobble.
fm("reese", 4, 6, [
    op(mul=1, tl=22, ar=31, d1r=0, sl=0, rr=7),
    op(mul=1, dt=2, tl=6, ar=31, d1r=1, sl=1, rr=7),
    op(mul=1, tl=24, ar=31, d1r=0, sl=0, rr=7),
    op(mul=1, dt=-2, tl=6, ar=31, d1r=1, sl=1, rr=7),
], ams=0, fms=2, viz=(1, 14))

# ---------------- keys / plucks ----------------
fm("clav", 4, 4, [
    op(mul=3, tl=29, ar=31, d1r=14, sl=8, d2r=6, rr=11),
    op(mul=1, tl=4, ar=31, d1r=10, sl=6, d2r=8, rr=12),
    op(mul=6, tl=36, ar=31, d1r=16, sl=10, d2r=6, rr=11),
    op(mul=2, tl=10, ar=31, d1r=12, sl=8, d2r=8, rr=12),
], viz=(10, 26))

# Tine electric piano: a x14 "tine" modulator that dies fast over a soft body.
fm("epiano", 4, 0, [
    op(mul=14, tl=42, ar=31, d1r=16, sl=15, d2r=0, rr=10, ks=2),
    op(mul=1, tl=6, ar=31, d1r=4, sl=3, d2r=3, rr=6, ks=1),
    op(mul=1, tl=38, ar=31, d1r=6, sl=4, d2r=2, rr=7),
    op(mul=1, dt=1, tl=6, ar=31, d1r=3, sl=2, d2r=2, rr=6, ks=1),
], ams=1, fms=0, viz=(3, 9))

fm("pluck", 4, 3, [
    op(mul=2, tl=32, ar=31, d1r=12, sl=15, rr=10),
    op(mul=1, tl=2, ar=31, d1r=8, sl=7, d2r=6, rr=10),
    op(mul=4, tl=42, ar=31, d1r=14, sl=15, rr=10),
    op(mul=2, tl=10, ar=31, d1r=9, sl=8, d2r=7, rr=10),
], viz=(9, 22))

# Glassy bell: inharmonic-ish ratios, long ring.
fm("bell", 4, 0, [
    op(mul=7, tl=36, ar=31, d1r=8, sl=6, d2r=4, rr=6, ks=1),
    op(mul=2, tl=6, ar=31, d1r=5, sl=4, d2r=3, rr=5, ks=1),
    op(mul=3, tl=46, ar=31, d1r=6, sl=5, d2r=3, rr=6),
    op(mul=4, tl=16, ar=31, d1r=7, sl=6, d2r=5, rr=5),
], viz=(3, 6))

fm("marimba", 4, 0, [
    op(mul=4, tl=40, ar=31, d1r=18, sl=15, rr=12),
    op(mul=1, tl=4, ar=31, d1r=9, sl=9, d2r=8, rr=9, ks=2),
    op(mul=10, tl=56, ar=31, d1r=20, sl=15, rr=12),
    op(mul=1, tl=14, ar=31, d1r=10, sl=10, d2r=9, rr=9),
], viz=(10, 18))

# ---------------- brass / leads ----------------
# Section brass: modulators swell in a little slower than the carriers.
fm("brass", 4, 5, [
    op(mul=1, tl=25, ar=17, d1r=4, sl=2, d2r=0, rr=7),
    op(mul=1, dt=1, tl=2, ar=22, d1r=3, sl=1, d2r=0, rr=7),
    op(mul=1, tl=29, ar=17, d1r=4, sl=2, d2r=0, rr=7),
    op(mul=1, dt=-1, tl=4, ar=22, d1r=3, sl=1, d2r=0, rr=7),
], fms=1, viz=(1, 14))

fm("stab", 4, 6, [
    op(mul=1, tl=22, ar=28, d1r=9, sl=5, d2r=6, rr=9),
    op(mul=1, dt=1, tl=2, ar=30, d1r=6, sl=3, d2r=6, rr=10),
    op(mul=1, tl=26, ar=28, d1r=9, sl=5, d2r=6, rr=9),
    op(mul=1, dt=-1, tl=4, ar=30, d1r=6, sl=3, d2r=6, rr=10),
], viz=(8, 22))

# Fat fed-back saw lead.
fm("saw", 4, 7, [
    op(mul=1, tl=19, ar=31, d1r=0, sl=0, rr=7),
    op(mul=1, tl=2, ar=31, d1r=2, sl=1, d2r=0, rr=7),
    op(mul=2, tl=36, ar=31, d1r=0, sl=0, rr=7),
    op(mul=1, dt=2, tl=10, ar=31, d1r=2, sl=1, d2r=0, rr=7),
], fms=2, viz=(1, 16))

# Hollow square-ish lead (odd harmonics via x2 modulator ratio).
fm("hollow", 4, 2, [
    op(mul=2, tl=30, ar=31, d1r=2, sl=1, rr=7),
    op(mul=1, tl=2, ar=28, d1r=2, sl=1, d2r=0, rr=7),
    op(mul=3, tl=44, ar=31, d1r=2, sl=1, rr=7),
    op(mul=1, dt=1, tl=12, ar=28, d1r=2, sl=1, d2r=0, rr=7),
], fms=2, viz=(1, 14))

# Soft flute-like sine lead for the slow piece.
fm("flute", 4, 0, [
    op(mul=1, tl=52, ar=20, d1r=0, sl=0, rr=6),
    op(mul=1, tl=2, ar=19, d1r=1, sl=1, d2r=0, rr=6),
    op(mul=3, tl=70, ar=22, sl=0, rr=6),
    op(mul=2, tl=34, ar=19, d1r=1, sl=1, d2r=0, rr=6),
], fms=3, ams=0, viz=(1, 10))

# ---------------- pads ----------------
fm("pad", 4, 3, [
    op(mul=1, tl=34, ar=12, d1r=0, sl=0, rr=4),
    op(mul=1, dt=2, tl=8, ar=10, d1r=1, sl=2, d2r=0, rr=4),
    op(mul=2, tl=42, ar=12, d1r=0, sl=0, rr=4),
    op(mul=1, dt=-2, tl=8, ar=10, d1r=1, sl=2, d2r=0, rr=4),
], ams=1, fms=3, viz=(1, 4))

fm("strings", 5, 4, [
    op(mul=1, tl=31, ar=13, d1r=0, sl=0, rr=5),
    op(mul=1, dt=3, tl=10, ar=12, d1r=1, sl=1, rr=5),
    op(mul=2, dt=-3, tl=18, ar=12, d1r=1, sl=1, rr=5),
    op(mul=1, dt=-1, tl=10, ar=12, d1r=1, sl=1, rr=5),
], ams=0, fms=3, viz=(1, 5))

fm("choir", 4, 2, [
    op(mul=1, tl=44, ar=9, sl=0, rr=4),
    op(mul=2, dt=1, tl=10, ar=9, d1r=1, sl=2, rr=4),
    op(mul=1, tl=40, ar=9, sl=0, rr=4),
    op(mul=1, dt=-1, tl=6, ar=9, d1r=1, sl=2, rr=4),
], ams=2, fms=4, viz=(1, 4))

# ---------------- PSG envelopes ----------------
psg("p_pluck", [15, 14, 12, 11, 10, 9, 8, 7, 6, 5, 5, 4, 4, 3, 3, 2, 2, 1, 1, 0])
psg("p_blip", [15, 13, 10, 8, 6, 4, 2, 0])
psg("p_lead", [11, 15, 14, 13, 13, 12, 12, 11, 8, 6, 4, 2, 0], sustain=7, release=8)
psg("p_soft", [6, 9, 10, 10, 9, 9, 8, 6, 4, 3, 2, 1, 0], sustain=6, release=7)
psg("p_echo", [8, 7, 6, 6, 5, 5, 4, 4, 3, 3, 2, 2, 1, 1, 0])
psg("p_pad", ramp(0, 10, 12) + [10, 6, 4, 3, 2, 1, 0], sustain=11, release=12)
psg("p_organ", [15, 14, 13, 13, 6, 3, 0], sustain=3, release=4)
psg("p_bass", [15, 14, 13, 12, 12, 11, 7, 4, 0], sustain=5, release=6)
psg("p_bell", [15, 12, 11, 10, 9, 9, 8, 8, 7, 7, 6, 6, 5, 5, 4, 4, 3, 3, 2, 2, 1, 1, 1, 0])

# noise drums
psg("n_hat", [13, 9, 6, 3, 1, 0])
psg("n_ohat", [12, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 3, 2, 2, 1, 1, 0])
psg("n_snare", [15, 14, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0])
psg("n_snare_soft", [10, 9, 7, 5, 4, 3, 2, 1, 0])
psg("n_kick", [15, 13, 9, 5, 2, 0])
psg("n_crash", [14, 13, 13, 12, 12, 11, 11, 10, 10, 9, 9, 8, 8, 8, 7, 7, 7, 6, 6, 6, 5, 5, 5, 4, 4, 4,
                3, 3, 3, 3, 2, 2, 2, 2, 1, 1, 1, 1, 0])
psg("n_tick", [9, 4, 0])
psg("n_sweep", ramp(1, 9, 40) + ramp(9, 0, 64))
