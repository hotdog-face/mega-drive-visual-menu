#!/usr/bin/env python3
"""Boot intro art: the user's Mega Drive logos (assets/intro/) -> src/intro_gfx.c/.h.

The 1988 square logo is rebuilt for the 320x224 screen: a red field top-left and
a green field bottom-right with crisp 2:1 pixel diagonals (drawn at run time from
21 edge tiles each), the MD mark (assets/intro/md_mark.webp) turned to the same
angle on the white band, and "SEGA" in the green field.

Every source pixel is first classified into flat labels (M, D stem, the 7 pieces
of the D's bowl, wordmark), then the mark is resampled at screen resolution with
4x4 supersampling and a majority vote, so edges are crisp and there are no
in-between colours. Plane A colour index = label:
  1 M (red)  2 D stem (green)  3..9 bowl pieces in sweep order  10 wordmark (black)
Writes a preview to assets/intro/preview.png.

usage: tools/intro_art.py [src/intro_gfx.c]
"""
import math, os, sys
import numpy as np
from PIL import Image
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ASSETS = os.path.join(ROOT, "assets", "intro")

W, H = 320, 224
R_FIELD, G_FIELD = 230, 500         # red: X+2Y < R_FIELD; green: X+2Y >= G_FIELD
SCALE = 0.27                        # mark: 700 px source -> ~189 px
THETA = math.atan2(1, 2)            # the 2:1 diagonal, 26.57 degrees
CX, CY = 160, 101                   # mark centre on the band
SLANT = 0.42                        # italic lean of the wordmark (dx per -dy), for the wipe
SEGA_W = 62                         # SEGA width on screen

RED, GREEN, BLACK = (7, 1, 1), (0, 3, 1), (0, 0, 0)     # Mega Drive 0-7 levels


def classify():
    a = np.array(Image.open(os.path.join(ASSETS, "md_mark.webp")).convert("RGBA")).astype(int)
    r, g, b, al = a[..., 0], a[..., 1], a[..., 2], a[..., 3]
    op = al > 128
    red = op & (r > 150) & (g < 120)
    grn = op & (g > r + 30)
    blk = op & ~red & ~grn & (r < 140) & (g < 140) & (b < 140)
    lab = np.zeros(r.shape, np.uint8)
    lab[red] = 1
    blk_rows = np.where(blk.any(1))[0]
    lab[blk] = 10
    comps, n = ndimage.label(grn)
    objs = ndimage.find_objects(comps)
    big = [(i + 1, s) for i, s in enumerate(objs) if (comps[s] == i + 1).sum() > 500]
    big.sort(key=lambda t: t[1][1].start)          # left to right: stem first
    stem = big[0][0]
    lab[comps == stem] = 2
    bowl = big[1:]
    # bars: by their top-left reach, top (near the stem) first; the solid arc last
    bowl.sort(key=lambda t: (t[1][0].stop - t[1][0].start > 100, t[1][1].start))
    assert len(bowl) == 7, len(bowl)
    for k, (i, s) in enumerate(bowl):
        lab[comps == i] = 3 + k
    # leftover green specks (antialiasing): nearest piece
    rest = grn & (lab == 0)
    if rest.any():
        idx = ndimage.distance_transform_edt(lab == 0, return_distances=False, return_indices=True)
        lab[rest] = lab[idx[0][rest], idx[1][rest]]
    ys, xs = np.nonzero(lab)
    return lab, (xs.min() + xs.max() + 1) / 2, (ys.min() + ys.max() + 1) / 2


def render_mark(lab, scx, scy):
    """Label image at screen resolution (H x W)."""
    c, s = math.cos(THETA), math.sin(THETA)
    out = np.zeros((H, W), np.uint8)
    sub = (np.arange(4) + 0.5) / 4
    X, Y = np.meshgrid(np.arange(W), np.arange(H))
    votes = np.zeros((11, H, W), np.int16)
    for oy in sub:
        for ox in sub:
            dx, dy = X + ox - CX, Y + oy - CY
            u = (dx * c - dy * s) / SCALE + scx
            v = (dx * s + dy * c) / SCALE + scy
            ui, vi = np.floor(u).astype(int), np.floor(v).astype(int)
            ok = (ui >= 0) & (vi >= 0) & (ui < lab.shape[1]) & (vi < lab.shape[0])
            L = np.zeros((H, W), np.uint8)
            L[ok] = lab[vi[ok], ui[ok]]
            for k in range(11):
                votes[k] += L == k
    out = votes.argmax(0).astype(np.uint8)
    return out


def wipe_coeffs(mark):
    """val = (A*X + B*Y + C) >> 8, 0..255 over the wordmark, along the text with its italic lean."""
    c, s = math.cos(THETA), math.sin(THETA)
    ys, xs = np.nonzero(mark == 10)
    dx, dy = xs - CX, ys - CY
    u = dx * c - dy * s
    v = dx * s + dy * c
    w = u + SLANT * v                    # constant along a leaning letter stem
    lo, hi = w.min(), w.max()
    k = 254 / (hi - lo)
    # w = dx*(c + SLANT*s) + dy*(SLANT*c - s)
    A = round((c + SLANT * s) * k * 256)
    B = round((SLANT * c - s) * k * 256)
    C = round((-(CX * (c + SLANT * s) + CY * (SLANT * c - s)) - lo) * k * 256) + 128
    return A, B, C


def sega():
    im = np.array(Image.open(os.path.join(ASSETS, "md_square.png")).convert("RGB")).astype(int)
    white = (im.min(2) > 200)
    region = white[235:290, 120:280]     # SEGA (and the (R)) in the green field
    comps, n = ndimage.label(region)
    objs = ndimage.find_objects(comps)
    keep = np.zeros_like(region)
    for i, sl in enumerate(objs):
        if (comps[sl] == i + 1).sum() > 60:         # the letters; drops the small (R)
            keep |= comps == i + 1
    ys, xs = np.nonzero(keep)
    crop = keep[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
    sh = round(crop.shape[0] * SEGA_W / crop.shape[1])
    img = Image.fromarray((crop * 255).astype(np.uint8)).resize((SEGA_W * 4, sh * 4), Image.LANCZOS)
    big = np.array(img) > 127
    small = big.reshape(sh, 4, SEGA_W, 4).mean((1, 3)) >= 0.5
    return small


JP_G, JP_CW, JP_CH = 700, 9, 5


def jp_corner():
    """The JP theme's bottom-right corner: the green field (X+2Y >= JP_G) with white
    rays fanning from the screen corner, like the D's sunburst. Colour 9 = green, 5 = white."""
    x0, y0 = (40 - JP_CW) * 8, (28 - JP_CH) * 8
    px = np.zeros((JP_CH * 8, JP_CW * 8), np.uint8)
    for y in range(JP_CH * 8):
        for x in range(JP_CW * 8):
            X, Y = x0 + x, y0 + y
            if X + 2 * Y < JP_G:
                continue
            dx, dy = 320 - X - 0.5, 224 - Y - 0.5
            a = math.degrees(math.atan2(dy, dx))          # 0 = to the left, 90 = up
            r = math.hypot(dx, dy)
            gap = r > 16 and (a % 13) < 4.5 and a > 6
            px[y, x] = 5 if gap else 9
    tiles, index, mp = [], {}, []
    for ty in range(JP_CH):
        for tx in range(JP_CW):
            t = px[ty * 8:ty * 8 + 8, tx * 8:tx * 8 + 8]
            if not t.any():
                mp.append(0)
            elif (t == 9).all():
                mp.append(1)
            else:
                b = tile_bytes(t)
                if b not in index:
                    index[b] = len(tiles)
                    tiles.append(b)
                mp.append(2 + index[b])
    rgb = {0: (255, 255, 255), 5: (255, 255, 255), 9: (0, 109, 36)}
    im = np.array([[rgb[v] for v in row] for row in px], np.uint8)
    Image.fromarray(im).resize((JP_CW * 32, JP_CH * 32), Image.NEAREST).save(os.path.join(ASSETS, "jp_corner.png"))
    return tiles, mp


def tile_bytes(px):
    """8x8 array of nibbles -> 32 bytes."""
    out = bytearray()
    for y in range(8):
        for x in range(0, 8, 2):
            out.append((int(px[y, x]) << 4) | int(px[y, x + 1]))
    return bytes(out)


def main():
    out_c = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "src", "intro_gfx.c")
    lab, scx, scy = classify()
    mark = render_mark(lab, scx, scy)
    s = X2Y = None
    Xs, Ys = np.meshgrid(np.arange(W), np.arange(H))
    X2Y = Xs + 2 * Ys
    ys, xs = np.nonzero(mark)
    lo, hi = X2Y[ys, xs].min(), X2Y[ys, xs].max()
    print(f"mark X+2Y {lo}..{hi} (band {R_FIELD}..{G_FIELD}), bbox x {xs.min()}-{xs.max()} y {ys.min()}-{ys.max()}")
    assert lo > R_FIELD + 4 and hi < G_FIELD - 4, "mark leaves the white band"

    # ---- plane A tiles of the mark (wordmark tiles are never shared: they get wiped per position)
    tx0, ty0 = xs.min() // 8, ys.min() // 8
    tx1, ty1 = xs.max() // 8 + 1, ys.max() // 8 + 1
    mw, mh = tx1 - tx0, ty1 - ty0
    tiles, index, mp = [], {}, []
    words = []                      # (tile number, tx, ty)
    for ty in range(ty0, ty1):
        for tx in range(tx0, tx1):
            px = mark[ty * 8:ty * 8 + 8, tx * 8:tx * 8 + 8]
            if not px.any():
                mp.append(0)
                continue
            b = tile_bytes(px)
            if (px == 10).any():
                tiles.append(b)
                words.append((len(tiles) - 1, tx, ty))
                mp.append(len(tiles))
                continue
            if b not in index:
                tiles.append(b)
                index[b] = len(tiles) - 1
            mp.append(index[b] + 1)
    A, B, C = wipe_coeffs(mark)
    wl = []
    for t, tx, ty in words:
        vals = [(A * (tx * 8 + x) + B * (ty * 8 + y) + C) >> 8
                for y in range(8) for x in range(8) if mark[ty * 8 + y, tx * 8 + x] == 10]
        wl.append((t, tx, ty, max(0, min(vals)), min(255, max(vals))))

    def bbox(label):
        yy, xx = np.nonzero(mark == label)
        return xx.min() // 8, yy.min() // 8, xx.max() // 8 + 1 - xx.min() // 8, yy.max() // 8 + 1 - yy.min() // 8
    m_box, s_box = bbox(1), bbox(2)

    # ---- SEGA: upright, white on the green field, bottom right, whole tiles
    sg = sega()
    sh, sw = sg.shape
    sx1, sy1 = 39, 27                    # last tile column/row used (exclusive end at 40/28)
    stw, sth = (sw + 7) // 8 + 0, (sh + 7) // 8
    stx, sty = 40 - stw - 1, 28 - sth - 1
    canvas = np.full((sth * 8, stw * 8), 2, np.uint8)
    ox, oy = (stw * 8 - sw) // 2, (sth * 8 - sh) // 2
    canvas[oy:oy + sh, ox:ox + sw][sg] = 3
    assert (stx * 8) + 2 * (sty * 8) >= G_FIELD, "SEGA must sit inside the green field"
    stiles = [tile_bytes(canvas[j * 8:j * 8 + 8, i * 8:i * 8 + 8]) for j in range(sth) for i in range(stw)]

    # ---- preview
    rgb = lambda c: tuple(v * 255 // 7 for v in c)
    pv = np.zeros((H, W, 3), np.uint8) + 255
    pv[X2Y < R_FIELD] = rgb(RED)
    pv[X2Y >= G_FIELD] = rgb(GREEN)
    big = np.zeros((H, W), bool)
    big[sty * 8:sty * 8 + sth * 8, stx * 8:stx * 8 + stw * 8] = canvas == 3
    pv[big] = 255
    for k in range(1, 11):
        pv[mark == k] = rgb(RED if k == 1 else BLACK if k == 10 else GREEN)
    Image.fromarray(pv).resize((W * 3, H * 3), Image.NEAREST).save(os.path.join(ASSETS, "preview.png"))

    def arr(name, data, per=16):
        s = f"const u8 {name}[{len(data)}] __attribute__((aligned(2))) = {{\n"
        for i in range(0, len(data), per):
            s += "    " + ", ".join(f"0x{v:02X}" for v in data[i:i + per]) + ",\n"
        return s + "};\n"

    hdr = f"""/* Generated by tools/intro_art.py from assets/intro/ (the user's Mega Drive logos). */
#ifndef INTRO_GFX_H
#define INTRO_GFX_H
#include "sys.h"
#define IA_R_FIELD {R_FIELD}
#define IA_G_FIELD {G_FIELD}
#define IA_TILES {len(tiles)}
#define IA_X {tx0}
#define IA_Y {ty0}
#define IA_W {mw}
#define IA_H {mh}
#define IA_M_X {m_box[0]}
#define IA_M_Y {m_box[1]}
#define IA_M_W {m_box[2]}
#define IA_M_H {m_box[3]}
#define IA_S_X {s_box[0]}
#define IA_S_Y {s_box[1]}
#define IA_S_W {s_box[2]}
#define IA_S_H {s_box[3]}
#define IA_WORDS {len(wl)}
#define IA_WIPE_A {A}
#define IA_WIPE_B {B}
#define IA_WIPE_C {C}L
#define IA_SEGA_X {stx}
#define IA_SEGA_Y {sty}
#define IA_SEGA_W {stw}
#define IA_SEGA_H {sth}
#define IA_ANGLE_DX 2           /* band direction: 2 right, 1 up */
typedef struct {{ u16 tile; u8 tx, ty, vmin, vmax; }} IaWord;
extern const u8 ia_tiles[];
extern const u16 ia_map[];
extern const IaWord ia_words[];
extern const u8 ia_sega[];
#endif
"""
    src = '/* Generated by tools/intro_art.py from assets/intro/ (the user\'s Mega Drive logos). */\n'
    src += '#include "intro_gfx.h"\n\n'
    src += arr("ia_tiles", b"".join(tiles))
    src += f"const u16 ia_map[{len(mp)}] = {{\n"
    for i in range(0, len(mp), mw):
        src += "    " + ", ".join(str(v) for v in mp[i:i + mw]) + ",\n"
    src += "};\n"
    src += f"const IaWord ia_words[{len(wl)}] = {{\n"
    for t, tx, ty, a, b in wl:
        src += f"    {{{t}, {tx}, {ty}, {a}, {b}}},\n"
    src += "};\n"
    src += arr("ia_sega", b"".join(stiles))
    ctiles, cmap = jp_corner()
    hdr = hdr.replace("#endif\n", f"""/* the JP theme's green corner (th_blackbox.c): {JP_CW} x {JP_CH} cells at ({40 - JP_CW}, {28 - JP_CH}),
 * map entries = 0 (white), 1 (solid green) or 2 + tile */
#define JP_G_FIELD {JP_G}
#define JP_CW {JP_CW}
#define JP_CH {JP_CH}
#define JP_CTILES {len(ctiles)}
extern const u8 jp_corner_tiles[];
extern const u8 jp_corner_map[];
#endif
""")
    src += arr("jp_corner_tiles", b"".join(ctiles))
    src += arr("jp_corner_map", bytes(cmap))
    open(out_c, "w").write(src)
    open(out_c[:-2] + ".h", "w").write(hdr)
    rom = len(tiles) * 32 + len(mp) * 2 + len(wl) * 6 + len(stiles) * 32
    print(f"{out_c}: {len(tiles)} mark tiles ({len(wl)} wordmark), map {mw}x{mh}, "
          f"M box {m_box}, stem box {s_box}, SEGA {stw}x{sth} tiles at {stx},{sty}; ~{rom} bytes of data")


if __name__ == "__main__":
    main()
