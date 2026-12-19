#!/usr/bin/env python3
"""Download libretro thumbnails for games and convert them to .vma files.

Games are named the No-Intro way ("Dynamite Headdy (USA, Europe)"), which is
how libretro names its thumbnails. Output goes to <out>/box, <out>/snap and
<out>/title, one <game name>.vma per picture, the layout the menu reads from
/VMENU on the SD card.

  fetch_art.py --out DIR NAME [NAME ...]
  fetch_art.py --out DIR --scan /Volumes/CARD      # every game on a card
"""
import argparse
import concurrent.futures as cf
import io
import json
import os
import re
import sys
import threading
import urllib.parse
import urllib.request

from PIL import Image

sys.path.insert(0, os.path.dirname(__file__))
import vmart  # noqa: E402

REPO = "https://raw.githubusercontent.com/libretro-thumbnails/{repo}/master/{kind}/{name}.png"
SYSTEMS = {
    ".md": "Sega_-_Mega_Drive_-_Genesis", ".bin": "Sega_-_Mega_Drive_-_Genesis",
    ".gen": "Sega_-_Mega_Drive_-_Genesis", ".smd": "Sega_-_Mega_Drive_-_Genesis",
    ".32x": "Sega_-_32X", ".sms": "Sega_-_Master_System_-_Mark_III",
    ".gg": "Sega_-_Game_Gear", ".nes": "Nintendo_-_Nintendo_Entertainment_System",
    ".cue": "Sega_-_Mega-CD_-_Sega_CD",
}
KINDS = {"box": ("Named_Boxarts", (15, 20)), "snap": ("Named_Snaps", (15, 11)),
         "title": ("Named_Titles", (15, 11))}
SKIP_DIRS = {"MEGA", "VMENU", ".Spotlight-V100", ".Trashes", ".fseventsd"}
CACHE = os.environ.get("VMENU_CACHE") or os.path.expanduser("~/Library/Caches/vmenu-thumbs")


def libretro_name(name):
    # libretro replaces these characters in thumbnail file names.
    for ch in '&*/:`<>?\\|"':
        name = name.replace(ch, "_")
    return name


def fetch(repo, kind_dir, name, hops=0):
    """PNG bytes for one thumbnail, or None. libretro stores some pictures as
    symlinks; GitHub serves those as a short text path, which we follow."""
    data = fetch_raw(repo, kind_dir, name)
    if data and not data.startswith(b"\x89PNG"):
        target = data.decode("utf-8", "replace").strip()
        if hops < 3 and target.endswith(".png") and len(target) < 300:
            parts = os.path.normpath(os.path.join(kind_dir, target)).split(os.sep)
            if len(parts) == 2:
                return fetch(repo, parts[0], parts[1][:-4], hops + 1)
        return None
    return data


def fetch_raw(repo, kind_dir, name):
    cache = os.path.join(CACHE, repo, kind_dir, name + ".png")
    if os.path.exists(cache):
        data = open(cache, "rb").read()
        # an empty file means "known missing", unless the repo lists the name (an old network failure)
        if data or name not in repo_index(repo).get(kind_dir, {}).get(norm_title(name), ()):
            return data or None
    url = REPO.format(repo=repo, kind=kind_dir, name=urllib.parse.quote(libretro_name(name)))
    try:
        data = urllib.request.urlopen(url, timeout=30).read()
    except urllib.error.HTTPError as e:
        if e.code != 404:
            raise
        data = b""
    os.makedirs(os.path.dirname(cache), exist_ok=True)
    with open(cache, "wb") as f:
        f.write(data)  # empty file = known missing
    return data or None


# ---------------------------------------------------------------- fuzzy names
# Many files aren't named exactly like libretro's thumbnails ("Dynamite Headdy
# (USA)" vs "(USA, Europe)", fan translations, "05 " list prefixes). When the
# exact name has no picture, match on the bare title and prefer the region the
# file is from.

_index = {}
_index_lock = threading.Lock()


def repo_index(repo):
    """{kind_dir: {normalised title: [thumbnail names]}} for one libretro repo."""
    with _index_lock:
        if repo in _index:
            return _index[repo]
        cache = os.path.join(CACHE, repo, "index.json")
        if os.path.exists(cache):
            paths = json.load(open(cache))
        else:
            url = f"https://api.github.com/repos/libretro-thumbnails/{repo}/git/trees/master?recursive=1"
            paths = [t["path"] for t in json.load(urllib.request.urlopen(url, timeout=60))["tree"]]
            os.makedirs(os.path.dirname(cache), exist_ok=True)
            json.dump(paths, open(cache, "w"))
        idx = {}
        for p in paths:
            if "/" not in p or not p.endswith(".png"):
                continue
            kind_dir, fn = p.split("/", 1)
            name = fn[:-4]
            idx.setdefault(kind_dir, {}).setdefault(norm_title(name), []).append(name)
        _index[repo] = idx
        return idx


def norm_title(name):
    t = re.sub(r"[\(\[].*", "", name)              # drop (region) [tags] and after
    t = re.sub(r"^\d{1,3}\s+", "", t)              # "05 Virtua Racing" list prefix
    t = re.sub(r"^(.*), (the|a|an)$", r"\2 \1", t.strip(), flags=re.I)
    return re.sub(r"[^a-z0-9]", "", t.lower())


REGION_HINTS = [("japan", ("(j)", "japan", "[t+eng", "t+eng")), ("europe", ("(e)", "europe")),
                ("usa", ("(u)", "usa"))]


def pick(cands, original):
    o = original.lower()
    want = next((r for r, keys in REGION_HINTS if any(k in o for k in keys)), "usa")

    def score(c):
        cl = c.lower()
        bad = any(w in cl for w in ("beta", "proto", "sample", "demo", "pirate", "hack"))
        return (bad, want not in cl, "usa" not in cl, "world" not in cl, len(c))
    return sorted(cands, key=score)[0]


def fuzzy_name(repo, kind_dir, name):
    idx = repo_index(repo).get(kind_dir, {})
    key = norm_title(clean_tags(name))
    cands = idx.get(norm_title(name)) or idx.get(key)
    if not cands and len(key) >= 8:
        # "A Boy and His Blob - ..." vs "David Crane's A Boy and His Blob - ...": one title inside the other
        near = [k for k in idx if key in k] or [k for k in idx if len(k) >= 0.75 * len(key) and k in key]
        near.sort(key=lambda k: abs(len(k) - len(key)))
        cands = [n for k in near[:3] for n in idx[k]]
    return pick(cands, name) if cands else None


def clean_tags(name):
    """No list number, hack/translation words or tool credits: "zJPN-Ike Ike! ... (J) [T+Eng1.1_X]" -> "Ike Ike! ... (J)"."""
    n = re.sub(r"^(zJPN-|\d{1,3}\.?\s+)", "", name)
    n = re.sub(r"\s+(Enhanced Colors|Arcade (Color )?Restore.*|Barone .*|English\+Fixes.*|Dual Language.*|"
               r"T\+Eng.*|- (Daiginjou|Trouble Shooter).*Version.*|- Power Blood Edition.*)", "", n)
    return n


def do_game(name, repo, out, kinds, force):
    got = []
    for kind in kinds:
        kind_dir, (wt, ht) = KINDS[kind]
        dst = os.path.join(out, kind, name + ".vma")
        if os.path.exists(dst) and not force:
            got.append(kind)
            continue
        data = fetch(repo, kind_dir, name)
        if not data:
            alt = fuzzy_name(repo, kind_dir, name)
            data = fetch(repo, kind_dir, alt) if alt and alt != name else None
        if not data:
            continue
        try:
            blob, _ = vmart.convert(Image.open(io.BytesIO(data)), wt, ht)
        except Exception as e:  # a broken picture shouldn't stop the run
            print(f"skip {kind}/{name}: {e}", file=sys.stderr)
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst + ".tmp", "wb") as f:
            f.write(blob)
        os.replace(dst + ".tmp", dst)
        got.append(kind)
    return name, got


def scan(root, skip=()):
    games = {}
    for dirpath, dirnames, filenames in os.walk(root):
        rel = os.path.relpath(dirpath, root)
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS and not d.startswith(".")
                       and os.path.normpath(os.path.join(rel, d)) not in skip]
        names = [f for f in filenames if not f.startswith(".")]
        has_cue = any(f.lower().endswith(".cue") for f in names)
        for fn in names:
            base, ext = os.path.splitext(fn)
            ext = ext.lower()
            if has_cue and ext == ".bin":
                continue  # Sega CD track files
            repo = SYSTEMS.get(ext)
            if repo:
                games.setdefault(base, repo)
        if has_cue and rel != ".":
            # The menu also looks up art by the game's folder name.
            games.setdefault(os.path.basename(dirpath), SYSTEMS[".cue"])
    return games


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("names", nargs="*")
    ap.add_argument("--out", required=True)
    ap.add_argument("--scan", help="folder (SD card) to collect game names from")
    ap.add_argument("--skip", action="append", default=[], help="top-level folder to leave out (repeatable)")
    ap.add_argument("--kinds", default="box,snap,title")
    ap.add_argument("--system", default="Sega_-_Mega_Drive_-_Genesis", help="libretro repo for NAMEs")
    ap.add_argument("--jobs", type=int, default=8)
    ap.add_argument("--force", action="store_true")
    a = ap.parse_args()

    games = {n: a.system for n in a.names}
    if a.scan:
        games.update(scan(a.scan, {os.path.normpath(x) for x in a.skip}))
    kinds = a.kinds.split(",")

    found = {k: 0 for k in kinds}
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        futs = [ex.submit(do_game, n, r, a.out, kinds, a.force) for n, r in games.items()]
        for i, f in enumerate(cf.as_completed(futs), 1):
            name, got = f.result()
            for k in got:
                found[k] += 1
            if i % 50 == 0 or i == len(futs):
                print(f"{i}/{len(futs)} games", file=sys.stderr)
    print(f"{len(games)} games: " + ", ".join(f"{k} {v}" for k, v in found.items()))


if __name__ == "__main__":
    main()
