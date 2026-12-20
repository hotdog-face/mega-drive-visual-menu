#!/usr/bin/env python3
"""keyart.py: Broadcast backgrounds (and Shapes/Sticker covers) from each game's best official art.

Instead of an upscaled gameplay shot, `full` is made from the LaunchBox games database's key art
("Fanart - Background": official promo/wallpaper art) when a game has a good one, otherwise from the
illustration inside its best box cover (logo, platform band and ratings strip cropped away), composed so
the subject sits in Broadcast's clear window (cols 18-39, rows 2-22). sbox/stkb become that best cover.

  keyart.py match                    card games -> LaunchBox DatabaseID (CACHE/match.json)
  keyart.py fetch                    download the pictures the picks need (CACHE/img-<batch>/)
  keyart.py vision                   text boxes + saliency for every downloaded picture (Apple Vision)
  keyart.py build [--only NAME..]    write full/sbox/stkb (old ones moved to <kind>-old/), cap to 450 tiles
  keyart.py sheet NAME..             old-vs-new contact sheet, as Broadcast shows it -> reports/

CACHE is the NAS folder below (override with VMENU_ART_CACHE). Downloads are untrusted data: only PIL
and Apple Vision read them; run this with python3 -I.
Region rule: Japanese cover first, then European, then US, except the US cover for Sega's own
US-era icons and other games whose US art is the famous one (US_FIRST)."""
import io, json, os, re, struct, subprocess, sys, time, urllib.request, collections, hashlib

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(HERE, "tools"))
import fetch_art, fill_art  # noqa: E402

CACHE = os.environ.get("VMENU_ART_CACHE") or os.path.expanduser("~/Library/Caches/vmenu-keyart")
TREE = os.path.join(HERE, "..", "demo-card", "tree.txt")
LIB = os.path.join(HERE, "sd", "VMENU")
NEW = os.path.join(HERE, "..", "to-card", "VMENU")
SKIP = ("/Not Needed/", "/X-Rated/", "/Videos/", "/Music/", "/5 Tools & Service Test Carts/", "/usb-games/",
        "/Demos/", "/0 Visual Menu")
IMG_URL = "https://images.launchbox-app.com/"
UA = "Mozilla/5.0 (Macintosh) art-fetch/1.0"

EXT_PLAT = {".md": "Sega Genesis", ".bin": "Sega Genesis", ".gen": "Sega Genesis", ".smd": "Sega Genesis",
            ".cue": "Sega CD", ".iso": "Sega CD", ".32x": "Sega 32X", ".sms": "Sega Master System",
            ".nes": "Nintendo Entertainment System", ".fds": "Nintendo Famicom Disk System"}
HACKS = {   # card name start -> the game whose art it uses
    "Sonic 1 Megamix": "Sonic the Hedgehog", "Sonic 3 Complete": "Sonic the Hedgehog 3",
    "Castlevania Bloodlines Enhanced": "Castlevania: Bloodlines",
    "Contra Hard Corps - Hit Points": "Contra: Hard Corps",
    "Dr. Robotnik's Mean Bean Machine DX": "Dr. Robotnik's Mean Bean Machine",
    "Phantasy Star Generation 4": "Phantasy Star IV", "Phantasy Star III - General": "Phantasy Star III: Generations of Doom",
    "Ultimate Mortal Kombat Trilogy": "Ultimate Mortal Kombat 3",
    "Terminator (Sega CD)": "The Terminator", "Silpheed": "Silpheed",
    "Bare Knuckle III DX": "Streets of Rage 3", "Sonic & Knuckles + Sonic": "Sonic & Knuckles",
    "Hokuto no Ken 2 - Perfect": "Last Battle", "Shinobi III Enhancement": "Shinobi III: Return of the Ninja Master",
}


def card_games():
    """{art name: (path, platform)} for every game the menu lists (no folders, no videos/music/tools)."""
    paths = [l.rstrip("\n") for l in open(TREE, encoding="utf-8") if l.strip()]
    out = {}
    for n, (p, is_dir) in fill_art.shown(paths).items():
        if is_dir or any(s in p + "/" for s in SKIP) or p.count("/") == 1 and n == "0 Visual Menu":
            continue
        out[n] = (p, EXT_PLAT.get(os.path.splitext(p)[1].lower(), "Sega Genesis"))
    return out


def load_index():
    return json.load(open(os.path.join(CACHE, "lb_index.json")))


def key(s):
    s = fetch_art.clean_tags(s)
    s = re.sub(r"\s*[\(\[].*", "", s)
    s = re.sub(r"^(.*), (the|a|an)\b", r"\2 \1", s.strip(), flags=re.I)
    return re.sub(r"[^a-z0-9]", "", s.lower().replace("&", "and"))


def match(games, idx):
    by = collections.defaultdict(list)                 # (platform, key) -> ids
    for gid, g in idx["games"].items():
        for nm in [g["n"]] + [a[0] for a in g.get("alt", [])]:
            if nm:
                by[(g["p"], key(nm))].append(gid)
    plats = ["Sega Genesis", "Sega CD", "Sega 32X", "Sega Master System", "Nintendo Entertainment System",
             "Nintendo Famicom Disk System"]
    res, miss = {}, []
    for n, (p, plat) in sorted(games.items()):
        src = next((v for k, v in HACKS.items() if n.startswith(k)), n)
        k = key(src)
        order = [plat] + [q for q in plats if q != plat and (q.startswith("Sega") == plat.startswith("Sega"))]
        hit = None
        for q in order:
            ids = by.get((q, k))
            if ids:
                hit = ids
                break
        if not hit:                                     # "Title - Subtitle" on one side only
            k2 = key(re.split(r" - |: ", src)[0])
            if len(k2) >= 6:
                for q in order:
                    cand = [gid for (pp, kk), ids in by.items() if pp == q and ids and
                            (kk == k2 or (kk.startswith(k) and len(k) >= 8) or (k.startswith(kk) and len(kk) >= 8))
                            for gid in ids]
                    if cand:
                        hit = cand
                        break
        if hit:
            # several entries: the one with the most pictures
            hit = sorted(set(hit), key=lambda g: -len(idx["img"].get(g, [])))
            res[n] = hit[0]
        else:
            miss.append(n)
    return res, miss


def cmd_match():
    games, idx = card_games(), load_index()
    res, miss = match(games, idx)
    json.dump(res, open(os.path.join(CACHE, "match.json"), "w"), indent=0)
    print(f"{len(games)} games, matched {len(res)}, missing {len(miss)}")
    for n in miss:
        print("  MISS", n)
    for n, gid in sorted(res.items()):
        if key(n) != key(idx["games"][gid]["n"]):
            print("  ~", n, "->", idx["games"][gid]["n"], idx["games"][gid]["p"])


REGION = {"Japan": "jp", "Europe": "eu", "United Kingdom": "eu", "Germany": "eu", "France": "eu", "Spain": "eu",
          "Italy": "eu", "Australia": "eu", "North America": "us", "United States": "us", "World": "us", "Canada": "us"}
SAFE = re.compile(r"^[0-9a-fA-F-]{20,}\.(jpg|jpeg|png)$")


def candidates(idx, gid):
    """{"fan": [file, ...], "box": {"jp"|"eu"|"us": file}} (a reconstructed cover beats a scan)."""
    fan, box = [], {}
    for t, r, f in idx["img"].get(gid, []):
        if not SAFE.match(f or ""):
            continue
        if t == "Fanart - Background" and len(fan) < 6:
            fan.append(f)
        elif t in ("Box - Front", "Box - Front - Reconstructed"):
            reg = REGION.get(r, "us" if not r else None)
            if reg and (reg not in box or t.endswith("Reconstructed") and not box[reg][1]):
                box[reg] = (f, t.endswith("Reconstructed"))
    return {"fan": fan, "box": {k: v[0] for k, v in box.items()}}


def img_path(f):
    for d in sorted(os.listdir(CACHE)):
        if d.startswith("img-") and os.path.exists(os.path.join(CACHE, d, f)):
            return os.path.join(CACHE, d, f)
    return None


def cmd_fetch(batch="1", limit="0"):
    """Download every candidate picture not in the cache yet into a new folder CACHE/img-<batch>/."""
    idx, m = load_index(), json.load(open(os.path.join(CACHE, "match.json")))
    want = []
    for gid in sorted(set(m.values())):
        c = candidates(idx, gid)
        want += c["fan"] + list(c["box"].values())
    have = set()
    for d in os.listdir(CACHE):
        if d.startswith("img-"):
            have |= set(os.listdir(os.path.join(CACHE, d)))
    want = [f for f in dict.fromkeys(want) if f not in have]
    if int(limit):
        want = want[:int(limit)]
    out = os.path.join(CACHE, "img-" + batch)
    os.makedirs(out, exist_ok=False)
    print(len(want), "to fetch into", out, flush=True)
    bad = 0
    for i, f in enumerate(want):
        t0 = time.time()
        try:
            req = urllib.request.Request(IMG_URL + f, headers={"User-Agent": UA})
            data = urllib.request.urlopen(req, timeout=60).read()
            open(os.path.join(out, f + ".part"), "wb").write(data)
            os.replace(os.path.join(out, f + ".part"), os.path.join(out, f))
        except Exception as e:
            bad += 1
            print("  fail", f, e, flush=True)
        if i % 100 == 0:
            print(i, flush=True)
        time.sleep(max(0, 0.3 - (time.time() - t0)))
    print("done, failed", bad)


VISION_BIN = os.environ.get("VISION_BIN", os.path.join(os.environ.get("TMPDIR", "/tmp"), "vision_boxes"))


def all_images():
    out = {}
    for d in sorted(os.listdir(CACHE)):
        if d.startswith("img-"):
            for f in os.listdir(os.path.join(CACHE, d)):
                if SAFE.match(f):
                    out[f] = os.path.join(CACHE, d, f)
    return out


def load_vision():
    v = {}
    for fn in sorted(os.listdir(CACHE)):
        if fn.startswith("vision") and fn.endswith(".jsonl"):
            for l in open(os.path.join(CACHE, fn)):
                if l.strip().endswith("}"):
                    r = json.loads(l)
                    v[r["f"]] = r
    return v


def cmd_vision(part="0/1"):
    """Apple Vision (tools/vision_boxes.swift, built to $VISION_BIN) on every picture not analysed yet."""
    if not os.path.exists(VISION_BIN):
        subprocess.run(["swiftc", "-O", os.path.join(HERE, "tools", "vision_boxes.swift"), "-o", VISION_BIN], check=True)
    done, imgs = load_vision(), all_images()
    i_, n_ = (int(x) for x in part.split("/"))
    todo = [p for j, (f, p) in enumerate(sorted(imgs.items())) if f not in done and j % n_ == i_]
    print(len(todo), "to analyse", flush=True)
    pr = subprocess.Popen([VISION_BIN], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    import threading
    threading.Thread(target=lambda: (pr.stdin.write("\n".join(todo) + "\n"), pr.stdin.close()), daemon=True).start()
    with open(os.path.join(CACHE, "vision%s.jsonl" % ("" if part == "0/1" else "-" + part.replace("/", "of"))), "a") as out:
        for i, line in enumerate(pr.stdout):
            r = json.loads(line)
            h = r.pop("heat", None)
            if h:                                   # 68x68 -> 17x17
                n = len(h) // 17
                r["heat"] = [[round(sum(h[y * n + a][x * n + b] for a in range(n) for b in range(n)) / (n * n), 2)
                              for x in range(17)] for y in range(17)]
            r["f"] = os.path.basename(r.pop("path"))
            out.write(json.dumps(r) + "\n")
            if i % 100 == 0:
                print(i, flush=True)
    pr.wait()

# ------------------------------------------------------------------ choosing the art
import numpy as np
from PIL import Image, ImageFilter, ImageEnhance, ImageDraw

SW, SH = 320, 224
WIN = (144, 16, 320, 184)            # Broadcast's clear window in screen pixels (cols 18-39, rows 2-22)
JP_NAME = re.compile(r"\((J|Japan)[,)]|\(Japan, |\[T[+-]Eng|\(Ja\)|zJPN-")
US_FIRST = [   # US cover is the famous one (when the card's file isn't a Japanese release)
    "Sonic", "Streets of Rage", "Ecco", "Comix Zone", "Vectorman", "ToeJam", "Earthworm Jim", "Aladdin",
    "Cool Spot", "Kid Chameleon", "Mortal Kombat", "NBA Jam", "Desert Strike", "Jungle Strike", "Urban Strike",
    "Altered Beast", "Golden Axe", "Shinobi III", "The Revenge of Shinobi", "Castlevania", "Contra", "Mega Man",
    "Ninja Gaiden", "Teenage Mutant", "Super Mario", "The Legend of Zelda", "Zelda II", "Metroid", "Earthbound",
    "Spider-Man", "X-Men", "Batman", "Lion King", "Jurassic Park", "Road Rash", "Mutant League", "General Chaos",
    "Rocket Knight", "Sparkster", "Gunstar"]
US_FIRST_NOT = ["Gunstar"]          # (JP art is the better one)


def region_order(card_name, lb_name):
    if JP_NAME.search(card_name):
        return ["jp", "eu", "us"]
    if any(lb_name.startswith(p) or card_name.startswith(p) for p in US_FIRST) and \
            not any(lb_name.startswith(p) for p in US_FIRST_NOT):
        return ["us", "jp", "eu"]
    return ["jp", "eu", "us"]


WORK = os.path.join(CACHE, "work")


def open_rgb(path, maxside=1000):
    w = os.path.join(WORK, os.path.basename(path) + ".jpg")
    if maxside <= 1000 and os.path.exists(w):
        path = w
    with open(path, "rb") as f:
        im = Image.open(io.BytesIO(f.read()))
    im.draft("RGB", (maxside, maxside))
    im = im.convert("RGB")
    if max(im.size) > maxside:
        im.thumbnail((maxside, maxside), Image.LANCZOS)
    return im


_frames = {}


def frame_model(plat, reg, idx, m):
    """Mean and spread of all covers of one platform+region at 60x84: the box design they share."""
    k = (plat, reg)
    if k in _frames:
        return _frames[k]
    fp = os.path.join(CACHE, "frames.npz")
    if not _frames and os.path.exists(fp):
        z = np.load(fp)
        for kk in z.files:
            if kk.endswith("|M"):
                p_, r_ = kk[:-2].split("|")
                _frames[(p_, r_)] = (z[kk], z[kk[:-2] + "|S"])
        if k in _frames:
            return _frames[k]
    ps = []
    for gid in sorted(set(m.values())):
        if idx["games"][gid]["p"] == plat:
            f = candidates(idx, gid)["box"].get(reg)
            p = f and img_path(f)
            if p:
                ps.append(p)
    res = None
    if len(ps) >= 12:
        arr = np.stack([np.asarray(open_rgb(p, 200).resize((60, 84), Image.BILINEAR), np.float32) for p in ps[:400]])
        # a platform+region has a few box designs (US Genesis: grid, then black band): cluster them
        X = arr.reshape(len(arr), -1) / 255
        C = kmeans(X, np.ones(len(X), np.float32), min(4, len(X) // 8), iters=15, seed=3)
        lab = (-2 * X @ C.T + (C * C).sum(1)).argmin(1)
        Ms, Ss = [], []
        for c in range(len(C)):
            sel = arr[lab == c]
            if len(sel) >= 6:
                Ms.append(sel.mean(0))
                Ss.append(sel.std(0).mean(2))
        res = (np.stack(Ms), np.stack(Ss))
    _frames[k] = res
    return res


def cmd_work():
    """Smaller working copies (1000 px, JPEG) of every download, so builds read ~100 KB, not ~1.2 MB."""
    os.makedirs(WORK, exist_ok=True)
    have = set(os.listdir(WORK))
    for i, (f, p) in enumerate(sorted(all_images().items())):
        if f + ".jpg" in have:
            continue
        im = open_rgb(p, 1000)
        im.save(os.path.join(WORK, f + ".jpg.tmp"), "JPEG", quality=90)
        os.replace(os.path.join(WORK, f + ".jpg.tmp"), os.path.join(WORK, f + ".jpg"))
        if i % 200 == 0:
            print(i, flush=True)


def cmd_frames():
    """Learn every platform+region's shared box design from the downloaded covers (CACHE/frames.npz)."""
    idx, m = load_index(), json.load(open(os.path.join(CACHE, "match.json")))
    _frames.clear()
    if os.path.exists(os.path.join(CACHE, "frames.npz")):
        os.remove(os.path.join(CACHE, "frames.npz"))
    out = {}
    for plat in sorted({idx["games"][g]["p"] for g in m.values()}):
        for reg in ("jp", "eu", "us"):
            r = frame_model(plat, reg, idx, m)
            if r is not None:
                out[plat + "|" + reg + "|M"], out[plat + "|" + reg + "|S"] = r
                for S in r[1]:
                    print(plat, reg, "rows std:", " ".join(f"{v:.0f}" for v in S.mean(1)[::3]))
    np.savez(os.path.join(CACHE, "frames.npz"), **out)


def illustration(img, model):
    """The cover minus its box design at the edges: the platform's shared design (learnt per platform and
    region, works for the European grid band) or plain black/white/grey bands (US black band and grid,
    Japanese white band, ratings strips)."""
    w, h = img.size
    I = np.asarray(img.resize((60, 84), Image.BILINEAR), np.float32)
    frame = np.zeros((84, 60), bool)
    if model is not None:
        Ms, Ss = model
        for M, S in zip(Ms, Ss):
            d = np.abs(I - M).mean(2)
            fr = (S < 38) & (d < 34)
            if fr.sum() > frame.sum():
                frame = fr
    J = np.asarray(img.resize((120, 168), Image.BILINEAR), np.float32)
    medr = np.median(J, axis=1, keepdims=True)
    medc = np.median(J, axis=0, keepdims=True)
    prow = (np.abs(J - medr).max(2) < 40).mean(1).reshape(84, 2).mean(1)      # one colour across the row
    pcol = (np.abs(J - medc).max(2) < 40).mean(0).reshape(60, 2).mean(1)      # a spine down the side
    rows, cols = np.maximum(frame.mean(1), prow * (prow > 0.75)), np.maximum(frame.mean(0), pcol * (pcol > 0.6))

    def trim(prof, n, lim):
        a = 0
        while a < lim and (prof[a] > 0.5 or (a + 1 < n and prof[a + 1] > 0.5 and prof[a] > 0.3)):
            a += 1
        return a
    t, b = trim(rows, 84, 18), trim(rows[::-1], 84, 12)
    l, r = trim(cols, 60, 11), trim(cols[::-1], 60, 6)
    m = 1                                        # one more cell for the band's edge line
    x0, y0 = (l + (m if l else 0)) * w / 60, (t + (m if t else 0)) * h / 84
    x1, y1 = w - (r + (m if r else 0)) * w / 60, h - (b + (m if b else 0)) * h / 84
    return (int(x0), int(y0), int(x1), int(y1))


def sat(a):
    """Summed-area table with a zero row/col."""
    s = np.zeros((a.shape[0] + 1, a.shape[1] + 1), np.float64)
    s[1:, 1:] = a.cumsum(0).cumsum(1)
    return s


def rsum(S, x0, y0, x1, y1, g):
    """Sum over a rect given in image pixels, on a grid of g image pixels per cell (clipped)."""
    H, W = S.shape[0] - 1, S.shape[1] - 1
    a, b = int(np.clip(round(x0 / g), 0, W)), int(np.clip(round(x1 / g), 0, W))
    c, d = int(np.clip(round(y0 / g), 0, H)), int(np.clip(round(y1 / g), 0, H))
    return S[d, b] - S[c, b] - S[d, a] + S[c, a]


def maps(img, vis, usable, logo_prior=0.0):
    """Importance (attention heat + faces) and text masks on a coarse grid; g = image px per cell."""
    w, h = img.size
    g = max(w, h) / 96
    gw, gh = int(np.ceil(w / g)), int(np.ceil(h / g))
    heat = np.array(vis.get("heat") or [[1.0]], np.float32)
    imp = np.asarray(Image.fromarray(heat).resize((gw, gh), Image.BILINEAR), np.float32)
    imp = np.maximum(imp - 0.1, 0) ** 1.5 + 0.01
    for fx, fy, fw, fh in vis.get("faces", []):
        imp[int(fy * gh):int(np.ceil((fy + fh) * gh)), int(fx * gw):int(np.ceil((fx + fw) * gw))] += 1.5
    txt = np.zeros((gh, gw), np.float32)
    for tx, ty, tw, th, conf, s in vis.get("text", []):
        if conf < 0.3 or len(s.strip()) < 2:
            continue
        p = th * 0.25
        txt[max(0, int((ty - p) * gh)):int(np.ceil((ty + th + p) * gh)),
            max(0, int((tx - p * h / w) * gw)):int(np.ceil((tx + tw + p * h / w) * gw))] = 1
    ux0, uy0, ux1, uy1 = usable
    if logo_prior:                               # covers: the title logo is usually across the top
        txt[int(uy0 / g):int((uy0 + 0.22 * (uy1 - uy0)) / g), int(ux0 / g):int(np.ceil(ux1 / g))] += logo_prior
    mask = np.zeros((gh, gw), np.float32)
    mask[int(uy0 / g):int(np.ceil(uy1 / g)), int(ux0 / g):int(np.ceil(ux1 / g))] = 1
    return g, sat(imp * mask), sat(txt), sat(mask)


def place(img, vis, usable, keyart):
    """Best (k, sx, sy): k = image px per screen px, (sx, sy) = image point at screen (0, 0)."""
    g, IMP, TXT, MASK = maps(img, vis, usable, 0.0 if keyart else 0.5)
    ux0, uy0, ux1, uy1 = usable
    uw, uh = ux1 - ux0, uy1 - uy0
    wx0, wy0, wx1, wy1 = WIN
    ww, wh = wx1 - wx0, wy1 - wy0
    total = rsum(IMP, ux0, uy0, ux1, uy1, g)
    if keyart:
        kmax = min(uw / SW, uh / SH)             # the whole screen inside the picture
        ks = [kmax * f for f in (1.0, 0.93, 0.86)]
    else:
        kmax = min(uw / ww, uh / wh)             # the window inside the illustration
        ks = [kmax * f for f in (1.0, 0.9, 0.8, 0.7, 0.6, 0.5)]
    best = None
    for k in ks:
        if keyart:
            xs, ys = (ux0, ux1 - SW * k), (uy0, uy1 - SH * k)
        else:
            xs, ys = (ux0 - wx0 * k, ux1 - wx1 * k), (uy0 - wy0 * k, uy1 - wy1 * k)
        for fx in np.linspace(0, 1, 13):
            sx = xs[0] + (xs[1] - xs[0]) * fx
            for fy in np.linspace(0, 1, 13):
                sy = ys[0] + (ys[1] - ys[0]) * fy
                a = (sx + wx0 * k, sy + wy0 * k, sx + wx1 * k, sy + wy1 * k)
                c = (sx, sy, sx + SW * k, sy + SH * k)
                inside = rsum(IMP, *a, g) / total
                warea = (ww * wh * k * k) / (uw * uh)
                t_win = rsum(TXT, *a, g) * g * g / (ww * wh * k * k)
                t_all = rsum(TXT, *c, g) * g * g / (SW * SH * k * k) - t_win * (ww * wh) / (SW * SH)
                cover = rsum(MASK, *c, g) * g * g / (SW * SH * k * k)
                sc = inside + (0.15 if keyart else 0.3) * (1 - warea) - 2.5 * t_win - 0.6 * max(0, t_all) - 0.4 * (1 - min(1, cover))
                if best is None or sc > best[0]:
                    best = (sc, k, sx, sy)
    return best


def render(img, usable, k, sx, sy, keyart):
    ux0, uy0, ux1, uy1 = usable
    if keyart:
        out = img.resize((SW, SH), Image.LANCZOS, box=(sx, sy, sx + SW * k, sy + SH * k))
    else:
        part = img.crop(usable)
        s = max(SW / part.width, SH / part.height) * 1.15
        bg = part.resize((round(part.width * s), round(part.height * s)), Image.BILINEAR)
        bg = bg.crop(((bg.width - SW) // 2, (bg.height - SH) // 2, (bg.width - SW) // 2 + SW, (bg.height - SH) // 2 + SH))
        bg = ImageEnhance.Brightness(bg.filter(ImageFilter.GaussianBlur(10))).enhance(0.55)
        # the illustration where it is on screen
        x0, y0 = (ux0 - sx) / k, (uy0 - sy) / k
        fw, fh = part.width / k, part.height / k
        fg = part.resize((max(1, round(fw)), max(1, round(fh))), Image.LANCZOS)
        mask = Image.new("L", fg.size, 0)
        ImageDraw.Draw(mask).rectangle((3, 3, fg.width - 4, fg.height - 4), fill=255)
        mask = mask.filter(ImageFilter.GaussianBlur(2.5))
        bg.paste(fg, (round(x0), round(y0)), mask)
        out = bg
    out = ImageEnhance.Color(out).enhance(1.15)
    return ImageEnhance.Contrast(out).enhance(1.05)


def fan_ok(vis, path):
    """Key art worth showing: big, landscape, not a screenshot montage or a logo plate."""
    w, h = vis.get("size", (0, 0))
    if w < 900 or not 1.25 <= w / max(1, h) <= 2.4:
        return False, "size"
    txt = sum(t[2] * t[3] for t in vis.get("text", []) if t[4] > 0.3 and len(t[5]) > 1)
    if txt > 0.06:
        return False, "text"
    return True, ""


def art_quality(img):
    """Rough appeal at menu size: colourful, detailed, not flat or black, judged on the best 55%-wide
    slice (only that much shows clearly beside the rail)."""
    a = np.asarray(img.convert("RGB").resize((320, round(320 * img.height / img.width)), Image.BILINEAR), np.float32)
    best = -9
    for x0 in (0, 72, 144):
        s_ = a[:, x0:x0 + 176]
        rg, yb = s_[..., 0] - s_[..., 1], 0.5 * (s_[..., 0] + s_[..., 1]) - s_[..., 2]
        colour = (np.sqrt(rg.var() + yb.var()) + 0.3 * np.sqrt(rg.mean() ** 2 + yb.mean() ** 2)) / 100
        L = s_.mean(2)
        h = (L.shape[0] // 16) * 16
        blk = L[:h].reshape(h // 16, 16, 11, 16).transpose(0, 2, 1, 3).reshape(-1, 256)
        flat = float((blk.std(1) < 7).mean())
        dark = float((L < 30).mean())
        detail = float(np.abs(np.diff(L, axis=1)).mean()) / 20
        best = max(best, float(min(colour, 1.2) + min(detail, 1.0) - 0.8 * flat - 0.6 * dark))
    return round(best, 3)


def pixel_score(img):
    """How much a picture looks like upscaled low-res pixels (a screenshot): share of 2x2 blocks at 1/4
    of 320 px wide that are flat."""
    a = np.asarray(img.convert("L").resize((640, round(640 * img.height / img.width)), Image.NEAREST), np.int16)
    dx = np.abs(np.diff(a, axis=1))
    return float((dx <= 1).mean())


# ------------------------------------------------------------------ Mega Drive quantiser
LEVELS = np.array([0, 52, 87, 116, 144, 172, 206, 255], np.float32)
PW = np.sqrt(np.array([2, 4, 3], np.float32))          # same weighting as vmart.dist
BAYER = (np.array([0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5], np.float32).reshape(4, 4) - 7.5) / 16


def snap_rgb(c):
    return LEVELS[np.abs(c[..., None] - LEVELS).argmin(-1)]


def to_md(c):
    r, g, b = (int(np.abs(LEVELS - v).argmin()) for v in c)
    return (b << 9) | (g << 5) | (r << 1)


def kmeans(X, w, k, iters=12, seed=0):
    rng = np.random.default_rng(seed)
    k = min(k, len(X))
    C = [X[rng.choice(len(X), p=w / w.sum())]]
    d = ((X - C[0]) ** 2).sum(1)
    for _ in range(1, k):                                  # k-means++
        p = d * w
        if p.sum() <= 0:
            break
        C.append(X[rng.choice(len(X), p=p / p.sum())])
        d = np.minimum(d, ((X - C[-1]) ** 2).sum(1))
    C = np.array(C)
    for _ in range(iters):
        lab = (-2 * X @ C.T + (C * C).sum(1)).argmin(1)
        W = np.bincount(lab, w, len(C))
        for j in range(3):
            C[:, j] = np.where(W > 0, np.bincount(lab, w * X[:, j], len(C)) / np.maximum(W, 1e-9), C[:, j])
    return C


def make_palette(px, w, n=15):
    """n Mega Drive colours (plus black at index 0) for weighted pixels (RGB)."""
    X = px * PW
    sub = np.arange(len(X))
    if len(X) > 20000:
        sub = np.random.default_rng(1).choice(len(X), 20000, replace=False, p=w / w.sum())
    C = kmeans(X[sub], w[sub] if len(X) <= 20000 else np.ones(len(sub), np.float32), n + 2) / PW
    C = np.unique(snap_rgb(np.clip(C, 0, 255)), axis=0)
    C = C[(C.sum(1) > 0)]                                  # black is index 0 already
    if len(C) > n:                                         # snapping rarely leaves too many: drop least used
        lab = (((px[:, None, :] - C[None]) * PW) ** 2).sum(2).argmin(1)
        C = C[np.argsort(-np.bincount(lab, w, len(C)))[:n]]
    return np.vstack([np.zeros((1, 3), np.float32), C]).astype(np.float32)


def tile_err(T, pal):
    """T: (n, 64, 3) -> (n,) error of each tile with nearest-colour mapping."""
    d = (((T[:, :, None, :] - pal[None, None]) * PW) ** 2).sum(3)
    return d.min(2).sum(1)


def soften_covered(img, r=None):
    """Broadcast dims the rail, top strip and band to about a quarter: blur them (soft focus) so a small
    share of the 450-tile budget covers them smoothly and the rest goes to the clear window.
    (Before 2026-12-17 they were flat 8x8 colour blocks, which showed as squares.)"""
    r = SOFT_R if r is None else r
    if r <= 0:
        return img
    blur = img.filter(ImageFilter.GaussianBlur(r))
    if DARK < 1:                      # bake the panel's darkness into the art (BC_DIM 3: no checker on the cart)
        blur = ImageEnhance.Brightness(blur).enhance(DARK)
    m = Image.new("L", img.size, 255)
    ImageDraw.Draw(m).rectangle((WIN[0] + 4, WIN[1] + 4, WIN[2] + 8, WIN[3] - 5), fill=0)
    m = m.filter(ImageFilter.GaussianBlur(3))
    return Image.composite(blur, img, m)


COVER_TILES = int(os.environ.get("KEYART_COVER", "70"))  # of the 450 Broadcast tiles, for the covered parts
SOFT_R = float(os.environ.get("KEYART_SOFT", "4"))      # blur under the rail/band (0: none)
DARK = float(os.environ.get("KEYART_DARK", "0.55"))      # brightness baked under the rail/band
SAVE_TILES = 1100     # the screensaver loads one picture at a time (src/attract.c T_ART)


def quantise(img, wt, ht, npal=2, weight=None, amp=30.0, dither_tiles=None):
    """VMA1 blob (the same format as vmart.convert) from an RGB image of wt*8 x ht*8 pixels."""
    a = np.asarray(img.convert("RGB"), np.float32)
    T = a.reshape(ht, 8, wt, 8, 3).transpose(0, 2, 1, 3, 4).reshape(ht * wt, 64, 3)
    tw = np.ones(len(T), np.float32) if weight is None else weight.reshape(-1).astype(np.float32)
    # first split: tiles by mean colour
    feat = T.mean(1) * PW
    if npal > 1:
        C = kmeans(feat, tw, npal, seed=2)
        grp = (-2 * feat @ C.T + (C * C).sum(1)).argmin(1)
    else:
        grp = np.zeros(len(T), int)
    for it in range(4):
        pals = []
        for gi in range(npal):
            sel = grp == gi
            if not sel.any():
                sel = np.ones(len(T), bool)
            pals.append(make_palette(T[sel].reshape(-1, 3), np.repeat(tw[sel], 64)))
        if npal == 1:
            break
        errs = np.stack([tile_err(T, p) for p in pals], 1)
        new = errs.argmin(1)
        if (new == grp).all():
            break
        grp = new
    # ordered dither inside each tile with its palette
    yy, xx = np.mgrid[0:8, 0:8]
    dith = BAYER[yy % 4, xx % 4].reshape(64, 1) * amp
    errs = np.stack([tile_err(T, p) for p in pals], 1)
    grp = errs.argmin(1)
    blob_map, tiles, uniq = [], [], {}
    for i, t in enumerate(T):
        pal = pals[grp[i]]
        if dither_tiles is None or dither_tiles.reshape(-1)[i]:
            q = t + dith
            idx = (((q[:, None, :] - pal[None]) * PW) ** 2).sum(2).argmin(1)
        else:
            idx = flat_tile(t, pal)
        data = bytes(((idx[0::2] << 4) | idx[1::2]).astype(np.uint8))
        if data not in uniq:
            uniq[data] = len(tiles)
            tiles.append(data)
        blob_map.append((int(grp[i]) << 13) | uniq[data])
    blob = bytearray(b"VMA1") + bytes([wt, ht, npal, 0])
    for gi in range(3):
        p = list(pals[gi]) if gi < npal else [np.zeros(3)]
        p = (p + [np.zeros(3)] * 16)[:16]
        for c in p:
            blob += struct.pack(">H", to_md(c))
    for m_ in blob_map:
        blob += struct.pack(">H", m_)
    for t in tiles:
        blob += t
    return bytes(blob)


AMP = float(os.environ.get("KEYART_AMP", "24"))


CHECK = ((np.arange(64) // 8 + np.arange(64) % 8) % 2).astype(bool)


def flat_tile(t, pal):
    """A covered tile: one colour, or a 50% checker of two, nearest the tile's mean (few unique tiles)."""
    mcol = t.mean(0)
    d1 = (((pal - mcol) * PW) ** 2).sum(1)
    mid = (pal[:, None, :] + pal[None, :, :]) / 2
    d2 = (((mid - mcol) * PW) ** 2).sum(2)
    a, b = np.unravel_index(d2.argmin(), d2.shape)
    if d1.min() <= d2[a, b] * 1.5:
        return np.full(64, d1.argmin())
    return np.where(CHECK, a, b)


def window_weight(wt=40, ht=28):
    w = np.full((ht, wt), 0.03, np.float32)    # covered parts barely shape the palettes (2026-12-17; was 0.35)
    w[WIN[1] // 8:WIN[3] // 8, WIN[0] // 8:WIN[2] // 8] = 1.0
    return w


def fit_box(img, wt, ht):
    W, H = wt * 8, ht * 8
    s = min(W / img.width, H / img.height)
    im = img.resize((max(1, round(img.width * s)), max(1, round(img.height * s))), Image.LANCZOS)
    c = Image.new("RGB", (W, H))
    c.paste(im, ((W - im.width) // 2, (H - im.height) // 2))
    return c


# ------------------------------------------------------------------ build
OVR = os.path.join(HERE, "tools", "keyart_overrides.json")   # {"name start": {"use": "cover"|"fan1"|"old", "region": "us"}}
_fs = None


def fan_scores():
    global _fs
    if _fs is None:
        p = os.path.join(CACHE, "fanscore.json")
        _fs = json.load(open(p)) if os.path.exists(p) else {}
    return _fs


def save_fan_scores():
    if _fs is not None:
        p = os.path.join(CACHE, "fanscore.json")
        json.dump(_fs, open(p + ".tmp", "w"))
        os.replace(p + ".tmp", p)


def choose(n, gid, idx, m, vis):
    g = idx["games"][gid]
    c = candidates(idx, gid)
    ovs = load_ovr()
    ov = ovs.get(g["n"]) or next((v for k, v in ovs.items() if n.startswith(k) and isinstance(v, dict)), {})
    order = [ov["region"]] + region_order(n, g["n"]) if ov.get("region") else region_order(n, g["n"])
    cover = next(((r, c["box"][r]) for r in order if r in c["box"] and img_path(c["box"][r])
                  and c["box"][r] in vis and "error" not in vis[c["box"][r]]), (None, None))
    fans = []
    fs = fan_scores()
    for i, f in enumerate(c["fan"]):
        v = vis.get(f)
        if not v or "error" in v or not img_path(f):
            continue
        ok, why = fan_ok(v, img_path(f))
        if f not in fs or not isinstance(fs[f], list) or len(fs[f]) < 3:
            im = open_rgb(img_path(f), 1000)
            fs[f] = [0, art_quality(im), 2]
        pxs, q, _ = fs[f]
        if ok:
            w, h = v["size"]
            fans.append((-q - 0.25 * min(w, 1920) / 1920 + (0.25 if v.get("text") else 0), i, f))
    fans.sort()
    use = ov.get("use", "")
    if use == "old":
        return None
    if use.startswith("fan") and len(c["fan"]) > int(use[3:] or 0):
        f = c["fan"][int(use[3:] or 0)]
        return {"kind": "key", "src": f, "cover": cover[1], "region": cover[0], "lb": g["n"]}
    if fans and use != "cover":
        return {"kind": "key", "src": fans[0][2], "cover": cover[1], "region": cover[0], "lb": g["n"]}
    if cover[1]:
        return {"kind": "cover", "src": cover[1], "cover": cover[1], "region": cover[0], "lb": g["n"]}
    return None


def load_ovr():
    return json.load(open(OVR)) if os.path.exists(OVR) else {}


def make(pick, idx, m, vis, plat):
    """{kind: blob} for one pick."""
    out = {}
    if pick["kind"] == "key":
        img = open_rgb(img_path(pick["src"]))
        usable = (0, 0) + img.size
        sc, k, sx, sy = place(img, vis[pick["src"]], usable, True)
        scr = render(img, usable, k, sx, sy, True)
    else:
        img = open_rgb(img_path(pick["src"]))
        usable = illustration(img, frame_model(plat, pick["region"], idx, m))
        sc, k, sx, sy = place(img, vis[pick["src"]], usable, False)
        scr = render(img, usable, k, sx, sy, False)
    pick["place"] = [round(k, 3), round(sx), round(sy), round(sc, 3)]
    pick["usable"] = list(usable)
    import vma_cap
    out["save"] = vma_cap.cap_blob(quantise(scr, 40, 28, 2, None, amp=AMP), SAVE_TILES)
    scr = soften_covered(scr)
    out["full"] = vma_cap.cap_blob(quantise(scr, 40, 28, 2, window_weight(), amp=AMP), 450, COVER_TILES)
    out["_screen"] = scr
    if pick["cover"]:
        import theme_art
        box = open_rgb(img_path(pick["cover"]), 800)
        out["sbox"] = quantise(fit_box(box, 13, 18), 13, 18, 2)
        out["stkb"] = theme_art.convert_rgba(theme_art.sticker(theme_art.fit_rgba(box.convert("RGBA"), 116, 160),
                                                               angle=-4, shadow=(6, 6), shadow_col=(255, 40, 150)))
    return out


def art_dirs(n):
    ds = [d for d in (LIB, NEW) if os.path.exists(os.path.join(d, "full", n + ".vma"))]
    return ds or [NEW]


def put(d, kind, n, blob):
    """Write one picture; the first time, keep what was there in <kind>-old/ (or <name>.vma.none if nothing)
    and move the capped full's original out of full-orig/ (to full-orig-old/) so vma_cap starts from ours."""
    import shutil, vma_cap
    dst = os.path.join(d, kind, n + ".vma")
    old = os.path.join(d, kind + "-old", n + ".vma")
    first = not os.path.exists(old) and not os.path.exists(old + ".none")
    if first:
        os.makedirs(os.path.dirname(old), exist_ok=True)
        if os.path.exists(dst):
            shutil.copy2(dst, old)
        else:
            open(old + ".none", "w").close()
    if kind == "full":
        orig = os.path.join(d, "full-orig", n + ".vma")
        if os.path.exists(orig):
            if first:
                oo = os.path.join(d, "full-orig-old", n + ".vma")
                os.makedirs(os.path.dirname(oo), exist_ok=True)
                os.replace(orig, oo)
            else:
                os.remove(orig)               # our own earlier original
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    open(dst + ".tmp", "wb").write(blob)
    os.replace(dst + ".tmp", dst)
    if kind == "full":
        vma_cap.cap(dst, 450)


def cmd_build(*names):
    import multiprocessing as mp
    idx, m, vis = load_index(), json.load(open(os.path.join(CACHE, "match.json"))), load_vision()
    games = card_games()
    todo = [n for n in sorted(games) if n in m and (not names or any(n.startswith(x) for x in names))]
    picks_p = os.path.join(CACHE, "picks.json")
    picks = json.load(open(picks_p)) if os.path.exists(picks_p) else {}
    stats = collections.Counter()
    done = {}
    import hashlib
    before = {}                                   # (dir, kind) -> {md5 of the art the game had: game}
    for n in todo:
        for d in art_dirs(n):
            for kind in ("full", "save", "sbox", "stkb"):
                p = os.path.join(d, kind, n + ".vma")
                if os.path.exists(p):
                    before.setdefault((d, kind), {})[hashlib.md5(open(p, "rb").read()).hexdigest()] = n + ".vma"
    for i, n in enumerate(todo):
        gid = m[n]
        pick = choose(n, gid, idx, m, vis)
        if not pick:
            stats["old"] += 1
            picks[n] = {"kind": "old"}
            continue
        key_ = (pick["src"], pick["cover"])
        if key_ not in done:
            done[key_] = make(pick, idx, m, vis, idx["games"][gid]["p"])
        blobs = done[key_]
        for d in art_dirs(n):
            for kind in ("full", "save", "sbox", "stkb"):
                if kind in blobs:
                    put(d, kind, n, blobs[kind])
        picks[n] = pick
        stats[pick["kind"]] += 1
        if i % 25 == 0:
            print(i, n, pick["kind"], pick["region"], flush=True)
    save_fan_scores()
    json.dump(picks, open(picks_p, "w"), indent=0)
    print(dict(stats))
    update_folders(before)


def update_folders(before=None):
    """Folders (and other rows) that showed a copy of a game's old art get the game's new art."""
    import hashlib, shutil
    games = set(card_games())
    for d in (LIB, NEW):
        for kind in ("full", "save", "sbox", "stkb"):
            od = os.path.join(d, kind + "-old")
            if not os.path.isdir(od):
                continue
            newof = {}
            for f in os.listdir(od):
                if f.endswith(".vma") and os.path.exists(os.path.join(d, kind, f)):
                    newof[hashlib.md5(open(os.path.join(od, f), "rb").read()).hexdigest()] = f
            newof.update((before or {}).get((d, kind), {}))
            n_up = 0
            for f in os.listdir(os.path.join(d, kind)):
                if not f.endswith(".vma") or f[:-4] in games:
                    continue
                p = os.path.join(d, kind, f)
                h = hashlib.md5(open(p, "rb").read()).hexdigest()
                src = newof.get(h)
                if not src and os.path.exists(os.path.join(od, f)):   # updated before: match on its old art
                    src = newof.get(hashlib.md5(open(os.path.join(od, f), "rb").read()).hexdigest())
                if src and open(os.path.join(d, kind, src), "rb").read() == open(p, "rb").read():
                    continue
                if src and src != f:
                    if not os.path.exists(os.path.join(od, f)):
                        shutil.copy2(p, os.path.join(od, f))
                    shutil.copyfile(os.path.join(d, kind, src), p)
                    n_up += 1
            print(d, kind, "folders/rows updated:", n_up)


# ------------------------------------------------------------------ contact sheets
def broadcast_view(im):
    """Roughly what Broadcast shows: rail, top strip and bottom band shadowed with a black checker."""
    a = np.asarray(im.convert("RGB"), np.float32).copy()
    yy, xx = np.mgrid[0:224, 0:320]
    cov = ~((xx >= WIN[0]) & (yy >= WIN[1]) & (yy < WIN[3]))
    if os.environ.get("KEYART_VIEW") == "shadow":      # BC_DIM 3: shadow only, no checker
        a[cov] *= 0.6
    else:
        a[cov] *= 0.5
        a[cov & ((xx + yy) % 2 == 0)] = 0
    out = Image.fromarray(a.astype(np.uint8))
    dr = ImageDraw.Draw(out)
    dr.rectangle((4, 24 + 15 * 3, 132, 24 + 15 * 3 + 12), fill=(200, 255, 0))   # the lime label
    return out


def cmd_sheet(out_name, *names):
    import vma_view
    from PIL import ImageFont
    games = card_games()
    picks = json.load(open(os.path.join(CACHE, "picks.json")))
    sel = []
    for x in names:
        hit = sorted(n for n in games if n.startswith(x) and n in picks)
        if hit:
            sel.append(hit[0])
    cell_w, cell_h = 640, 448
    sheet = Image.new("RGB", (cell_w * 2 + 30, (cell_h + 40) * len(sel) + 10), (24, 24, 28))
    dr = ImageDraw.Draw(sheet)
    try:
        font = ImageFont.truetype("/System/Library/Fonts/Helvetica.ttc", 20)
    except Exception:
        font = None
    for i, n in enumerate(sel):
        d = art_dirs(n)[0]
        oldp = os.path.join(d, "full-old", n + ".vma")
        if not os.path.exists(oldp):
            oldp = os.path.join(d, "full", n + ".vma")
        newp = os.path.join(d, "full", n + ".vma")
        y = 10 + i * (cell_h + 40)
        p = picks.get(n, {})
        dr.text((10, y), f"{n}   [{p.get('kind')} {p.get('region') or ''}]  old | new", fill=(230, 230, 230), font=font)
        for j, path in enumerate((oldp, newp)):
            im = broadcast_view(vma_view.decode(open(path, "rb").read()))
            sheet.paste(im.resize((cell_w, cell_h), Image.NEAREST), (10 + j * (cell_w + 10), y + 30))
    os.makedirs(os.path.join(HERE, "reports"), exist_ok=True)
    p = os.path.join(HERE, "reports", out_name)
    sheet.save(p)
    print(p)



def cmd_try(out_png, *names):
    """Tuning: old vs new (capped, decoded) for games whose name starts with one of NAMES, to OUT_PNG; writes nothing else."""
    import tempfile, vma_cap, vma_view
    idx, m, vis = load_index(), json.load(open(os.path.join(CACHE, "match.json"))), load_vision()
    games = card_games()
    sel = []
    for x in names:
        hit = sorted(n for n in games if n.startswith(x) and n in m)
        if hit:
            sel.append(hit[0])
    tmp = tempfile.mkdtemp()
    rows = []
    for n in sel:
        pick = choose(n, m[n], idx, m, vis)
        d = art_dirs(n)[0]
        oldp = os.path.join(d, "full-old", n + ".vma")
        oldp = oldp if os.path.exists(oldp) else os.path.join(d, "full", n + ".vma")
        old = vma_view.decode(open(oldp, "rb").read()) if os.path.exists(oldp) else Image.new("RGB", (320, 224))
        if not pick:
            rows.append((n, "old", old, old, None)); continue
        b = make(pick, idx, m, vis, idx["games"][m[n]]["p"])
        os.makedirs(os.path.join(tmp, "full"), exist_ok=True)
        p = os.path.join(tmp, "full", "x.vma")
        open(p, "wb").write(b["full"])
        if os.path.exists(os.path.join(tmp, "full-orig", "x.vma")):
            os.remove(os.path.join(tmp, "full-orig", "x.vma"))
        a, z = vma_cap.cap(p, 450)
        new = vma_view.decode(open(p, "rb").read())
        box = vma_view.decode(b["sbox"]) if "sbox" in b else None
        rows.append((n, f"{pick['kind']} {pick['region']} tiles {a}->{z}", old, new, box))
        print(n, pick["kind"], pick["region"], pick.get("place"), a, z, flush=True)
    save_fan_scores()
    cw, ch = 480, 336
    sheet = Image.new("RGB", (cw * 2 + 140, (ch + 30) * len(rows) + 10), (24, 24, 28))
    dr = ImageDraw.Draw(sheet)
    for i, (n, lab, old, new, box) in enumerate(rows):
        y = 10 + i * (ch + 30)
        dr.text((10, y), f"{n}  [{lab}]", fill=(230, 230, 230))
        sheet.paste(broadcast_view(old).resize((cw, ch)), (10, y + 14))
        sheet.paste(broadcast_view(new).resize((cw, ch)), (20 + cw, y + 14))
        if box:
            sheet.paste(box, (30 + 2 * cw, y + 14))
    sheet.save(out_png)
    print(out_png)



def cmd_review(out_dir, per="48"):
    """Every picked game's new full as Broadcast shows it, in numbered grids (for checking by eye)."""
    import vma_view
    picks = json.load(open(os.path.join(CACHE, "picks.json")))
    seen, items = set(), []
    for n, p in sorted(picks.items()):
        if p.get("kind") in ("key", "cover") and (p["src"], p.get("cover")) not in seen:
            seen.add((p["src"], p.get("cover")))
            items.append((n, p))
    per = int(per)
    os.makedirs(out_dir, exist_ok=True)
    cw, ch = 256, 179
    for s0 in range(0, len(items), per):
        chunk = items[s0:s0 + per]
        sheet = Image.new("RGB", (6 * (cw + 6), ((len(chunk) + 5) // 6) * (ch + 16)), (20, 20, 24))
        dr = ImageDraw.Draw(sheet)
        for i, (n, p) in enumerate(chunk):
            x, y = (i % 6) * (cw + 6), (i // 6) * (ch + 16)
            im = vma_view.decode(open(os.path.join(art_dirs(n)[0], "full", n + ".vma"), "rb").read())
            sheet.paste(broadcast_view(im).resize((cw, ch)), (x, y + 14))
            dr.text((x + 2, y + 1), f"{s0 + i} {p['kind'][0]} {n[:34]}", fill=(255, 255, 255) if p["kind"] == "key" else (255, 200, 80))
        sheet.save(os.path.join(out_dir, f"review-{s0 // per:02d}.png"))
    print(len(items), "pictures")


if __name__ == "__main__":
    getattr(sys.modules[__name__], "cmd_" + sys.argv[1])(*sys.argv[2:])
