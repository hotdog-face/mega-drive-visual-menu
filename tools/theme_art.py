#!/usr/bin/env python3
"""Per-game art and details for the menu's themes.

For each game name (the ROM file name without extension, as used for the art's
CRC32 file name) it writes, under OUT/<kind>/<name>.vma:

  full  40x28 tiles, 2 palettes: full-screen gameplay shot (Broadcast)
  sbox  13x18 tiles, 2 palettes: box art (Shapes)
  stkb  box as a tilted die-cut sticker with a hard shadow, 1 palette, transparent (Sticker)
  stks  gameplay shot as a tilted sticker, 1 palette, transparent (Sticker)
  meta  details: year, players, rating, three key colours, developer, genre (all themes)

.vma is the menu's tile picture format (tools/vmart.py). In stkb/stks a map
entry of 0 means "no tile here" (transparent); the menu skips those.

META layout (big-endian): "VMM1", u16 year, u8 players, u8 rating x10 (0 = none),
3 x u16 key colours (Genesis 0000BBB0GGG0RRR0), u8 n + developer, u8 n + genre.

  theme_art.py --out sd/VMENU NAME [NAME ...]      (or --from-dir sd/VMENU/box)
"""
import argparse
import colorsys
import json
import math
import os
import re
import shutil
import struct
import sys
import xml.etree.ElementTree as ET

from PIL import Image, ImageDraw, ImageFilter

sys.path.insert(0, os.path.dirname(__file__))
import fetch_art  # noqa: E402
import vmart  # noqa: E402

LB = os.environ.get("VMENU_LB_XML") or os.path.expanduser("~/Library/Caches/vmenu-launchbox/Metadata.xml")
LB_CACHE = os.path.join(fetch_art.CACHE, "lb_meta.json")
LB_PLATFORMS = {"Sega Genesis", "Sega Mega Drive", "Sega CD", "Sega 32X", "Nintendo Entertainment System",
                "Sega Master System"}
REPO = "Sega_-_Mega_Drive_-_Genesis"


# ------------------------------------------------------------------ metadata
def lb_meta():
    if os.path.exists(LB_CACHE):
        return json.load(open(LB_CACHE))
    out = {}
    for ev, el in ET.iterparse(LB):
        if el.tag == "Game":
            p = el.findtext("Platform")
            n = el.findtext("Name")
            if p in LB_PLATFORMS and n:
                key = fetch_art.norm_title(n.replace(":", " -"))
                rec = {k: el.findtext(k) for k in ("ReleaseDate", "ReleaseYear", "Developer", "Genres",
                                                    "MaxPlayers", "CommunityRating")}
                rec["Platform"] = p
                old = out.get(key)
                if not old or (old["Platform"] not in ("Sega Genesis", "Sega Mega Drive")
                               and p in ("Sega Genesis", "Sega Mega Drive")):
                    out[key] = rec
            el.clear()
    json.dump(out, open(LB_CACHE, "w"))
    return out


def short_genre(g):
    if not g:
        return ""
    parts = [p.strip() for p in g.split(";") if p.strip()]
    nice = {"Platform": "Platformer", "Shooter": "Shooter", "Beat 'em Up": "Beat 'em up", "Role-Playing": "RPG",
            "Fighting": "Fighting", "Sports": "Sports", "Racing": "Racing", "Puzzle": "Puzzle",
            "Action": "Action", "Adventure": "Adventure", "Strategy": "Strategy", "Shoot 'em Up": "Shoot 'em up"}
    return ", ".join(nice.get(p, p) for p in parts[:2])


def key_colours(img, n=3):
    """The art's loudest distinct hues, pushed toward full saturation."""
    small = img.convert("RGB").resize((60, 80))
    buckets = {}
    for c in list(small.getdata()):
        h, s, v = colorsys.rgb_to_hsv(*(x / 255 for x in c))
        if s < 0.45 or v < 0.35:
            continue
        hb = int(h * 12) % 12
        w = s * v
        e = buckets.setdefault(hb, [0, 0, 0, 0])
        e[0] += w; e[1] += h * w; e[2] += s * w; e[3] += v * w
    cols, used = [], []
    for hb, (w, hs, ss, vs) in sorted(buckets.items(), key=lambda kv: -kv[1][0]):
        if any(min(abs(hb - u), 12 - abs(hb - u)) < 2 for u in used):
            continue
        used.append(hb)
        r, g, b = colorsys.hsv_to_rgb(hs / w, min(1, ss / w * 1.15), min(1, vs / w * 1.1))
        cols.append((round(r * 255), round(g * 255), round(b * 255)))
        if len(cols) == n:
            break
    for c in ((255, 200, 0), (0, 120, 255), (255, 60, 40)):
        if len(cols) < n:
            cols.append(c)
    return cols


def make_meta(name, box, lb):
    rec = lb.get(fetch_art.norm_title(name)) or {}
    # --local folders may hold <name>.meta.json (videos, homebrew LaunchBox
    # doesn't know): {"ReleaseDate": "2017", "Developer": "...", "Genre": "..."}
    lm = os.path.join(LOCAL, name + ".meta.json") if LOCAL else ""
    if lm and os.path.exists(lm):
        rec = dict(rec, **json.load(open(lm, encoding="utf-8")))
    year = (rec.get("ReleaseDate") or rec.get("ReleaseYear") or "")[:4]
    year = int(year) if year.isdigit() else 0
    players = int(rec.get("MaxPlayers") or 0) if (rec.get("MaxPlayers") or "").isdigit() else 0
    rating = round(float(rec.get("CommunityRating") or 0) * 10)
    keys = key_colours(box) if box is not None else [(255, 200, 0), (0, 120, 255), (255, 60, 40)]
    dev = (rec.get("Developer") or "").split(";")[0].strip().encode("latin-1", "replace")[:31]
    gen = (rec.get("Genre") or short_genre(rec.get("Genres"))).encode("latin-1", "replace")[:31]
    blob = b"VMM1" + struct.pack(">HBB", year, min(players, 255), min(rating, 255))
    for c in keys[:3]:
        blob += struct.pack(">H", vmart.to_md(c))
    blob += bytes([len(dev)]) + dev + bytes([len(gen)]) + gen
    return blob, bool(rec)


# ------------------------------------------------------------------ pictures
def cover(img, w, h):
    img = img.convert("RGB")
    s = max(w / img.width, h / img.height)
    im = img.resize((max(1, round(img.width * s)), max(1, round(img.height * s))), Image.LANCZOS)
    x, y = (im.width - w) // 2, (im.height - h) // 2
    return im.crop((x, y, x + w, y + h))


def hero(img, hud=24):
    """Full-screen backdrop from a gameplay shot: full width, shifted up so the
    game's own status bar (top ~24 lines in most games) sits under the menu's
    top strip instead of in the middle of the view; the bottom repeats the last
    line (it is under the details band)."""
    img = img.convert("RGB")
    s = 320 / img.width
    im = img.resize((320, max(1, round(img.height * s))), Image.LANCZOS)
    top = round(hud * s)
    out = Image.new("RGB", (320, 224))
    part = im.crop((0, top, 320, min(im.height, top + 224)))
    out.paste(part, (0, 0))
    if part.height < 224:
        edge = part.crop((0, part.height - 1, 320, part.height)).resize((320, 224 - part.height))
        out.paste(edge, (0, part.height))
    return out


def fit_rgba(img, w, h):
    s = min(w / img.width, h / img.height)
    return img.convert("RGBA").resize((max(1, round(img.width * s)), max(1, round(img.height * s))), Image.LANCZOS)


def sticker(img, border=3, angle=0.0, shadow=(5, 5), shadow_col=(0, 0, 0)):
    pad = border + 8
    base = Image.new("RGBA", (img.width + pad * 2, img.height + pad * 2), (0, 0, 0, 0))
    base.alpha_composite(img, (pad, pad))
    a = base.split()[3].point(lambda v: 255 if v > 128 else 0)
    outline = a.filter(ImageFilter.MaxFilter(border * 2 + 1))
    out = Image.new("RGBA", base.size, (0, 0, 0, 0))
    out.paste((255, 255, 255, 255), (0, 0), outline)
    out.alpha_composite(base)
    if angle:
        out = out.rotate(angle, resample=Image.BICUBIC, expand=True)
        out.putalpha(out.split()[3].point(lambda v: 255 if v > 140 else 0))
    sh = Image.new("RGBA", (out.width + shadow[0], out.height + shadow[1]), (0, 0, 0, 0))
    sh.paste(shadow_col + (255,), shadow, out.split()[3])
    sh.alpha_composite(out)
    bbox = sh.getbbox()
    return sh.crop(bbox)


def convert_rgba(img, npal=1, dither=True):
    """Like vmart.convert, but keeps transparency: alpha < 128 -> colour 0, and
    tiles with no visible pixel get map entry 0."""
    wt, ht = (img.width + 7) // 8, (img.height + 7) // 8
    canvas = Image.new("RGBA", (wt * 8, ht * 8), (0, 0, 0, 0))
    canvas.alpha_composite(img)
    px = canvas.load()
    tiles, keys = [], []
    for ty in range(ht):
        for tx in range(wt):
            t = [None if px[tx * 8 + x, ty * 8 + y][3] < 128 else px[tx * 8 + x, ty * 8 + y][:3]
                 for y in range(8) for x in range(8)]
            tiles.append(t)
    solid = [[p for p in t if p] for t in tiles]
    used = [i for i, s in enumerate(solid) if s]
    groups = vmart.kmeans_tiles([solid[i] for i in used], npal) if npal > 1 else [0] * len(used)
    pals = []
    for g in range(npal):
        px_all = [p for k, i in enumerate(used) if groups[k] == g for p in solid[i]]
        pals.append([(0, 0, 0)] + vmart.quantize(px_all, 15))
    out_tiles, tmap, uniq = [], [], {}
    for i, t in enumerate(tiles):
        if not solid[i]:
            tmap.append(0)
            continue
        best = None
        for g, pal in enumerate(pals):
            err, idx = 0, []
            for j, p in enumerate(t):
                if p is None:
                    idx.append(0)
                    continue
                q = p
                if dither:
                    d = (vmart.BAYER[(j // 8 % 4) * 4 + j % 4] - 7.5) * 2.2
                    q = (p[0] + d, p[1] + d, p[2] + d)
                k = min(range(1, len(pal)), key=lambda k: vmart.dist(q, pal[k])) if len(pal) > 1 else 0
                idx.append(k)
                err += vmart.dist(p, pal[k])
            if best is None or err < best[0]:
                best = (err, g, idx)
        data = bytearray()
        for r in range(8):
            for x in range(0, 8, 2):
                data.append((best[2][r * 8 + x] << 4) | best[2][r * 8 + x + 1])
        key = bytes(data)
        if key not in uniq:
            uniq[key] = len(out_tiles) + 1          # tile numbers start at 1; 0 = empty
            out_tiles.append(key)
        tmap.append((best[1] << 13) | uniq[key])
    blob = bytearray(b"VMA1") + bytes([wt, ht, npal, 1])   # reserved byte 1 = sparse map
    for g in range(3):
        p = (pals[g] if g < npal else [(0, 0, 0)])
        p = (p + [(0, 0, 0)] * 16)[:16]
        for c in p:
            blob += struct.pack(">H", vmart.to_md(c))
    for m in tmap:
        blob += struct.pack(">H", m)
    blob += bytes(32)                                       # tile 0 (empty) so numbering matches
    for t in out_tiles:
        blob += t
    return bytes(blob)


LOCAL = None     # --local DIR: <name>.box.png / <name>.snap.png for things with no libretro art


def source(kind_dir, name, repo):
    if LOCAL:
        for suffix in ((".box.png",) if kind_dir == "Named_Boxarts" else (".snap.png",)):
            p = os.path.join(LOCAL, name + suffix)
            if os.path.exists(p):
                return Image.open(p).convert("RGBA")
    data = fetch_art.fetch(repo, kind_dir, name)
    if not data:
        alt = fetch_art.fuzzy_name(repo, kind_dir, name)
        data = fetch_art.fetch(repo, kind_dir, alt) if alt and alt != name else None
    if not data:
        return None
    import io
    return Image.open(io.BytesIO(data)).convert("RGBA")


def repo_for(name):
    """The libretro system whose cached box art has this name (--repo auto)."""
    want = fetch_art.libretro_name(name) + ".png"
    for repo in dict.fromkeys(fetch_art.SYSTEMS.values()):
        if os.path.exists(os.path.join(fetch_art.CACHE, repo, "Named_Boxarts", want)):
            return repo
    return REPO


def do_game(name, out, lb, repo=REPO, force=False):
    made = []

    def want(kind):
        return force or not os.path.exists(os.path.join(out, kind, name + ".vma"))

    def save(kind, blob):
        d = os.path.join(out, kind)
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, name + ".vma.tmp"), "wb") as f:
            f.write(blob)
        os.replace(os.path.join(d, name + ".vma.tmp"), os.path.join(d, name + ".vma"))
        made.append(kind)

    box = source("Named_Boxarts", name, repo)
    if box is not None and LOCAL and os.path.exists(os.path.join(LOCAL, name + ".box.png")) and want("box"):
        kd, (w, h) = fetch_art.KINDS["box"]
        blob, _ = vmart.convert(box, w, h)
        save("box", blob)              # the list themes' box (fetch_art.py makes it otherwise)
    snap = source("Named_Snaps", name, repo)
    if want("meta"):
        blob, found = make_meta(name, box, lb)
        save("meta", blob)
    if snap is not None and want("full"):
        blob, _ = vmart.convert(hero(snap), 40, 28, npal=2)
        save("full", blob)
    if box is not None and want("sbox"):
        blob, _ = vmart.convert(box, 13, 18, npal=2)
        save("sbox", blob)
    if box is not None and want("stkb"):
        hot = (255, 40, 150)
        save("stkb", convert_rgba(sticker(fit_rgba(box, 116, 160), angle=-4, shadow=(6, 6), shadow_col=hot)))
    if snap is not None and want("stks"):
        s = cover(snap, 128, 96).convert("RGBA")
        save("stks", convert_rgba(sticker(s, angle=4, shadow=(5, 5))))
    return made


def tree_from(src):
    """Folder tree of an SD card root, or of a demo tree.txt (one game path a line)."""
    import mkindex
    if os.path.isdir(src):
        return mkindex.walk(src)
    tree = {"/": []}
    for line in open(src, encoding="utf-8"):
        parts = line.strip().strip("/").split("/")
        if parts == [""]:
            continue
        for i in range(len(parts)):
            parent = "/" + "/".join(parts[:i]) if i else "/"
            e = (parts[i], i < len(parts) - 1)
            if e not in tree.setdefault(parent, []):
                tree[parent].append(e)
    return tree


def do_folders(src, out):
    """Folders get the art of games inside them (a folder isn't a game, so no
    META): the first game with a gameplay shot gives FULL, SBOX and STKB, the
    second one STKS, so the sticker screen shows two different games."""
    import mkindex
    listed = mkindex.build(tree_from(src))

    def games(path, depth=0):
        if depth > 4 or path not in listed:
            return
        rows = listed[path][1]
        for is_dir, name, link in rows:
            if not is_dir:
                yield os.path.splitext(name)[0]
        for is_dir, name, link in rows:
            if is_dir:
                yield from games(mkindex.join(path, name), depth + 1)

    def has(kind, n):
        return os.path.exists(os.path.join(out, kind, n + ".vma"))

    done = 0
    for path, (raw, rows) in listed.items():
        for is_dir, name, link in rows:
            if not is_dir:
                continue
            picks = []
            for g in games(mkindex.join(path, name)):
                if has("full", g) and has("sbox", g):
                    picks.append(g)
                if len(picks) == 2:
                    break
            if not picks:
                continue
            a, b = picks[0], picks[-1]
            for kind, g in (("full", a), ("sbox", a), ("stkb", a), ("stks", b)):
                if has(kind, g) and g != name:
                    shutil.copyfile(os.path.join(out, kind, g + ".vma"), os.path.join(out, kind, name + ".vma"))
            done += 1
    print(f"art for {done} folders", file=sys.stderr)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", required=True)
    ap.add_argument("--from-dir", help="take game names from the .vma files in this folder")
    ap.add_argument("--repo", default=REPO, help='libretro system, or "auto" (the one with cached art)')
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--folders", help="after the games, give folders art from the games inside: "
                    "an SD card root or a tree.txt")
    ap.add_argument("names", nargs="*")
    ap.add_argument("--local", help="folder of <name>.box.png / <name>.snap.png to use first")
    a = ap.parse_args()
    global LOCAL
    LOCAL = a.local
    names = list(a.names)
    if a.from_dir:
        names += sorted(fn[:-4] for fn in os.listdir(a.from_dir) if fn.endswith(".vma"))
    lb = lb_meta()
    for n in names:
        made = do_game(n, a.out, lb, repo_for(n) if a.repo == "auto" else a.repo, a.force)
        print(n, made, flush=True)
    if a.folders:
        do_folders(a.folders, a.out)


if __name__ == "__main__":
    main()
