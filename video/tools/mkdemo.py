#!/usr/bin/env python3
"""Generate the colourful test clip samples/neon.mp4 (no downloads needed).

Three cel-shaded scenes with flat colours, black outlines, gradients, parallax
and fast motion (the things anime clips are made of), plus a synthesised
120 BPM soundtrack (pads, bass, arpeggio, drums).

    python3 tools/mkdemo.py [OUT.mp4] [--seconds 24]
"""
import argparse
import math
import os
import subprocess
import tempfile
import wave

import numpy as np
from PIL import Image, ImageDraw, ImageFont

W, H, FPS = 640, 360, 30
SR = 48000
FFMPEG = "/opt/homebrew/bin/ffmpeg"


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def vgrad(d, box, top, bot):
    x0, y0, x1, y1 = box
    for y in range(y0, y1):
        d.line([(x0, y), (x1, y)], fill=lerp(top, bot, (y - y0) / max(1, y1 - y0 - 1)))


def outline_poly(d, pts, fill, w=3):
    d.polygon(pts, fill=fill)
    d.line(pts + [pts[0]], fill=(10, 8, 20), width=w, joint="curve")


def star(cx, cy, r1, r2, n=5, rot=0.0):
    pts = []
    for i in range(n * 2):
        a = rot + i * math.pi / n
        r = r1 if i % 2 == 0 else r2
        pts.append((cx + r * math.sin(a), cy - r * math.cos(a)))
    return pts


def scene_sunset(t, d, im):
    vgrad(d, (0, 0, W, 230), (40, 10, 90), (255, 120, 60))
    # striped sun
    cx, cy, r = W // 2, 170 - 10 * math.sin(t * 0.5), 95
    for y in range(int(cy - r), int(cy + r)):
        if y > 230:
            break
        k = (y - (cy - r)) / (2 * r)
        if k > 0.55 and int((y - cy) / 6 + t * 3) % 3 == 0:
            continue
        hw = math.sqrt(max(0, r * r - (y - cy) ** 2))
        d.line([(cx - hw, y), (cx + hw, y)], fill=lerp((255, 240, 80), (255, 40, 140), k))
    # mountains (parallax)
    for layer, (col, spd, base, amp) in enumerate([((90, 30, 120), 12, 200, 60), ((50, 15, 80), 30, 225, 40)]):
        pts = [(0, 240)]
        for x in range(0, W + 40, 40):
            xx = x + (t * spd) % 40
            h = amp * (0.5 + 0.5 * math.sin((x + int(t * spd) // 40 * 40) * 0.013 + layer * 2))
            pts.append((x - (t * spd) % 40, base - h))
        pts.append((W, 240))
        outline_poly(d, pts, col, 2)
    # neon grid floor
    d.rectangle([0, 230, W, H], fill=(20, 0, 40))
    for i in range(12):
        z = (i + (t * 2.0) % 1.0) / 12
        y = 230 + (H - 230) * z * z
        d.line([(0, y), (W, y)], fill=(255, 60, 200), width=1 + int(z * 2))
    for i in range(-10, 11):
        d.line([(W / 2 + i * 12, 230), (W / 2 + i * 120, H)], fill=(0, 220, 255), width=2)
    # car-ish wedge flying across
    x = (t * 160) % (W + 300) - 150
    outline_poly(d, [(x, 290), (x + 120, 280), (x + 150, 300), (x + 10, 305)], (255, 255, 255))
    d.line([(x - 200, 300), (x, 300)], fill=(255, 80, 180), width=3)


def scene_city(t, d, im):
    vgrad(d, (0, 0, W, H), (5, 5, 30), (40, 20, 90))
    rng = np.random.default_rng(3)
    for i in range(120):
        sx, sy = rng.integers(0, W), rng.integers(0, 200)
        b = int(160 + 95 * math.sin(t * 4 + i))
        d.point((sx, sy), fill=(b, b, 255))
    # moon
    d.ellipse([440, 40, 540, 140], fill=(255, 250, 220), outline=(10, 8, 20), width=3)
    d.ellipse([470, 60, 500, 90], fill=(230, 225, 190))
    # comet
    cx, cy = (t * 220) % (W + 200) - 100, 60 + 30 * math.sin(t)
    for k in range(29, -1, -1):
        c = lerp((255, 255, 255), (0, 160, 255), k / 30)
        r = 8 - k * 0.22
        x, y = cx - k * 6, cy + k * 2
        d.ellipse([x - r, y - r, x + r, y + r], fill=c)
    # skyline, two parallax layers with lit windows
    for layer, (col, spd, h0) in enumerate([((30, 20, 70), 20, 150), ((12, 8, 30), 50, 200)]):
        off = (t * spd) % 80
        rng = np.random.default_rng(10 + layer)
        heights = rng.integers(40, 160, 20)
        for i in range(-1, 10):
            x0 = i * 80 - off
            hh = heights[(i + int(t * spd // 80)) % 20]
            top = h0 + 160 - hh - layer * 30
            d.rectangle([x0, top, x0 + 70, H], fill=col, outline=(5, 3, 12), width=2)
            for wy in range(int(top) + 8, H - 6, 14):
                for wx in range(int(x0) + 8, int(x0) + 64, 12):
                    if (wx * 7 + wy * 13 + i) % 5 < 2:
                        d.rectangle([wx, wy, wx + 5, wy + 7], fill=(255, 210, 90) if layer else (120, 200, 255))


def scene_burst(t, d, im):
    # rotating rainbow rays
    cx, cy = W / 2, H / 2
    n = 24
    for i in range(n):
        a0 = t * 0.8 + i * 2 * math.pi / n
        a1 = a0 + math.pi / n
        hue = (i / n + t * 0.1) % 1.0
        r, g, b = [int(255 * (0.5 + 0.5 * math.cos(2 * math.pi * (hue + k / 3)))) for k in range(3)]
        d.polygon([(cx, cy), (cx + 900 * math.cos(a0), cy + 900 * math.sin(a0)),
                   (cx + 900 * math.cos(a1), cy + 900 * math.sin(a1))], fill=(r, g, b))
    # speed lines
    rng = np.random.default_rng(int(t * 15))
    for i in range(40):
        a = rng.random() * 2 * math.pi
        r0 = 150 + rng.random() * 100
        d.line([(cx + r0 * math.cos(a), cy + r0 * math.sin(a)), (cx + 700 * math.cos(a), cy + 700 * math.sin(a))],
               fill=(255, 255, 255), width=2)
    # bouncing cel-shaded shapes
    for k in range(5):
        ph = t * (1.3 + 0.2 * k) + k
        x = cx + 220 * math.sin(ph * 0.9 + k)
        y = cy + 110 * math.cos(ph * 1.7)
        col = [(255, 80, 80), (255, 220, 60), (80, 220, 120), (90, 140, 255), (230, 90, 255)][k]
        outline_poly(d, star(x, y, 46, 22, 5, ph), col, 4)
        d.polygon(star(x - 8, y - 8, 14, 7, 5, ph), fill=(255, 255, 255))
    # big title card text
    try:
        f = ImageFont.truetype("/System/Library/Fonts/Avenir Next.ttc", 64, index=8)
    except Exception:
        f = ImageFont.load_default()
    msg = "NEON!"
    wv = d.textlength(msg, font=f)
    y = 280 + 8 * math.sin(t * 6)
    for dx, dy in [(-4, 0), (4, 0), (0, -4), (0, 4), (-3, -3), (3, 3), (-3, 3), (3, -3)]:
        d.text((cx - wv / 2 + dx, y - 40 + dy), msg, font=f, fill=(10, 8, 20))
    d.text((cx - wv / 2, y - 40), msg, font=f, fill=(255, 255, 255))


SCENES = [scene_sunset, scene_city, scene_burst]


def soundtrack(seconds):
    n = int(seconds * SR)
    t = np.arange(n) / SR
    out = np.zeros(n)
    beat = 0.5                                    # 120 BPM
    chords = [[57, 60, 64], [53, 57, 60], [55, 59, 62], [52, 55, 59]]   # Am F G Em

    def midi(m):
        return 440.0 * 2 ** ((m - 69) / 12)
    for bar in range(int(seconds / (4 * beat)) + 1):
        ch = chords[bar % 4]
        s0 = int(bar * 4 * beat * SR)
        s1 = min(n, int((bar + 1) * 4 * beat * SR))
        if s0 >= n:
            break
        tt = t[s0:s1] - t[s0]
        env = np.minimum(1, tt / 0.05) * np.exp(-tt * 0.6)
        for m in ch:                              # detuned saw pad
            for det in (-0.12, 0.12):
                f = midi(m) * 2 ** (det / 12)
                out[s0:s1] += 0.05 * env * (2 * ((f * tt) % 1) - 1)
        for b in range(8):                        # bass, eighths
            b0 = s0 + int(b * beat / 2 * SR)
            b1 = min(s1, b0 + int(beat / 2 * SR))
            tb = t[b0:b1] - t[b0]
            f = midi(ch[0] - 24)
            out[b0:b1] += 0.22 * np.exp(-tb * 6) * np.sign(np.sin(2 * np.pi * f * tb))
        for a in range(16):                       # arpeggio, sixteenths
            a0 = s0 + int(a * beat / 4 * SR)
            a1 = min(s1, a0 + int(beat / 4 * SR))
            ta = t[a0:a1] - t[a0]
            m = ch[a % 3] + 12 * (1 + (a // 6) % 2)
            out[a0:a1] += 0.07 * np.exp(-ta * 10) * np.sin(2 * np.pi * midi(m) * ta)
    rng = np.random.default_rng(0)
    for k in range(int(seconds / beat)):          # drums
        s0 = int(k * beat * SR)
        if k % 2 == 0:                            # kick
            tk = t[s0:min(n, s0 + 9000)] - t[s0]
            out[s0:s0 + len(tk)] += 0.6 * np.exp(-tk * 18) * np.sin(2 * np.pi * (50 + 120 * np.exp(-tk * 30)) * tk)
        else:                                     # snare
            tk = t[s0:min(n, s0 + 7000)] - t[s0]
            out[s0:s0 + len(tk)] += 0.3 * np.exp(-tk * 25) * rng.uniform(-1, 1, len(tk))
        h0 = s0 + int(beat / 2 * SR)              # off-beat hat
        th = t[h0:min(n, h0 + 2500)] - t[min(n - 1, h0)]
        if len(th):
            out[h0:h0 + len(th)] += 0.08 * np.exp(-th * 60) * rng.uniform(-1, 1, len(th))
    return out / np.abs(out).max() * 0.9


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", nargs="?", default=os.path.join(os.path.dirname(__file__), "..", "samples", "neon.mp4"))
    ap.add_argument("--seconds", type=float, default=24)
    a = ap.parse_args()
    nfr = int(a.seconds * FPS)
    seg = a.seconds / len(SCENES)
    with tempfile.TemporaryDirectory() as td:
        wav = os.path.join(td, "a.wav")
        x = (soundtrack(a.seconds) * 32767).astype(np.int16)
        with wave.open(wav, "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(SR)
            w.writeframes(x.tobytes())
        p = subprocess.Popen([FFMPEG, "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "%dx%d" % (W, H),
                              "-r", str(FPS), "-i", "-", "-i", wav, "-c:v", "libx264", "-crf", "16", "-pix_fmt",
                              "yuv420p", "-c:a", "aac", "-b:a", "192k", "-shortest", a.out], stdin=subprocess.PIPE)
        for i in range(nfr):
            t = i / FPS
            im = Image.new("RGB", (W, H))
            d = ImageDraw.Draw(im)
            SCENES[min(len(SCENES) - 1, int(t / seg))](t, d, im)
            p.stdin.write(im.tobytes())
        p.stdin.close()
        p.wait()
    print("wrote", a.out)


if __name__ == "__main__":
    main()
