#!/usr/bin/env python3
"""Encode a video file into a Sega Mega Drive / Genesis ROM (md-video).

    python3 tools/encode.py IN.mp4 -o build/clip.md [--fps 15] [--start S]
        [--duration S] [--mode h32|h40] [--size WxH] [--title "..."]
        [--rate KBPS | --max-size MB] [--audio 13|10|8] [--end loop|title]

How a clip is stored (see README.md for the full format):
  * The picture is made of 8x8 tiles. Each frame is a name table (which tile
    and which of 4 palettes goes where) plus only the tiles that are new.
    VRAM (about 1700 tile slots) is a tile cache: unchanged areas, repeated
    tiles and tiles still in VRAM from earlier frames cost nothing.
  * 4 palettes x 15 colours (+ black backdrop) per scene, picked by k-means on
    the console's 9-bit colour grid, with a 4x4 ordered dither that is stable
    from frame to frame (so still areas stay identical and cost nothing) and
    blends into smooth gradients on a CRT.
  * Frame packets are DMA-ready: the 68000 only points the VDP's DMA at ROM.
    The DMA window is vertical blank plus the letterbox lines (blanked by a
    horizontal interrupt), which is why wide clips get far more bandwidth.
  * Audio is 8-bit PCM at the YM2612 Timer A rate (13.3 / 10.7 / 8.9 kHz),
    streamed from ROM by the Z80; it is clocked from the same crystal as the
    video, so it stays locked to the picture.
  * Clips over 4 MB use the Sega/SSF mapper (header "SEGA SSF").
  * Every --seek-every seconds a seek point (a frame that needs nothing from
    earlier frames) is listed in a seek table, for the player's LEFT/RIGHT
    jumps and scrubbing (check with tools/seekcheck.py).
"""
import argparse
import json
import math
import os
import shutil
import re
import struct
import subprocess
import sys
import time
from fractions import Fraction

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FFMPEG = shutil.which("ffmpeg") or "/opt/homebrew/bin/ffmpeg"
FFPROBE = shutil.which("ffprobe") or "/opt/homebrew/bin/ffprobe"

MASTER = 53693175                   # NTSC master clock
TICK_MCLK = 3420 * 262              # one NTSC field (non-interlaced)
TICK_HZ = MASTER / TICK_MCLK        # 59.9227 Hz
LEVELS = np.array([0, 52, 87, 116, 144, 172, 206, 255], np.float32)  # VDP DAC output
WEIGHT = np.sqrt(np.array([2.0, 4.0, 3.0], np.float32) / 3.0)          # R G B
BAYER4 = (np.array([0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5], np.float32) + 0.5) / 16 - 0.5
BAYER64 = np.array([BAYER4[(y % 4) * 4 + (x % 4)] for y in range(8) for x in range(8)], np.float32)

HDR_ADDR = 0x10000
OP_LINES = 1.8      # 68000 time per DMA op in the player (guard + setup), in lines
SWAP_LINES = 14     # frame swap + audio queueing, in lines (palette: +15)
DMA_MARGIN = 0.80   # plan with this fraction of the measured DMA rate
MAX_LOAD = 0.9      # fill at most this much of a frame's DMA time, so the player can catch up
GAP_TILES = 2       # re-send up to this many unchanged tiles to join two DMA runs
AUDIO_LATENCY_MS = 8.0             # measured in BlastEm (tools/avcheck.py)
BANK = 0x80000
FONT_DIR = "/System/Library/Fonts/"

# Mode constants: screen width, visible columns, plane width (cells), DMA bytes per
# blank line used for planning and by the player's guard (the VDP manages about
# 167 / 205; the rest is margin).
MODES = {
    # plan: ROM->VRAM DMA bytes per blanked line, as measured in BlastEm with the
    # player's own loop (theory: 161 / 205)
    "h32": dict(sw=256, cols=32, pw=32, plan=132, nt_bytes=0x800),
    "h40": dict(sw=320, cols=40, pw=64, plan=165, nt_bytes=0x1000),
}
NT_A, NT_B, SAT, HSCROLL = 0xC000, 0xE000, 0xF000, 0xF400
# VRAM tiles kept free of video for the seek overlay (progress bar, time, "+10s"):
# 64 tiles just below name table A. The player draws into them while playing.
OSD_TILES = 64
OSD_BASE = NT_A // 32 - OSD_TILES


def log(*a):
    print(*a, file=sys.stderr, flush=True)


# ------------------------------------------------------------------ colour

def md_color(rgb_idx):
    r, g, b = (int(v) for v in rgb_idx)
    return (b << 9) | (g << 5) | (r << 1)


def snap_levels(vals):
    """values 0..255 (...,3) -> level indices 0..7"""
    return np.abs(vals[..., None] - LEVELS).argmin(-1)


def kmeans(X, k, fixed=None, iters=12, seed=1):
    """X (N,3) in weighted space. fixed (m,3) centroids that never move.
    Returns k free centroids."""
    rng = np.random.default_rng(seed)
    fixed = np.zeros((0, 3), np.float32) if fixed is None else np.asarray(fixed, np.float32)
    if len(X) == 0:
        return np.zeros((k, 3), np.float32)
    if len(X) > 20000:
        X = X[rng.choice(len(X), 20000, replace=False)]
    # k-means++ seeding, aware of the fixed centroids
    cents = []
    d2 = ((X[:, None, :] - fixed[None]) ** 2).sum(-1).min(1) if len(fixed) else np.full(len(X), 1e9, np.float32)
    for i in range(k):
        if len(fixed) == 0 and i == 0:
            c = X[rng.integers(len(X))]
        else:
            p = d2 / d2.sum() if d2.sum() > 0 else None
            c = X[rng.choice(len(X), p=p)]
        cents.append(c)
        d2 = np.minimum(d2, ((X - c) ** 2).sum(-1))
    cents = np.array(cents, np.float32)
    nf = len(fixed)
    X = X.astype(np.float32)
    for _ in range(iters):
        allc = (np.concatenate([fixed, cents]) if nf else cents).astype(np.float32)
        lab = ((allc * allc).sum(1)[None, :] - 2.0 * (X @ allc.T)).argmin(1)
        for j in range(k):
            m = lab == nf + j
            if m.any():
                cents[j] = X[m].mean(0)
    return cents


class Palettes:
    """4 palettes x 16 colours. Entry 0 of every palette is the black backdrop.
    Palette 0 also keeps black at 1 and white at 15 for the pause overlay."""

    def __init__(self, idx):
        self.idx = np.asarray(idx, np.int64)            # (4,16,3) level indices
        self.rgb = LEVELS[self.idx]                       # (4,16,3) values
        self.w = (self.rgb * WEIGHT).astype(np.float32)  # weighted
        self.words = [md_color(c) for p in self.idx for c in p]
        self.strength = []
        for p in range(len(self.idx)):
            c = np.unique(self.rgb[p].reshape(-1, 3), axis=0)
            if len(c) < 2:
                self.strength.append(16.0)
                continue
            d = np.sqrt(((c[:, None] - c[None]) ** 2).sum(-1))
            d[d == 0] = 1e9
            self.strength.append(float(np.clip(np.median(d.min(1)) * 0.85, 12, 56)))

    def key(self):
        return tuple(self.words)


def build_palettes(tiles, force_ui=True, iters=3, npal=4):
    """tiles: (N,64,3) float values 0..255 -> Palettes"""
    N = len(tiles)
    Xw = tiles * WEIGHT
    black = np.zeros(3, np.float32)
    white = LEVELS[7] * WEIGHT
    # initial grouping of tiles by mean colour
    means = Xw.mean(1)
    if N >= npal:
        cents = kmeans(means, npal, iters=10)
        grp = ((means[:, None] - cents[None]) ** 2).sum(-1).argmin(1)
    else:
        grp = np.zeros(N, int)
    pals = None
    for it in range(iters):
        idx = np.zeros((npal, 16, 3), np.int64)
        for p in range(npal):
            px = Xw[grp == p].reshape(-1, 3)
            if len(px) == 0:
                px = Xw.reshape(-1, 3)
            if p == 0 and force_ui:
                fixed = np.array([black, white])
                free = kmeans(px, 13, fixed)
                cols = np.concatenate([[black, black], free, [white]])
            else:
                free = kmeans(px, 15, black[None])
                cols = np.concatenate([[black], free])
            vals = cols / WEIGHT
            li = snap_levels(np.clip(vals, 0, 255))
            # sort the free colours by brightness (cosmetic)
            lo, hi = (2, 15) if (p == 0 and force_ui) else (1, 16)
            sub = li[lo:hi]
            lum = (LEVELS[sub] * [0.3, 0.59, 0.11]).sum(-1)
            li[lo:hi] = sub[np.argsort(lum)]
            idx[p] = li
        pals = Palettes(idx)
        if it == iters - 1:
            break
        # reassign tiles to the palette that represents them best (no dither)
        errs = np.stack([nearest_err(Xw, pals.w[p]) for p in range(npal)], 1)
        grp = errs.argmin(1)
    return pals


def nearest_err(Xw, palw):
    """Per-tile sum of squared distance to the nearest palette colour."""
    X = Xw.reshape(-1, 3)
    pw = palw.astype(np.float32)
    d = (pw * pw).sum(1)[None, :] - 2.0 * (X @ pw.T)
    m = d.min(1) + (X * X).sum(1)
    return np.maximum(m, 0).reshape(Xw.shape[0], -1).sum(1)


def dither(tiles, pals, p):
    """Ordered dither of tiles (T,64,3) values with palette p.
    Returns idx (T,64) uint8 and error (T,)."""
    s = pals.strength[p]
    q = (tiles + BAYER64[None, :, None] * s) * WEIGHT
    pw = pals.w[p].astype(np.float32)
    d = (pw * pw).sum(1)[None, :] - 2.0 * (q.reshape(-1, 3) @ pw.T)
    idx = d.argmin(1).astype(np.uint8).reshape(tiles.shape[0], 64)
    return idx, tile_err(tiles, pals.rgb[p][idx])


def tile_err(src, ren):
    """Perceptual-ish tile error: 2x2-blurred difference (what a CRT blends)
    plus a little of the per-pixel difference."""
    diff = ((ren - src) * WEIGHT).astype(np.float32)
    T = len(diff)
    b = diff.reshape(T, 4, 2, 4, 2, 3).mean((2, 4))
    return (b ** 2).sum((1, 2, 3)) * 4 + 0.3 * (diff ** 2).sum((1, 2))


def best_tiles(tiles, pals):
    """Pick per tile the palette with least error."""
    best_idx = best_err = best_pal = None
    for p in range(4):
        idx, err = dither(tiles, pals, p)
        if best_err is None:
            best_idx, best_err, best_pal = idx, err, np.zeros(len(tiles), np.int64)
        else:
            m = err < best_err
            best_idx[m] = idx[m]
            best_err[m] = err[m]
            best_pal[m] = p
    return best_idx, best_pal, best_err


def to_tiles(img):
    H, W, _ = img.shape
    return img.reshape(H // 8, 8, W // 8, 8, 3).transpose(0, 2, 1, 3, 4).reshape(-1, 64, 3)


def from_tiles(t, rows, cols):
    return t.reshape(rows, cols, 8, 8, 3).transpose(0, 2, 1, 3, 4).reshape(rows * 8, cols * 8, 3)


def pack_tile(idx64):
    a = idx64.astype(np.uint8).reshape(32, 2)
    return bytes((a[:, 0] << 4) | a[:, 1])


# ------------------------------------------------------------------ input

def probe(path):
    out = subprocess.run([FFPROBE, "-v", "error", "-print_format", "json", "-show_streams",
                          "-show_format", path], capture_output=True, text=True)
    if out.returncode:
        raise SystemExit("ffprobe failed: " + out.stderr)
    info = json.loads(out.stdout)
    v = next((s for s in info["streams"] if s["codec_type"] == "video"), None)
    a = next((s for s in info["streams"] if s["codec_type"] == "audio"), None)
    if not v:
        raise SystemExit("no video stream in " + path)
    w, h = int(v["width"]), int(v["height"])
    sar = v.get("sample_aspect_ratio", "1:1")
    try:
        n, d = (int(x) for x in sar.split(":"))
        sar = n / d if n and d else 1.0
    except Exception:
        sar = 1.0
    dur = float(info["format"].get("duration", 0) or v.get("duration", 0) or 0)
    return dict(w=w, h=h, aspect=w * sar / h, has_audio=a is not None, duration=dur)


def filtered_aspect(path, vf_extra, start):
    """Display aspect of the input after the user's --vf filter."""
    cmd = [FFMPEG, "-v", "info", "-hide_banner"]
    if start:
        cmd += ["-ss", str(start)]
    cmd += ["-i", path, "-an", "-vf", vf_extra + ",setsar=1,showinfo", "-frames:v", "1", "-f", "null", "-"]
    err = subprocess.run(cmd, capture_output=True, text=True).stderr
    m = re.search(r"\bs:(\d+)x(\d+)", err)
    if not m:
        raise SystemExit("could not apply --vf: " + vf_extra)
    return int(m.group(1)) / int(m.group(2))


FRAME_CACHE = None


def read_video(path, start, dur, fps_frac, W, H, Hs, sat, vf_extra):
    vf = [vf_extra] if vf_extra else []          # user filter first (e.g. a crop)
    vf += [f"fps={fps_frac.numerator}/{fps_frac.denominator}",
           f"scale={W}:{Hs}:flags=lanczos", "setsar=1"]
    if Hs != H:
        vf.append(f"crop={W}:{H}")
    if sat != 1.0:
        vf.append(f"eq=saturation={sat}")
    vf.append("format=rgb24")
    cmd = [FFMPEG, "-v", "error"]
    if start:
        cmd += ["-ss", str(start)]
    cmd += ["-i", path]
    if dur:
        cmd += ["-t", str(dur)]
    cmd += ["-an", "-vf", ",".join(vf), "-f", "rawvideo", "-"]
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE)
    fs = W * H * 3
    if FRAME_CACHE:                     # long films: frames on disk, not in RAM
        n = 0
        with open(FRAME_CACHE, "wb") as f:
            while True:
                b = p.stdout.read(fs)
                if len(b) < fs:
                    break
                f.write(b)
                n += 1
        p.wait()
        if not n:
            raise SystemExit("ffmpeg produced no frames")
        return np.memmap(FRAME_CACHE, np.uint8, "r", shape=(n, H, W, 3))
    frames = []
    while True:
        b = p.stdout.read(fs)
        if len(b) < fs:
            break
        frames.append(np.frombuffer(b, np.uint8).reshape(H, W, 3))
    p.wait()
    if not frames:
        raise SystemExit("ffmpeg produced no frames")
    return frames


def read_audio(path, start, dur, rate, has_audio, af_extra):
    if not has_audio:
        return np.zeros(0, np.float32)
    cmd = [FFMPEG, "-v", "error"]
    if start:
        cmd += ["-ss", str(start)]
    cmd += ["-i", path]
    if dur:
        cmd += ["-t", str(dur)]
    af = ["highpass=f=30"]
    if af_extra:
        af.append(af_extra)
    cmd += ["-vn", "-ac", "1", "-af", ",".join(af), "-ar", str(rate), "-f", "f32le", "-"]
    out = subprocess.run(cmd, capture_output=True)
    return np.frombuffer(out.stdout, np.float32).copy()


def audio_to_u8(x, gain_db):
    """Normalise, soft-limit and quantise to unsigned 8-bit with first-order
    noise shaping (pushes the 8-bit hiss up where the console's filter cuts)."""
    if len(x) == 0:
        return np.zeros(0, np.uint8)
    pk = np.percentile(np.abs(x), 99.95)
    g = (0.92 / pk if pk > 1e-4 else 1.0) * 10 ** (gain_db / 20)
    y = np.tanh(x * g * 1.1) / np.tanh(1.1)      # gentle limiter
    v = (y * 126.0 + 128.0).tolist()
    out = bytearray(len(v))
    e = 0.0
    for i, s in enumerate(v):
        w = s - e
        q = int(w + 0.5)
        if q < 1:
            q = 1
        elif q > 255:
            q = 255
        e = q - w
        out[i] = q
    return np.frombuffer(bytes(out), np.uint8)


# ------------------------------------------------------------------ scenes

def colour_hist(frame):
    q = (frame[::2, ::2] >> 5).reshape(-1, 3).astype(np.int64)
    h = np.bincount(q[:, 0] * 64 + q[:, 1] * 8 + q[:, 2], minlength=512).astype(np.float32)
    return h / h.sum()


def hard_cuts(frames, cut=0.7):
    """Frames where the colour distribution jumps (L1 distance of 9-bit histograms)."""
    hs = [colour_hist(f) for f in frames]
    return [0] + [i for i in range(1, len(hs)) if np.abs(hs[i] - hs[i - 1]).sum() > cut]


def fit_error(tiles, pals):
    """Mean per-pixel error of the best palette (no dither) on some tiles."""
    Xw = tiles * WEIGHT
    e = np.stack([nearest_err(Xw, pals.w[p]) for p in range(4)], 1).min(1)
    return float(e.mean() / 64)


# ------------------------------------------------------------------ text / art

# fonts other computers have, when the Mac ones aren't there (Windows, Linux)
FALLBACK_FONTS = ["C:/Windows/Fonts/arialbd.ttf", "C:/Windows/Fonts/segoeuib.ttf",
                  "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
                  "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf"]


def font(name, size, index=0):
    for path in [FONT_DIR + name, FONT_DIR + "Supplemental/" + name] + FALLBACK_FONTS:
        if os.path.exists(path):
            try:
                return ImageFont.truetype(path, size, index=index if path.startswith(FONT_DIR) else 0)
            except Exception:
                pass
    try:
        return ImageFont.load_default(size)            # Pillow 10.1+: a scalable built-in font
    except TypeError:
        return ImageFont.load_default()


def avenir(size, weight="heavy"):
    # Avenir Next.ttc faces: 0 Bold, 2 Demi Bold, 5 Medium, 7 Regular, 8 Heavy
    return font("Avenir Next.ttc", size, {"bold": 0, "demi": 2, "medium": 5, "regular": 7, "heavy": 8}[weight])


def fmt_time(sec):
    sec = int(round(sec))
    return "%d:%02d" % (sec // 60, sec % 60)


def quantize_still(rgb, pulse_mask=None):
    """Full-screen still -> (palettes, map entries, unique tiles). Tiles where
    pulse_mask is set use palette 3 alone (the title's pulsing 'PRESS START')."""
    H, W, _ = rgb.shape
    rows, cols = H // 8, W // 8
    tiles = to_tiles(rgb.astype(np.float32))
    T = len(tiles)
    pm = np.zeros(T, bool) if pulse_mask is None else pulse_mask
    main = build_palettes(tiles[~pm], force_ui=False, npal=3 if pm.any() else 4)
    idx = main.idx.copy()
    if pm.any():
        p3 = build_palettes(tiles[pm], force_ui=False, npal=1)
        idx = np.concatenate([idx[:3], p3.idx[:1]])
    pals = Palettes(idx)
    tidx = np.zeros((T, 64), np.uint8)
    tpal = np.zeros(T, np.int64)
    best_e = np.full(T, np.inf)
    for p in range(4):
        i, e = dither(tiles, pals, p)
        ok = (pm if p == 3 else ~pm) if pm.any() else np.ones(T, bool)
        m = ok & (e < best_e)
        tidx[m], tpal[m], best_e[m] = i[m], p, e[m]
    uniq, mp = {}, []
    for t in range(T):
        k = pack_tile(tidx[t])
        if not any(tidx[t]):
            mp.append(tpal[t] << 13)
            continue
        if k not in uniq:
            uniq[k] = len(uniq) + 1
        mp.append((int(tpal[t]) << 13) | uniq[k])
    preview = from_tiles(pals.rgb[tpal[:, None], tidx], rows, cols)
    return pals, mp, list(uniq.keys()), preview


def make_title_card(mode, frame_rgb, title, subtitle, accent):
    sw = MODES[mode]["sw"]
    W, H = sw, 224
    # background: the key frame, full bleed, darkened towards the bottom
    bg = Image.fromarray(frame_rgb)
    s = max(W / bg.width, H / bg.height)
    bg = bg.resize((max(W, round(bg.width * s)), max(H, round(bg.height * s))), Image.LANCZOS)
    bg = bg.crop(((bg.width - W) // 2, (bg.height - H) // 2, (bg.width - W) // 2 + W, (bg.height - H) // 2 + H))
    bg = bg.filter(ImageFilter.GaussianBlur(1.2))
    a = np.asarray(bg).astype(np.float32)
    y = np.linspace(0, 1, H)[:, None, None]
    shade = np.clip(0.62 - 0.85 * np.clip(y - 0.28, 0, 1), 0.0, 1.0)
    a = a * shade
    a[184:] = 0                                   # pure black band for PRESS START
    img = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))
    d = ImageDraw.Draw(img)
    x0 = 18 if mode == "h32" else 24
    # title, wrapped to two lines if needed
    size = 26 if mode == "h32" else 30
    words = title.split()
    while True:
        f = avenir(size, "heavy")
        lines, cur = [], ""
        for w in words:
            t = (cur + " " + w).strip()
            if f.getlength(t) <= W - 2 * x0:
                cur = t
            else:
                if cur:
                    lines.append(cur)
                cur = w
        if cur:
            lines.append(cur)
        if (len(lines) <= 2 and all(f.getlength(l) <= W - 2 * x0 for l in lines)) or size <= 14:
            break
        size -= 2
    lh = int(size * 1.05)
    ty = 150 - lh * len(lines)
    # accent bar
    d.rectangle([x0, ty - 10, x0 + 22, ty - 8], fill=accent)
    for i, l in enumerate(lines):
        d.text((x0 - 1, ty + i * lh - size * 0.18), l, font=f, fill=(255, 255, 255))
    fs = avenir(11 if mode == "h32" else 12, "demi")
    d.text((x0, 156), subtitle, font=fs, fill=(170, 176, 190))
    # PRESS START (palette 3, pulses)
    fp = avenir(10, "demi")
    msg = "P R E S S   S T A R T"
    wv = fp.getlength(msg)
    d.text(((W - wv) / 2, 192), msg, font=fp, fill=(235, 235, 235))
    rgb = np.asarray(img)
    rows = H // 8
    pm = np.zeros((rows, W // 8), bool)
    pm[184 // 8:] = True
    return quantize_still(rgb, pm.reshape(-1))


def outline(mask):
    """mask (h,w) bool -> outline ring (8-neighbourhood) not in mask"""
    h, w = mask.shape
    p = np.pad(mask, 1)
    ring = np.zeros_like(mask)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            ring |= p[1 + dy:1 + dy + h, 1 + dx:1 + dx + w]
    return ring & ~mask


def rgba_to_idx(white, black):
    """bool masks -> sprite colour indices (0 transparent, 1 black, 15 white)"""
    out = np.zeros(white.shape, np.uint8)
    out[black] = 1
    out[white] = 15
    return out


def sprite_tiles(idx, wt, ht):
    """idx (ht*8, wt*8) -> tile bytes in sprite (column-major) order"""
    out = b""
    for cx in range(wt):
        for cy in range(ht):
            out += pack_tile(idx[cy * 8:cy * 8 + 8, cx * 8:cx * 8 + 8].reshape(64))
    return out


# 4x6 pixel glyphs for the dynamic pause text
GLYPHS = {
    " ": [], "0": ["0110", "1001", "1001", "1001", "1001", "0110"],
    "1": ["0010", "0110", "0010", "0010", "0010", "0111"], "2": ["0110", "1001", "0010", "0100", "1000", "1111"],
    "3": ["1110", "0001", "0110", "0001", "0001", "1110"], "4": ["0010", "0110", "1010", "1111", "0010", "0010"],
    "5": ["1111", "1000", "1110", "0001", "0001", "1110"], "6": ["0110", "1000", "1110", "1001", "1001", "0110"],
    "7": ["1111", "0001", "0010", "0100", "0100", "0100"], "8": ["0110", "1001", "0110", "1001", "1001", "0110"],
    "9": ["0110", "1001", "1001", "0111", "0001", "0110"], ":": ["0000", "0110", "0110", "0000", "0110", "0110"],
    "/": ["0001", "0001", "0010", "0100", "1000", "1000"], "-": ["0000", "0000", "1111", "0000", "0000", "0000"],
    "L": ["1000", "1000", "1000", "1000", "1000", "1111"], "U": ["1001", "1001", "1001", "1001", "1001", "0110"],
    "D": ["1110", "1001", "1001", "1001", "1001", "1110"],
}
GLYPH_ORDER = " 0123456789:/-LUD"
BIG_ORDER = "0123456789+-s<> "      # seek overlay glyphs, 8x16 (2 tiles each); < > are play triangles


def big_glyphs():
    """8x16 outlined glyphs for the seek indicator ("<< -10s", ">> +20s")."""
    f = font("DIN Condensed Bold.ttf", 15 * 4)
    out = b""
    for ch in BIG_ORDER:
        im = Image.new("L", (8 * 4, 16 * 4), 0)
        d = ImageDraw.Draw(im)
        if ch == ">":
            d.polygon([(1 * 4, 3 * 4), (1 * 4, 13 * 4), (7 * 4, 8 * 4)], fill=255)
        elif ch == "<":
            d.polygon([(7 * 4, 3 * 4), (7 * 4, 13 * 4), (1 * 4, 8 * 4)], fill=255)
        elif ch != " ":
            bb = d.textbbox((0, 0), ch, font=f)
            w, hh = bb[2] - bb[0], bb[3] - bb[1]
            d.text(((32 - w) / 2 - bb[0], (64 - hh) / 2 - bb[1] + 2), ch, font=f, fill=255)
        m = np.asarray(im.resize((8, 16), Image.LANCZOS)) > 100
        m[:, 0] = m[:, 7] = False                  # room for the outline
        m[0] = m[15] = False
        idx = rgba_to_idx(m, outline(m))
        out += pack_tile(idx[:8].reshape(64)) + pack_tile(idx[8:].reshape(64))
    return out


def make_ui(mode, top, h):
    """Pause overlay: sprites (x, y, size, tile) + tile bytes + layout."""
    sw = MODES[mode]["sw"]
    tiles = b""
    sprites = []

    def add_image(im_idx, x, y):
        nonlocal tiles
        hh, ww = im_idx.shape
        ht = (hh + 7) // 8
        wt_total = (ww + 7) // 8
        pad = np.zeros((ht * 8, wt_total * 8), np.uint8)
        pad[:hh, :ww] = im_idx
        for sx in range(0, wt_total, 4):
            wt = min(4, wt_total - sx)
            part = pad[:, sx * 8:(sx + wt) * 8]
            if not part.any():
                continue
            sprites.append((x + sx * 8, y, ((wt - 1) << 2) | (ht - 1), len(tiles) // 32))
            tiles += sprite_tiles(part, wt, ht)

    def render(draw_fn, w, hgt, th=100):
        im = Image.new("L", (w * 4, hgt * 4), 0)
        draw_fn(ImageDraw.Draw(im), 4)
        im = im.resize((w, hgt), Image.LANCZOS)
        return np.asarray(im) > th

    # "II PAUSED" label
    f = avenir(14 * 4, "heavy")
    label = "PAUSED"
    lw = int(f.getlength(label) / 4) + 16

    def draw_label(d, s):
        d.rectangle([1 * s, 2 * s, 3 * s, 12 * s], fill=255)
        d.rectangle([5 * s, 2 * s, 7 * s, 12 * s], fill=255)
        d.text((12 * s, -3.5 * s), label, font=f, fill=255)
    white = render(draw_label, lw, 14, 110)
    white = np.pad(white, 1)
    idx = rgba_to_idx(white, outline(white))
    lab_y = top + h // 2 - 16
    add_image(idx, (sw - idx.shape[1]) // 2, lab_y)

    # hints: [START] Resume   [A] Restart   (pills are white with cut-out text)
    fh = avenir(10 * 4, "demi")
    fb = avenir(8 * 4, "heavy")
    parts = [("pill", "START"), ("text", "RESUME"), ("gap", None), ("pill", "A"), ("text", "RESTART")]
    widths = []
    for kind, t in parts:
        if kind == "pill":
            widths.append(int(fb.getlength(t) / 4) + 10)
        elif kind == "text":
            widths.append(int(fh.getlength(t) / 4) + 4)
        else:
            widths.append(14)
    tw = sum(widths) + 4 * (len(parts) - 1)

    def draw_hints(d, s):
        x = 0
        for (kind, t), w in zip(parts, widths):
            if kind == "pill":
                d.rounded_rectangle([x * s, 2 * s, (x + w - 1) * s, 12 * s], radius=5 * s, fill=255)
                d.text(((x + 5) * s, 2.2 * s), t, font=fb, fill=0)
            elif kind == "text":
                d.text(((x + 2) * s, 0.2 * s), t, font=fh, fill=255)
            x += w + 4
    white = render(draw_hints, tw, 15)
    white = np.pad(white, 1)
    # outline only around the outside of shapes (pill text stays cut out)
    filled = white.copy()
    idx = rgba_to_idx(white, outline(filled))
    # pill holes (text) should be black, not transparent
    hint_y = top + h + 6 if (224 - (top + h)) >= 24 else top + h - 22
    hint_y = min(hint_y, 224 - 22)
    x0 = (sw - idx.shape[1]) // 2
    add_image(idx, x0, hint_y)

    # glyphs for the dynamic text
    glyph_ofs = len(tiles) // 32
    for ch in GLYPH_ORDER:
        m = np.zeros((8, 8), bool)
        for r, bits in enumerate(GLYPHS[ch]):
            for c, b in enumerate(bits):
                if b == "1":
                    m[r + 1, c + 2] = True
        tiles += pack_tile(rgba_to_idx(m, outline(m)).reshape(64))

    # big glyphs for the seek indicator
    big_ofs = len(tiles) // 32
    tiles += big_glyphs()

    time_x = sw // 2                      # centre of the text (player centres it)
    time_y = lab_y + 22
    bar_tiles = 16 if mode == "h32" else 20
    bar_x = (sw - bar_tiles * 8) // 2
    bar_y = time_y + 9
    # seek overlay, inside the bottom of the picture (the letterbox is blanked)
    osd_bar_tiles = 24 if mode == "h32" else 32
    osd_bar_x = (sw - osd_bar_tiles * 8) // 2
    osd_bar_y = top + h - 12
    osd_time_x = osd_bar_x
    osd_time_y = osd_bar_y - 10
    osd_ind_y = top + h // 2 - 8
    hdr = struct.pack(">HHhhhhHH", len(sprites), len(tiles) // 32, time_x, time_y, bar_x, bar_y,
                      bar_tiles, glyph_ofs)
    hdr += struct.pack(">HhhHhhhhh", big_ofs, osd_bar_x, osd_bar_y, osd_bar_tiles, osd_time_x, osd_time_y,
                       osd_ind_y, sw // 4, sw * 3 // 4)
    for (x, y, size, t) in sprites:
        hdr += struct.pack(">hhHH", x, y, size, t)
    return hdr + tiles


# ------------------------------------------------------------------ encoder

class Encoder:
    def __init__(self, mode, rows, cols, top_row, bw_per_tick, rate_bps, qmin, log_every=50):
        m = MODES[mode]
        self.mode = mode
        self.rows, self.cols, self.pw = rows, cols, m["pw"]
        self.top_row = top_row
        self.T = rows * cols
        self.bw_per_tick = bw_per_tick
        self.bpl = m["plan"] * DMA_MARGIN
        self.op_est = 8 * OP_LINES      # recent DMA-op overhead per frame (lines)
        self.slotset = None
        self.rate_bps = rate_bps
        self.qmin = qmin
        # video tile slots: everything except tile 0 and the reserved tables
        bad = set()
        for base in (NT_A, NT_B):
            bad.update(range(base // 32, (base + m["nt_bytes"]) // 32))
        bad.update(range(SAT // 32, (SAT + 0x280 + 31) // 32))
        bad.add(HSCROLL // 32)
        bad.update(range(OSD_BASE, OSD_BASE + OSD_TILES))
        self.slots = [s for s in range(1, 2048) if s not in bad]
        self.slotset = set(self.slots)
        self.fifo = 0
        self.slot_key = {}
        self.key_slot = {bytes(32): 0}             # all-backdrop tile = tile 0
        self.slot_pix = np.zeros((2048, 64), np.uint8)
        self.disp = None                           # (pal, slot) arrays shown now
        self.ntbuf = [np.zeros(self.T, np.int64), np.zeros(self.T, np.int64)]
        self.pals = None
        self.credit = 0.0
        self.frames = []                           # encoded frames
        self.stats = dict(tiles=0, kept=0, dedup=0, starved=0, pal_changes=0, dropped=0, held=0,
                          over=0, worst=0.0, ops=0, gap_tiles=0, retries=0)
        self.tpf = 4                    # set by main(): ticks per source frame
        self.max_hold = 1 << 30         # longest time one picture may stay up (ticks)
        self.hold_ratio = 1.6           # hold when the wanted update is this much over budget
        self.seek_pending = False

    def seek_reset(self):
        """Make the next encoded frame a seek point: a frame the player can
        start from with nothing known about VRAM. The tile cache is treated as
        empty (every tile the frame shows is uploaded, no reuse of older
        tiles), the palette is sent again, and both name tables are rewritten
        in full (this frame's and the next one's). Tiles still physically in
        VRAM are left in slot_key, so gap fills between DMA runs rewrite
        them with what linear playback has there; frames from here on never
        point at them. If the full refresh doesn't fit the frame time it is
        held like a palette change, and the next frame tries again."""
        self.key_slot = {bytes(32): 0}
        self.pals = None
        self.ntbuf = [np.full(self.T, -1, np.int64), np.full(self.T, -1, np.int64)]
        self.seek_pending = True

    def encode(self, f_tiles, pals, t0, ticks_prev, first):
        """Encode one picture so that the player can upload it in time: a
        frame whose estimated upload time is over budget is redone with a
        smaller tile budget (or held, if it must be a full refresh)."""
        scale = 1.0
        for attempt in range(4):
            snap = (self.fifo, dict(self.slot_key), dict(self.key_slot), self.slot_pix.copy(),
                    [b.copy() for b in self.ntbuf], self.disp, self.pals, self.credit,
                    dict(self.stats), self.op_est)
            fr = self._encode(f_tiles, pals, t0, ticks_prev, first, scale)
            if fr is None or first or fr["load"] <= MAX_LOAD:
                if fr is not None:
                    self.stats["worst"] = max(self.stats["worst"], fr["load"])
                    if fr["load"] > 1.0:
                        self.stats["over"] += 1
                return fr
            # over budget: undo and retry
            (self.fifo, self.slot_key, self.key_slot, self.slot_pix, self.ntbuf, self.disp,
             self.pals, self.credit, self.stats, self.op_est) = snap
            self.frames.pop()
            if fr["must"]:
                self.stats["dropped"] += 1
                return None
            scale *= 0.95 * MAX_LOAD / fr["load"]
            self.stats["retries"] += 1
        self.stats["over"] += 1
        return self._encode(f_tiles, pals, t0, ticks_prev, first, scale * 0.5)

    def _encode(self, f_tiles, pals, t0, ticks_prev, first, scale=1.0):
        """Encode one picture. Returns the frame dict, or None to drop it
        (when a full refresh doesn't fit into the time the previous frame is
        on screen)."""
        T = self.T
        pal_change = self.pals is None or pals.key() != self.pals.key()
        cand_idx, cand_pal, cand_err = best_tiles(f_tiles, pals)
        if first:
            bw = 1 << 30
        else:
            ovh_lines = SWAP_LINES + (15 if pal_change else 0) + 1.3 * self.op_est + 2
            if len(self.frames) == 1:       # the first swap (display on) eats most of a blank
                ovh_lines += self.bw_per_tick / self.bpl
            bw = ticks_prev * self.bw_per_tick - int(ovh_lines * self.bpl)
        nt_cost_est = self.rows * self.pw * 2      # merged name-table rows (H40 rows have a 24-entry gap)
        keys = [pack_tile(cand_idx[i]) for i in range(T)]
        if pal_change or self.disp is None:
            keep_err = np.full(T, np.inf)
        else:
            dp, ds = self.disp
            ren = pals.rgb[dp[:, None], self.slot_pix[ds]]
            keep_err = tile_err(f_tiles, ren)
        benefit = keep_err - cand_err
        same = np.zeros(T, bool)
        if self.disp is not None and not pal_change:
            dp, ds = self.disp
            for i in range(T):
                if dp[i] == cand_pal[i] and self.slot_key.get(int(ds[i])) == keys[i]:
                    same[i] = True
        order = np.argsort(-np.where(same, -np.inf, benefit), kind="stable")
        must = pal_change or self.disp is None
        tile_budget = bw - nt_cost_est - (128 if pal_change else 0) - 64
        if must:
            need = len({k for k in keys if k not in self.key_slot}) * 32
            if need > bw - nt_cost_est - 192:
                self.stats["dropped"] += 1
                return None
        # too much change for the bandwidth: rather than smear stale tiles,
        # hold the previous picture one more frame and update cleanly
        if not must and ticks_prev + self.tpf <= self.max_hold:
            want = {keys[i] for i in range(T)
                    if not same[i] and benefit[i] > self.qmin * 64 and keys[i] not in self.key_slot}
            avail = min(bw - nt_cost_est - 64,
                        max(0.0, min(self.credit + ticks_prev * self.rate_bps / TICK_HZ, self.rate_bps * 2.0)))
            if len(want) * 32 > self.hold_ratio * avail:
                self.stats["held"] += 1
                return None
        # rate control (tile bytes only); new scenes may borrow
        if not first:
            self.credit = min(self.credit + ticks_prev * self.rate_bps / TICK_HZ, self.rate_bps * 2.0)
        if not must:
            tile_budget = min(bw - nt_cost_est - 64, max(0.0, self.credit))
        tile_budget *= scale
        thresh = self.qmin * 64
        new_pal = np.zeros(T, np.int64)
        new_slot = np.zeros(T, np.int64)
        decided = np.zeros(T, bool)
        upload = {}                                   # key -> index into new list
        new_list = []                                 # (key, pix)
        forbidden = set(int(s) for s in self.disp[1]) if self.disp is not None else set()
        reuse_slots = set()
        spent = 0
        # first pass: free updates (identical tile already in VRAM)
        for i in order:
            if same[i]:
                continue
            k = keys[i]
            if k in self.key_slot and (must or benefit[i] > 0):
                s = self.key_slot[k]
                new_pal[i], new_slot[i], decided[i] = cand_pal[i], s, True
                reuse_slots.add(s)
                self.stats["dedup"] += 1
        # second pass: new tiles by benefit
        for i in order:
            if decided[i] or same[i]:
                continue
            if not must and benefit[i] <= thresh:
                continue
            k = keys[i]
            if k in upload:
                new_pal[i], decided[i] = cand_pal[i], True
                new_slot[i] = -1 - upload[k]
                continue
            if spent + 32 > tile_budget:
                self.stats["starved"] += 1
                if must:
                    raise RuntimeError("full refresh does not fit")
                continue
            upload[k] = len(new_list)
            new_list.append((k, cand_idx[i]))
            new_pal[i], decided[i] = cand_pal[i], True
            new_slot[i] = -1 - upload[k]
            spent += 32
        # keep the rest
        for i in range(T):
            if not decided[i]:
                if self.disp is None:
                    new_pal[i], new_slot[i] = 0, 0
                else:
                    new_pal[i], new_slot[i] = self.disp[0][i], self.disp[1][i]
                    self.stats["kept"] += 1
        # allocate VRAM slots (FIFO over slots not on screen and not reused)
        forbidden |= reuse_slots
        forbidden.update(int(s) for s in new_slot if s >= 0)
        alloc = []
        n_slots = len(self.slots)
        tries = 0
        for (k, pix) in new_list:
            while tries < n_slots:
                s = self.slots[self.fifo]
                self.fifo = (self.fifo + 1) % n_slots
                tries += 1
                if s not in forbidden:
                    break
            else:
                raise RuntimeError("out of VRAM slots")
            old = self.slot_key.pop(s, None)
            if old is not None and self.key_slot.get(old) == s:
                del self.key_slot[old]
            self.slot_key[s] = k
            self.key_slot[k] = s
            self.slot_pix[s] = pix
            alloc.append(s)
            forbidden.add(s)
        for i in range(T):
            if new_slot[i] < 0:
                new_slot[i] = alloc[-1 - new_slot[i]]
        self.stats["tiles"] += len(new_list)
        if pal_change:
            self.stats["pal_changes"] += 1
        # tile runs (consecutive slots -> one DMA); small gaps are filled with
        # the tiles already there, since an extra DMA op costs more than that
        order_s = sorted(range(len(alloc)), key=lambda j: alloc[j])
        runs = []
        for j in order_s:
            s = alloc[j]
            if runs:
                end = runs[-1][0] + len(runs[-1][1])
                gap = s - end
                if 0 < gap <= GAP_TILES and all(g in self.slotset for g in range(end, s)):
                    for g in range(end, s):
                        runs[-1][1].append(self.slot_key.get(g, bytes(32)))
                    self.stats["gap_tiles"] += gap
                    self.credit -= gap * 32
                    gap = 0
                if gap == 0:
                    runs[-1][1].append(new_list[j][0])
                    continue
            runs.append([s, [new_list[j][0]]])
        # name table delta against the buffer this frame goes to
        buf = len(self.frames) % 2
        nt = (new_pal << 13) | new_slot
        old = self.ntbuf[buf]
        nt_ops = self.nt_delta(old, nt, buf)
        self.ntbuf[buf] = nt
        self.disp = (new_pal, new_slot)
        self.pals = pals
        cost = sum(len(r[1]) * 32 for r in runs) + sum(len(d) for _, d in nt_ops)
        nops = sum(-(-len(r[1]) * 16 // 512) for r in runs) + sum(-(-len(d) // 1024) for _, d in nt_ops)
        lines = nops * OP_LINES + cost / self.bpl + SWAP_LINES + (15 if pal_change else 0)
        load = 0.0 if first else lines / (ticks_prev * (self.bw_per_tick / self.bpl))
        self.stats["ops"] += nops
        self.op_est = max(0.5 * self.op_est + 0.5 * nops * OP_LINES, nops * OP_LINES)
        self.credit -= spent
        fr = dict(t0=t0, buf=buf, pal=pals.words if pal_change else None,
                  runs=[(s * 32, b"".join(ks)) for s, ks in runs], nt=nt_ops, cost=cost,
                  load=load, must=must)
        self.frames.append(fr)
        return fr

    def nt_delta(self, old, new, buf):
        base = NT_B if buf else NT_A
        rows, cols, pw = self.rows, self.cols, self.pw
        spans = []
        for r in range(rows):
            o, n = old[r * cols:(r + 1) * cols], new[r * cols:(r + 1) * cols]
            diff = np.nonzero(o != n)[0]
            if len(diff) == 0:
                continue
            spans.append((r, int(diff[0]), int(diff[-1])))
        ops = []
        # merge spans when the gap in VRAM is small (H32 rows are contiguous)
        cur = None
        for r, c0, c1 in spans:
            a0 = (self.top_row + r) * pw + c0
            a1 = (self.top_row + r) * pw + c1
            if cur and (a0 - cur[1]) * 2 <= OP_LINES * MODES[self.mode]["plan"]:
                cur[1] = a1
            else:
                if cur:
                    ops.append(cur)
                cur = [a0, a1]
        if cur:
            ops.append(cur)
        out = []
        full = np.zeros((self.top_row + rows + 1) * pw, np.int64)
        for r in range(rows):
            full[(self.top_row + r) * pw:(self.top_row + r) * pw + cols] = new[r * cols:(r + 1) * cols]
        for a0, a1 in ops:
            data = struct.pack(">%dH" % (a1 - a0 + 1), *(int(v) for v in full[a0:a1 + 1]))
            out.append((base + a0 * 2, data))
        return out

    def render(self):
        p, s = self.disp
        t = self.pals.rgb[p[:, None], self.slot_pix[s]]
        return from_tiles(t, self.rows, self.cols)


# ------------------------------------------------------------------ ROM layout

class Rom:
    def __init__(self, player):
        self.b = bytearray(player)
        self.b += bytes(HDR_ADDR - len(self.b))

    def pos(self):
        return len(self.b)

    def align(self, n):
        while len(self.b) % n:
            self.b.append(0)

    def pad_to(self, a):
        self.b += bytes(a - len(self.b))


def layout_frames(rom, frames, audio, spt, total_ticks, page=BANK):
    """Append frame packets. Returns address of the first one."""
    first = None
    prev_hdr_at = None
    stats = dict(bytes_video=0, bytes_audio=0, bytes_nt=0, bytes_hdr=0)
    addrs = []
    for fi, fr in enumerate(frames):
        t0 = fr["t0"]
        t1 = frames[fi + 1]["t0"] if fi + 1 < len(frames) else total_ticks
        ticks = t1 - t0
        a0, a1 = math.floor(t0 * spt) & ~1, math.floor(t1 * spt) & ~1     # even: the Z80 copies pairs
        aud = audio[a0:a1].tobytes() if a1 > a0 else b""
        if len(aud) < a1 - a0:
            aud += bytes([128]) * (a1 - a0 - len(aud))
        blobs = [(dst, data) for dst, data in fr["nt"]] + list(fr["runs"])
        nblob = len(blobs)
        extra = 0
        while True:
            start = rom.pos()
            nops = nblob + extra
            hdr_len = 28 + 8 * nops + (128 if fr["pal"] else 0)
            # the CPU-read part must not cross a 512 KB bank (128 KB page when streamed)
            if (start % page) + hdr_len > page:
                rom.pad_to(start + page - start % page)
                continue
            p = start + hdr_len
            ops = []
            for dst, data in blobs:
                off = 0
                while off < len(data):
                    room = 0x20000 - (p % 0x20000)
                    n = min(len(data) - off, room)
                    ops.append((p, dst + off, n // 2))
                    p += n
                    off += n
            if len(ops) <= nops:
                break
            extra = len(ops) - nblob
        while len(ops) < nops:          # unused reserved op: zero words
            ops.append((0, 0, 0))
        aud_at = p
        parts = []
        q = aud_at
        rem = len(aud)
        while rem:
            room = 0x8000 - (q % 0x8000)
            n = min(rem, room)
            parts.append((q, n))
            q += n
            rem -= n
        if len(parts) > 2:
            raise RuntimeError("audio chunk too long")
        hdr = bytearray()
        flags = (1 if fr["pal"] else 0) | (2 if fr["buf"] else 0)
        pal_at = start + 28 + 8 * nops if fr["pal"] else 0
        hdr += struct.pack(">IHHHHI", 0, nops, flags, ticks, len(parts), pal_at)
        for k in range(2):
            hdr += struct.pack(">I", parts[k][0] if k < len(parts) else 0)
        for k in range(2):
            hdr += struct.pack(">H", parts[k][1] if k < len(parts) else 0)
        for src, dst, words in ops:
            hdr += struct.pack(">IHH", src, dst, words)
        if fr["pal"]:
            hdr += struct.pack(">64H", *fr["pal"])
        assert len(hdr) == hdr_len
        rom.b += hdr
        for _, data in blobs:
            rom.b += data
        rom.b += aud
        rom.align(2)
        if prev_hdr_at is not None:
            struct.pack_into(">I", rom.b, prev_hdr_at, start)
        else:
            first = start
        prev_hdr_at = start
        addrs.append(start)
        stats["bytes_hdr"] += hdr_len
        stats["bytes_nt"] += sum(len(d) for _, d in fr["nt"])
        stats["bytes_video"] += sum(len(d) for _, d in fr["runs"])
        stats["bytes_audio"] += len(aud)
    return first, stats, addrs


def patch_header(b, title, ssf):
    name = (title.upper().encode("ascii", "replace")[:48]).ljust(48, b" ")
    b[0x100:0x110] = (b"SEGA SSF        " if ssf else b"SEGA MEGA DRIVE ")
    b[0x120:0x150] = name
    b[0x150:0x180] = name
    if len(b) % 2:
        b.append(0)
    struct.pack_into(">I", b, 0x1A4, len(b) - 1)
    s = sum(struct.unpack(">%dH" % ((len(b) - 0x200) // 2), bytes(b[0x200:]))) & 0xFFFF
    struct.pack_into(">H", b, 0x18E, s)


# ------------------------------------------------------------------ main

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("input")
    ap.add_argument("-o", "--output", required=True)
    ap.add_argument("--fps", type=float, default=15, help="target frame rate: 30, 20, 15 (default), 12, 10")
    ap.add_argument("--start", type=float, default=0, help="start time in the input (s)")
    ap.add_argument("--duration", type=float, default=0, help="length to encode (s)")
    ap.add_argument("--mode", choices=["h32", "h40"], default="h32",
                    help="h32 = 256 px wide (default, cheaper), h40 = 320 px wide (sharper)")
    ap.add_argument("--size", help="picture size WxH in pixels (multiples of 8)")
    ap.add_argument("--title", help="title for the title card and ROM header")
    ap.add_argument("--subtitle", help="small line under the title (default: duration and format)")
    ap.add_argument("--no-title-card", action="store_true")
    ap.add_argument("--title-wait", type=float, default=6, help="seconds the title card waits (0 = until START)")
    ap.add_argument("--end", choices=["loop", "title"], default="loop")
    ap.add_argument("--rate", type=float, default=0, help="target data rate in KB/s (default: --max-size or 150)")
    ap.add_argument("--max-size", type=float, default=0, help="fit the ROM into this many MB")
    ap.add_argument("--min-fps", type=float, default=7.5,
                    help="in heavy motion, hold frames down to this rate instead of smearing (0 = never hold)")
    ap.add_argument("--quality", type=float, default=6.0, help="skip tile changes below this error (lower = more detail, bigger)")
    ap.add_argument("--audio", type=int, choices=[13, 10, 8], default=13, help="audio rate in kHz")
    ap.add_argument("--gain", type=float, default=0, help="audio gain in dB after normalising")
    ap.add_argument("--sat", type=float, default=1.1, help="saturation boost")
    ap.add_argument("--vf", help="extra ffmpeg video filter")
    ap.add_argument("--af", help="extra ffmpeg audio filter")
    ap.add_argument("--scene-len", type=float, default=10, help="max seconds per palette set")
    ap.add_argument("--ssf", action="store_true", help="always use the SSF mapper header")
    ap.add_argument("--stream", default="", help="Mega EverDrive PRO streaming: card path of the stream file "
                    "(e.g. VMENU/MDV/ABCD1234.MDV); -o gets a 4 MB launcher ROM, --stream-out the whole stream")
    ap.add_argument("--stream-out", default="", help="where to write the stream file (with --stream)")
    ap.add_argument("--seek-every", type=float, default=5.0,
                    help="seconds between seek points (self-contained frames the player can jump to)")
    ap.add_argument("--chapters", default="", help="chapter start times in seconds, comma separated "
                    "(playlists): each gets a seek point; C / B on the pad jump between them")
    ap.add_argument("--frame-cache", help="keep decoded frames in this file instead of RAM (long films)")
    ap.add_argument("--debug", action="store_true", help="test build: pause screen shows late swaps (L) and max lateness in ticks (D); late swaps flash the border red")
    ap.add_argument("--autopilot", help="test builds: scripted presses 'SECONDS:BUTTON,...' (START, A, B, C, "
                    "LEFT, RIGHT, UP, DOWN; HOLD_LEFT / HOLD_RIGHT keep a direction held until RELEASE)")
    ap.add_argument("--preview", help="directory for preview PNGs (encoder's view of the console output)")
    ap.add_argument("--preview-every", type=float, default=1.0, help="seconds between preview PNGs")
    a = ap.parse_args()

    t_start = time.time()
    player = os.environ.get("VMENU_PLAYER") or os.path.join(ROOT, "build", "player.bin")
    if not os.environ.get("VMENU_PLAYER") and os.path.isdir(os.path.join(ROOT, "src")) and (not os.path.exists(player) or any(
            os.path.getmtime(os.path.join(ROOT, "src", f)) > os.path.getmtime(player)
            for f in os.listdir(os.path.join(ROOT, "src")))):
        subprocess.run(["make", "-s", "-C", ROOT], check=True)
    player = open(player, "rb").read()

    m = MODES[a.mode]
    info = probe(a.input)
    tpf = max(1, min(12, round(TICK_HZ / a.fps)))
    fps_frac = Fraction(MASTER, TICK_MCLK * tpf)
    fps = float(fps_frac)

    # geometry
    sw = m["sw"]
    if a.vf:
        info["aspect"] = filtered_aspect(a.input, a.vf, a.start)
    if a.size:
        W, H = (int(v) for v in a.size.lower().split("x"))
        W, H = min(sw, W // 8 * 8), min(224, H // 8 * 8)
        Hs = H
    else:
        W = sw
        hn = 224 * (4 / 3) / info["aspect"]      # natural height filling the width
        if hn >= 200:
            H = 200 if hn > 208 else int(round(hn / 8) * 8)
            Hs = int(round(min(hn, 224 * 1.2)))
            Hs = max(Hs, H)
        else:
            H = max(64, int(round(hn / 8)) * 8)
            Hs = H
    if W != sw:
        raise SystemExit("width must be the full screen width (%d) in this version" % sw)
    rows, cols = H // 8, W // 8
    top = (224 - H) // 2
    top_row = top // 8
    vscroll = (top_row * 8 - top) & 0x3FF
    letterbox = top >= 9
    if letterbox:
        hint_on = (top - 9) // 8
        hint_off = -(-(top + H - 7) // 8)
        on_line = 8 * hint_on + 7
        off_line = 8 * hint_off + 8
        blank_lines = (262 - off_line) + on_line
    else:
        hint_on = hint_off = 0xFFFF
        on_line, off_line = 0, 0xE0
        blank_lines = 262 - 224
    usable = max(8, blank_lines - 8)       # guard stop + slack per blank
    bw_tick = int(usable * m["plan"] * DMA_MARGIN)

    # audio
    k = {13: 4, 10: 5, 8: 6}[a.audio]
    spt = Fraction(TICK_MCLK, 1008 * k)
    arate = MASTER / (1008 * k)
    n = 1024 - k
    ta_hi, ta_lo = n >> 2, n & 3

    log(f"input: {info['w']}x{info['h']} aspect {info['aspect']:.3f}, {info['duration']:.1f}s,"
        f" audio {'yes' if info['has_audio'] else 'no'}")
    log(f"output: {a.mode.upper()} {W}x{H} (lines {top}-{top + H - 1}), {fps:.3f} fps (every {tpf} ticks),"
        f" audio {arate:.0f} Hz, DMA ~{bw_tick} B/tick ({blank_lines} blank lines)")

    global FRAME_CACHE
    FRAME_CACHE = a.frame_cache
    frames = read_video(a.input, a.start, a.duration, fps_frac, W, H, Hs, a.sat, a.vf)
    nfr = len(frames)
    total_ticks = nfr * tpf
    dur_s = total_ticks / TICK_HZ
    audio_f = read_audio(a.input, a.start, a.duration, round(arate), info["has_audio"], a.af)
    n_need = math.floor(total_ticks * spt) + 1
    if len(audio_f) < n_need + 400:
        audio_f = np.concatenate([audio_f, np.zeros(n_need + 400 - len(audio_f), np.float32)])
    # the Z80's ring buffer delays audio by ~8 ms; start the audio that much later
    lead = int(round(AUDIO_LATENCY_MS / 1000 * arate))
    audio = audio_to_u8(audio_f[lead:lead + n_need], a.gain)
    if len(audio) < n_need:
        audio = np.concatenate([audio, np.full(n_need - len(audio), 128, np.uint8)])
    log(f"decoded {nfr} frames ({dur_s:.2f}s), {len(audio)} audio samples")

    # data rate
    fixed_est = 0x10000 + 64 * 1024
    if a.rate:
        rate = a.rate * 1024
    elif a.max_size:
        rate = (a.max_size * 1024 * 1024 * 0.97 - fixed_est) / dur_s
    else:
        rate = 150 * 1024
    audio_bps = arate
    nt_bps_est = rows * cols * 2 * 0.5 * fps
    tile_rate = max(2048.0, rate - audio_bps - nt_bps_est - 40 * fps)
    log(f"target {rate / 1024:.0f} KB/s total -> ~{tile_rate / 1024:.0f} KB/s for new tiles")

    # scenes: new palettes at hard cuts, after --scene-len seconds, or when the
    # current palettes stop fitting the picture (a pan into new colours, a fade)
    cuts = hard_cuts(frames)
    log(f"{len(cuts)} hard cuts")
    rng = np.random.default_rng(7)

    def sample_tiles(fi, n=256):
        t = to_tiles(frames[fi].astype(np.float32))
        return t[rng.choice(len(t), min(n, len(t)), replace=False)]

    def palettes_for(fi):
        end = next((c for c in cuts if c > fi), nfr)
        end = min(end, fi + int(a.scene_len * fps))
        pick = np.linspace(fi, end - 1, min(10, end - fi)).round().astype(int)
        sample = np.concatenate([to_tiles(frames[j].astype(np.float32)) for j in pick])
        if len(sample) > 3000:
            sample = sample[rng.choice(len(sample), 3000, replace=False)]
        return build_palettes(sample)

    enc = Encoder(a.mode, rows, cols, top_row, bw_tick, tile_rate, a.quality)
    enc.tpf = tpf
    enc.max_hold = max(tpf, int(round(TICK_HZ / a.min_fps))) if a.min_fps > 0 else tpf
    prev_t0 = None
    prev_dir = a.preview
    if prev_dir:
        os.makedirs(prev_dir, exist_ok=True)
    next_prev = 0.0
    pals = None
    scene_at = 0
    base_err = 0.0
    cutset = set(cuts)
    seek_ticks = int(round(a.seek_every * TICK_HZ)) if a.seek_every > 0 else 1 << 30
    last_seek = None                    # t0 of the last seek point
    chap_todo = sorted(int(round(float(x) * TICK_HZ)) for x in a.chapters.split(",") if x.strip() and float(x) > 0)
    chap_mark = False
    for fi in range(nfr):
        new_scene = pals is None or fi in cutset or fi - scene_at >= a.scene_len * fps
        if not new_scene and fi % 3 == 0:
            e = fit_error(sample_tiles(fi), pals)
            if e > max(1.6 * base_err, base_err + 60):
                new_scene = True
        if new_scene:
            pals = palettes_for(fi)
            scene_at = fi
            base_err = fit_error(sample_tiles(fi), pals)
        t0 = fi * tpf
        # seek points: the first frame, every --seek-every seconds, and each
        # new scene at least 1.5 s after the last one
        chap_here = bool(chap_todo) and t0 >= chap_todo[0]
        if chap_here:
            while chap_todo and t0 >= chap_todo[0]:
                chap_todo.pop(0)
        if (chap_here and not enc.seek_pending) or (
                not enc.seek_pending and (last_seek is None or t0 - last_seek >= seek_ticks or
                                          (new_scene and t0 - last_seek >= int(1.5 * TICK_HZ)))):
            enc.seek_reset()
        if chap_here:
            chap_mark = True
        ft = to_tiles(frames[fi].astype(np.float32))
        fr = enc.encode(ft, pals, t0, 0 if prev_t0 is None else t0 - prev_t0, prev_t0 is None)
        if fr is None:
            continue
        fr["seek"] = enc.seek_pending
        if chap_mark and enc.seek_pending:
            fr["chapter"] = True
            chap_mark = False
        if enc.seek_pending:
            enc.seek_pending = False
            last_seek = t0
        prev_t0 = t0
        if prev_dir and t0 / TICK_HZ >= next_prev:
            Image.fromarray(np.clip(enc.render(), 0, 255).astype(np.uint8)).save(
                os.path.join(prev_dir, "f%05d.png" % fi))
            Image.fromarray(frames[fi]).save(os.path.join(prev_dir, "f%05d_src.png" % fi))
            next_prev += a.preview_every
        if fi % 50 == 0:
            log(f"  frame {fi}/{nfr}  tiles/frame so far {enc.stats['tiles'] / max(1, len(enc.frames)):.0f}"
                f"  palette sets {enc.stats['pal_changes']}")

    # title card + overlay
    title = a.title or os.path.splitext(os.path.basename(a.input))[0]
    subtitle = a.subtitle or f"{fmt_time(dur_s)}  ·  {fps:.0f} FPS  ·  {arate / 1000:.1f} KHZ"
    rom = Rom(player)
    hdr_at = rom.pos()
    rom.b += bytes(128)
    ui = make_ui(a.mode, top, H)
    ui_at = rom.pos()
    rom.b += ui
    rom.align(2)
    title_at = 0
    if not a.no_title_card:
        key = frames[min(nfr - 1, nfr // 3)]
        sat = key.reshape(-1, 3).astype(float)
        chroma = sat.max(1) - sat.min(1)
        acc = tuple(int(v) for v in sat[chroma.argmax()]) if chroma.max() > 60 else (90, 180, 255)
        tp, tmap, ttiles, tprev = make_title_card(a.mode, key, title, subtitle, acc)
        title_at = rom.pos()
        tw = MODES[a.mode]["sw"] // 8
        rom.b += struct.pack(">HHHH", len(ttiles), tw, 28, 3)
        rom.b += struct.pack(">64H", *tp.words)
        rom.b += struct.pack(">%dH" % len(tmap), *tmap)
        for t in ttiles:
            rom.b += t
        rom.align(2)
        if prev_dir:
            Image.fromarray(tprev.astype(np.uint8)).resize((tprev.shape[1] * 2, tprev.shape[0] * 2),
                                                          Image.NEAREST).save(os.path.join(prev_dir, "title.png"))
    auto_at = 0
    if a.autopilot:
        btn = {"START": 0x80, "A": 0x40, "B": 0x10, "C": 0x20, "UP": 0x01, "DOWN": 0x02, "LEFT": 0x04,
               "RIGHT": 0x08, "HOLD_LEFT": 0x8004, "HOLD_RIGHT": 0x8008, "RELEASE": 0x8000}
        auto_at = rom.pos()
        for item in a.autopilot.split(","):
            t, b = item.split(":")
            rom.b += struct.pack(">HH", int(float(t) * TICK_HZ), btn[b.strip().upper()])
        rom.b += struct.pack(">HH", 0xFFFF, 0)
    # seek table {u32 packet, u32 tick} in bank 0 (filled in after the layout)
    seek_frames = [i for i, fr in enumerate(enc.frames) if fr.get("seek")]
    rom.align(4)
    seek_at = rom.pos()
    rom.b += bytes(8 * len(seek_frames))
    chap_frames = [0] + [i for i, fr in enumerate(enc.frames) if fr.get("chapter")] if a.chapters else []
    chap_at = 0
    if chap_frames:
        chap_at = rom.pos()             # u32 tick per chapter (the first is 0)
        rom.b += b"".join(struct.pack(">I", enc.frames[i]["t0"]) for i in chap_frames)
    spath_at = 0
    if a.stream:
        spath_at = rom.pos()
        rom.b += a.stream.encode("ascii") + b"\0"
        rom.align(4)
    if rom.pos() > BANK:
        raise SystemExit("bank 0 overflow (title card + seek table)")
    first, lst, addrs = layout_frames(rom, enc.frames, audio, spt, total_ticks, 0x20000 if a.stream else BANK)
    for k, i in enumerate(seek_frames):
        struct.pack_into(">II", rom.b, seek_at + 8 * k, addrs[i], enc.frames[i]["t0"])
    lst["seek_points"] = len(seek_frames)
    lst["chapters"] = [round(enc.frames[i]["t0"] / TICK_HZ, 2) for i in chap_frames]
    lst["seek_frame_bytes"] = sum(enc.frames[i]["cost"] for i in seek_frames)
    size = rom.pos()
    stream = bool(a.stream) and size > 0x200000
    ssf = (a.ssf or size > 0x400000) and not stream
    if stream:
        rom.align(BANK)
    if ssf:
        rom.align(BANK)
        if rom.pos() > 0x2000000:
            raise SystemExit("ROM too large for the SSF mapper (32 MB)")
    nbanks = (rom.pos() + BANK - 1) // BANK
    flags = (1 if a.mode == "h40" else 0) | (2 if ssf else 0) | (4 if letterbox else 0) | \
            (8 if a.end == "title" else 0) | (16 if a.debug else 0) | (32 if stream else 0)
    hdr = struct.pack(">IHHII", 0x4D445632, flags, nbanks, len(enc.frames), first)    # 'MDV2'
    hdr += struct.pack(">9H", hint_on & 0xFFFF, hint_off & 0xFFFF, vscroll, on_line, off_line, m["plan"],
                       ta_hi, ta_lo, int(a.title_wait * TICK_HZ))
    hdr += struct.pack(">III", title_at, ui_at, total_ticks)
    hdr += struct.pack(">5H", round(arate), spt.numerator, spt.denominator, top, H)
    hdr += struct.pack(">I", auto_at)
    hdr += struct.pack(">IH", seek_at, len(seek_frames))
    hdr += struct.pack(">I", spath_at if stream else 0)
    hdr += struct.pack(">IH", chap_at, len(chap_frames))
    assert len(hdr) <= 128
    rom.b[hdr_at:hdr_at + len(hdr)] = hdr
    if stream:
        full = bytes(rom.b)
        os.makedirs(os.path.dirname(os.path.abspath(a.stream_out)), exist_ok=True)
        open(a.stream_out, "wb").write(full)
        rom.b = bytearray(full[:0x200000])
    patch_header(rom.b, title, ssf)
    os.makedirs(os.path.dirname(os.path.abspath(a.output)), exist_ok=True)
    open(a.output, "wb").write(rom.b)

    mb = len(rom.b) / 1048576
    per_min = (len(rom.b) - first) / dur_s * 60 / 1048576
    st = enc.stats
    summary = dict(
        output=a.output, rom_mb=round(mb, 3), ssf=ssf, mode=a.mode, width=W, height=H, fps=round(fps, 3),
        ticks_per_frame=tpf, frames_in=nfr, frames_out=len(enc.frames), dropped=st["dropped"], held=st["held"],
        audio_hz=round(arate, 1), duration_s=round(dur_s, 2), mb_per_min=round(per_min, 2),
        kbps_total=round((len(rom.b) - first) / dur_s / 1024, 1),
        new_tiles_per_frame=round(st["tiles"] / max(1, len(enc.frames)), 1),
        ops_per_frame=round(st["ops"] / max(1, len(enc.frames)), 1), gap_tiles=st["gap_tiles"],
        over_budget=st["over"], worst_load=round(st["worst"], 2), retries=st["retries"],
        palette_sets=st["pal_changes"], dma_bytes_per_tick=bw_tick, blank_lines=blank_lines,
        letterbox=letterbox, bytes=lst, encode_s=round(time.time() - t_start, 1))
    log(json.dumps(summary, indent=1))
    if prev_dir:
        json.dump(summary, open(os.path.join(prev_dir, "summary.json"), "w"), indent=1)


if __name__ == "__main__":
    main()
