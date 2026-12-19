#!/usr/bin/env python3
"""Convert a picture into a Genesis/Mega Drive tile image (.vma) for the visual menu.

The image is fitted into W x H tiles (8x8 px each) and drawn with up to three
15-colour palettes. Every tile picks the palette that suits it best, so a box
can show up to 45 colours. Colours are snapped to the console's 9-bit colour
space (3 bits per channel).

.vma layout (all big-endian, the 68000's byte order):
  0   4  magic "VMA1"
  4   1  width in tiles
  5   1  height in tiles
  6   1  number of palettes used (1..3)
  7   1  reserved (0)
  8  96  3 palettes x 16 colours, Genesis format 0000BBB0GGG0RRR0
 104  w*h*2  tile map: bits 13-14 palette (0..2, menu adds its base), bits 0-10 tile index
 ...  n*32 unique tiles, 4 bits per pixel
"""
import argparse
import struct
import sys

from PIL import Image

# Approximate output levels of the VDP's 3-bit DAC.
LEVELS = [0, 52, 87, 116, 144, 172, 206, 255]


def snap(v):
    return min(range(8), key=lambda i: abs(LEVELS[i] - v))


def to_md(rgb):
    r, g, b = (snap(c) for c in rgb)
    return (b << 9) | (g << 5) | (r << 1)


def md_to_rgb(c):
    return (LEVELS[(c >> 1) & 7], LEVELS[(c >> 5) & 7], LEVELS[(c >> 9) & 7])


def dist(a, b):
    # Weighted RGB distance, close enough to perceptual for 512 colours.
    dr, dg, db = a[0] - b[0], a[1] - b[1], a[2] - b[2]
    return 2 * dr * dr + 4 * dg * dg + 3 * db * db


def fit(img, wt, ht, bg):
    """Scale to fit wt x ht tiles, keep aspect, centre on bg."""
    W, H = wt * 8, ht * 8
    img = img.convert("RGBA")
    s = min(W / img.width, H / img.height)
    nw, nh = max(1, round(img.width * s)), max(1, round(img.height * s))
    img = img.resize((nw, nh), Image.LANCZOS)
    canvas = Image.new("RGBA", (W, H), bg + (255,))
    canvas.alpha_composite(img, ((W - nw) // 2, (H - nh) // 2))
    return canvas.convert("RGB")


def quantize(pixels, n):
    """Pick n Genesis colours for a list of RGB pixels."""
    if not pixels:
        return [(0, 0, 0)]
    im = Image.new("RGB", (len(pixels), 1))
    im.putdata(pixels)
    q = im.quantize(colors=n, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    pal = q.getpalette()[: 3 * n]
    cols = []
    for i in range(0, len(pal), 3):
        c = md_to_rgb(to_md(pal[i:i + 3]))
        if c not in cols:
            cols.append(c)
    return cols


def kmeans_tiles(tiles, k, iters=8):
    """Group tiles by colour so each group can share one palette."""
    feats = []
    for t in tiles:
        n = len(t)
        feats.append(tuple(sum(p[i] for p in t) / n for i in range(3)))
    # Seed with tiles spread across brightness.
    order = sorted(range(len(feats)), key=lambda i: sum(feats[i]))
    cents = [feats[order[(j * (len(order) - 1)) // max(1, k - 1)]] for j in range(k)]
    assign = [0] * len(tiles)
    for _ in range(iters):
        for i, f in enumerate(feats):
            assign[i] = min(range(k), key=lambda j: dist(f, cents[j]))
        for j in range(k):
            members = [feats[i] for i in range(len(feats)) if assign[i] == j]
            if members:
                cents[j] = tuple(sum(m[c] for m in members) / len(members) for c in range(3))
    return assign


def convert(img, wt, ht, npal=3, bg=(0, 0, 0), dither=True):
    rgb = fit(img, wt, ht, bg)
    px = rgb.load()
    tiles = []
    for ty in range(ht):
        for tx in range(wt):
            tiles.append([px[tx * 8 + x, ty * 8 + y] for y in range(8) for x in range(8)])

    # Index 0 of every palette is transparent on the Genesis; the menu fills the
    # backdrop with bg, so colour 0 = bg and 15 free colours per palette.
    groups = kmeans_tiles(tiles, npal)
    pals = []
    for g in range(npal):
        members = [p for i, t in enumerate(tiles) if groups[i] == g for p in t]
        cols = quantize(members, 15)
        pals.append([md_to_rgb(to_md(bg))] + cols)

    # Re-pick each tile's palette by actual error, then dither inside the tile.
    out_tiles, tmap, uniq = [], [], {}
    preview = Image.new("RGB", (wt * 8, ht * 8))
    pp = preview.load()
    for i, t in enumerate(tiles):
        best, best_err, best_idx = 0, None, None
        for g, pal in enumerate(pals):
            err, idx = tile_err(t, pal, dither)
            if best_err is None or err < best_err:
                best, best_err, best_idx = g, err, idx
        data = bytearray()
        for row in range(8):
            for x in range(0, 8, 2):
                data.append((best_idx[row * 8 + x] << 4) | best_idx[row * 8 + x + 1])
        key = bytes(data)
        if key not in uniq:
            uniq[key] = len(out_tiles)
            out_tiles.append(key)
        tmap.append((best << 13) | uniq[key])
        tx, ty = i % wt, i // wt
        for j, ci in enumerate(best_idx):
            pp[tx * 8 + j % 8, ty * 8 + j // 8] = pals[best][ci]

    blob = bytearray(b"VMA1")
    blob += bytes([wt, ht, npal, 0])
    for g in range(3):
        pal = pals[g] if g < npal else [(0, 0, 0)]
        pal = (pal + [(0, 0, 0)] * 16)[:16]
        for c in pal:
            blob += struct.pack(">H", to_md(c))
    for m in tmap:
        blob += struct.pack(">H", m)
    for t in out_tiles:
        blob += t
    return bytes(blob), preview


BAYER = [0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5]


def tile_err(t, pal, dither):
    err, idx = 0, []
    for j, p in enumerate(t):
        if dither:
            # Small ordered dither hides the 3-bit banding without much noise.
            d = (BAYER[(j // 8 % 4) * 4 + j % 4] - 7.5) * 2.2
            q = (p[0] + d, p[1] + d, p[2] + d)
        else:
            q = p
        best = min(range(1, len(pal)), key=lambda k: dist(q, pal[k])) if len(pal) > 1 else 0
        idx.append(best)
        err += dist(p, pal[best])
    return err, idx


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("src")
    ap.add_argument("dst")
    ap.add_argument("--tiles", default="15x20", help="WxH in 8px tiles (box: 15x20, snap: 15x11)")
    ap.add_argument("--preview", help="also write a PNG of how it will look on the console")
    ap.add_argument("--no-dither", action="store_true")
    a = ap.parse_args()
    wt, ht = (int(v) for v in a.tiles.lower().split("x"))
    blob, prev = convert(Image.open(a.src), wt, ht, dither=not a.no_dither)
    with open(a.dst, "wb") as f:
        f.write(blob)
    if a.preview:
        prev.resize((prev.width * 3, prev.height * 3), Image.NEAREST).save(a.preview)
    print(f"{a.dst}: {len(blob)} bytes, {(len(blob) - 104 - wt * ht * 2) // 32} tiles", file=sys.stderr)


if __name__ == "__main__":
    main()
