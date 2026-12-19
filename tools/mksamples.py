#!/usr/bin/env python3
"""Synthesise the drum kit for the DAC channel -> build/samples.bin + build/samples.json

Every sound is generated from scratch (oscillators, noise, filters); nothing is
sampled from a recording. Output is unsigned 8-bit PCM at the Z80 streamer's
rate (see tools/z80drv.py; measured in BlastEm, see README).

Layout: the blob is placed at a 32 KB-aligned ROM address (src/sega.s); each
sample is packed so it never crosses a 32 KB boundary, because the Z80 only
sees one 32 KB bank at a time.
"""
import json
import sys
import numpy as np
from scipy.signal import butter, lfilter

RATE = 12300          # Z80 loop rate in Hz (~291 T-states per pass, see tools/z80drv.py)
rng = np.random.default_rng(1234)


def t_of(sec):
    return np.arange(int(sec * RATE)) / RATE


def env(t, decay):
    return np.exp(-t / decay)


def bp(x, lo, hi, order=2):
    b, a = butter(order, [lo / (RATE / 2), min(hi / (RATE / 2), 0.99)], 'band')
    return lfilter(b, a, x)


def hp(x, f, order=2):
    b, a = butter(order, f / (RATE / 2), 'high')
    return lfilter(b, a, x)


def lp(x, f, order=2):
    b, a = butter(order, f / (RATE / 2), 'low')
    return lfilter(b, a, x)


def sweep_sine(t, f0, f1, k):
    f = f1 + (f0 - f1) * np.exp(-t / k)
    ph = 2 * np.pi * np.cumsum(f) / RATE
    return np.sin(ph)


def norm(x, peak=0.97):
    return x / (np.max(np.abs(x)) + 1e-9) * peak


def kick(length=0.30, f0=170, f1=46, k=0.035, dec=0.11, drive=2.2):
    t = t_of(length)
    body = sweep_sine(t, f0, f1, k) * env(t, dec)
    click = lp(rng.standard_normal(len(t)), 3000) * env(t, 0.004) * 0.5
    x = np.tanh((body + click) * drive)
    return norm(x * np.minimum(1, (length - t) / 0.03))


def boom(length=0.70):
    t = t_of(length)
    body = sweep_sine(t, 120, 41, 0.05) * env(t, 0.35)
    click = lp(rng.standard_normal(len(t)), 2500) * env(t, 0.003) * 0.6
    x = np.tanh((body + click) * 1.6)
    return norm(x * np.minimum(1, (length - t) / 0.05))


def snare(length=0.26, tone=1.0, noise=1.0):
    t = t_of(length)
    body = (sweep_sine(t, 260, 185, 0.02) * 0.8 + np.sin(2 * np.pi * 330 * t) * 0.35) * env(t, 0.045)
    nz = bp(rng.standard_normal(len(t)), 900, 5600) * env(t, 0.075)
    x = np.tanh((body * tone + nz * 1.6 * noise) * 1.8)
    return norm(x)


def clap(length=0.30):
    t = t_of(length)
    nz = bp(rng.standard_normal(len(t)), 800, 2600, 2)
    e = np.zeros(len(t))
    for i, d in enumerate([0.0, 0.011, 0.022]):
        m = t >= d
        e[m] = np.maximum(e[m], np.exp(-(t[m] - d) / 0.006))
    m = t >= 0.031
    e[m] = np.maximum(e[m], np.exp(-(t[m] - 0.031) / 0.09))
    return norm(np.tanh(nz * e * 2.0))


def metal(t):
    # six detuned square waves, the classic analogue-cymbal recipe
    fs = [205.3, 304.4, 369.6, 522.7, 540.0, 800.0]
    x = sum(np.sign(np.sin(2 * np.pi * f * 1.7 * t + i)) for i, f in enumerate(fs))
    return x


def hat(length, dec, cut=4200):
    t = t_of(length)
    x = hp(metal(t) + rng.standard_normal(len(t)) * 1.5, cut, 2) * env(t, dec)
    return norm(x * np.minimum(1, (length - t) / 0.01), 0.8)


def crash(length=0.95):
    t = t_of(length)
    x = hp(metal(t) * 0.6 + rng.standard_normal(len(t)) * 2.0, 2600, 2)
    x *= env(t, 0.32) * np.minimum(1, t / 0.002)
    return norm(x * np.minimum(1, (length - t) / 0.08), 0.8)


def tom(f0, f1, length=0.32):
    t = t_of(length)
    body = sweep_sine(t, f0, f1, 0.08) * env(t, 0.13)
    nz = lp(rng.standard_normal(len(t)), 2500) * env(t, 0.01) * 0.4
    return norm(np.tanh((body + nz) * 1.7) * np.minimum(1, (length - t) / 0.03))


def cowbell(length=0.22):
    t = t_of(length)
    x = (np.sign(np.sin(2 * np.pi * 562 * t)) + np.sign(np.sin(2 * np.pi * 845 * t))) * 0.5
    x = bp(x, 450, 3000) * (env(t, 0.035) * 0.7 + env(t, 0.12) * 0.3)
    return norm(x, 0.75)


def rim(length=0.06):
    t = t_of(length)
    x = bp(np.sin(2 * np.pi * 1650 * t) + rng.standard_normal(len(t)) * 0.4, 900, 5000) * env(t, 0.008)
    return norm(x, 0.8)


def zap(length=0.20):
    t = t_of(length)
    x = np.sign(sweep_sine(t, 2400, 90, 0.03)) * env(t, 0.06)
    return norm(lp(x, 4500), 0.7)


# Order = sample number in the song files (0 is reserved for silence).
KIT = [
    ("silence", None),
    ("kick", lambda: kick()),
    ("snare", lambda: snare()),
    ("clap", lambda: clap()),
    ("hat", lambda: hat(0.06, 0.016)),
    ("ohat", lambda: hat(0.32, 0.10, 3600)),
    ("crash", lambda: crash()),
    ("tomhi", lambda: tom(260, 175)),
    ("tomlo", lambda: tom(170, 105, 0.38)),
    ("cowbell", lambda: cowbell()),
    ("rim", lambda: rim()),
    ("boom", lambda: boom()),
    ("ghost", lambda: snare(0.12, 0.6, 0.8) * 0.45),
    ("zap", lambda: zap()),
    ("kick2", lambda: kick(0.24, 210, 55, 0.025, 0.07, 3.0)),
]


LEVEL = 0.82          # headroom: full-scale DAC drums would bury the FM channels


def to_u8(x):
    v = np.clip(np.round(128 + x * 127 * LEVEL), 1, 255).astype(np.uint8)
    return bytes(v) + b"\x80" * 2


def main(blob_path, json_path):
    blob = bytearray()
    table = []
    for name, fn in KIT:
        data = b"\x80" if fn is None else to_u8(fn())
        if (len(blob) % 32768) + len(data) > 32768:
            blob += b"\x80" * (32768 - len(blob) % 32768)
        table.append({"name": name, "offset": len(blob), "length": len(data)})
        blob += data
    if len(blob) % 2:
        blob += b"\x80"
    open(blob_path, "wb").write(blob)
    json.dump({"rate": RATE, "samples": table}, open(json_path, "w"), indent=1)
    print("samples: %d sounds, %d bytes" % (len(table), len(blob)))


if __name__ == "__main__":
    main(*(sys.argv[1:3] if len(sys.argv) > 2 else ("build/samples.bin", "build/samples.json")))
