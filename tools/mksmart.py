#!/usr/bin/env python3
"""mksmart.py CARD : the library's smart rows and the Surprise me pool.

Reads every game the folder lists show (tools/mkindex.py) and its details from
/VMENU/META (year, players, rating, genre; tools/theme_art.py) and writes:

  /VMENU/ALL.IDX          "VMAL", u16 count, u16 record size (160), then one
                          zero-padded full path per record: Surprise me picks
                          records at random.
  /VMENU/SMART/LISTS.TXT  one row per line: title|FILE.TXT|flags
                          (flags "u": the menu leaves out games already played)
  /VMENU/SMART/*.TXT      full game paths, one per line, best first.

The menu shows the rows in this order after Recently played and Favorites.
Edit ROWS below to change them. Each list stays under 3000 bytes (the menu's
buffer).
"""
import os
import random
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkindex  # noqa: E402

REC = 160
MAX_BYTES = 3000


def meta_for(card, name):
    stem = name.rsplit(".", 1)[0] if "." in name else name
    crc = f"{zlib.crc32(stem.encode('utf-8')) & 0xFFFFFFFF:08X}"
    p = os.path.join(card, "VMENU", "META", crc[0], crc + ".VMA")
    try:
        b = open(p, "rb").read()
    except OSError:
        return None
    if b[:4] != b"VMM1":
        return None
    year, players, rating = struct.unpack(">HBB", b[4:8])
    i = 14
    dev = b[i + 1:i + 1 + b[i]].decode("latin-1")
    i += 1 + b[i]
    genre = b[i + 1:i + 1 + b[i]].decode("latin-1") if i < len(b) else ""
    return {"year": year, "players": players, "rating": rating / 10, "dev": dev, "genre": genre}


def games(card):
    """Every game once: the same game sits in many curated folders, so keep the
    copy with the shortest path (its main folder)."""
    result = mkindex.build(mkindex.walk(card))
    best = {}
    for path in sorted(result):
        for is_dir, name, link in result[path][1]:
            if is_dir:
                continue
            full = mkindex.join(mkindex.join(path, link), name) if link else mkindex.join(path, name)
            if not full.startswith("/"):
                full = "/" + full
            if full.startswith("/_Removed"):
                continue
            key = mkindex.clean_name(name).lower()
            if key not in best or (full.count("/"), len(full)) < (best[key][0].count("/"), len(best[key][0])):
                best[key] = (full, name)
    return sorted(best.values(), key=lambda x: x[0].lower())


def is_cd(name):
    return name.lower().endswith((".cue", ".iso"))


ROWS = [
    # title, file, flags, choose(list of (full, name, meta)) -> ordered list
    ("Top rated", "TOP.TXT", "",
     lambda g: sorted([x for x in g if x[2]["rating"] >= 4.0], key=lambda x: -x[2]["rating"])),
    ("Two-player games", "TWO.TXT", "",
     lambda g: sorted([x for x in g if x[2]["players"] >= 2 and x[2]["rating"] >= 3.5],
                      key=lambda x: -x[2]["rating"])),
    ("RPG night", "RPG.TXT", "",
     lambda g: sorted([x for x in g if "rpg" in x[2]["genre"].lower() or "role" in x[2]["genre"].lower()],
                      key=lambda x: -x[2]["rating"])),
    ("Unplayed gems", "GEMS.TXT", "u",
     lambda g: sorted([x for x in g if 3.6 <= x[2]["rating"]], key=lambda x: -x[2]["rating"])[40:]
     or sorted(g, key=lambda x: -x[2]["rating"])),
]


def write_list(path, items):
    data = b""
    for full, _, _ in items:
        line = full.encode("utf-8") + b"\n"
        if len(data) + len(line) > MAX_BYTES:
            break
        data += line
    tmp = path + ".TMP"
    open(tmp, "wb").write(data)
    os.replace(tmp, path)
    return data.count(b"\n")


def main():
    card = sys.argv[1]
    all_games = games(card)
    vm = os.path.join(card, "VMENU")
    # Surprise me: every game, CD games included
    recs = b""
    for full, _ in all_games:
        b = full.encode("utf-8")
        if len(b) < REC:
            recs += b + b"\0" * (REC - len(b))
    n = len(recs) // REC
    tmp = os.path.join(vm, "ALL.TMP")
    open(tmp, "wb").write(b"VMAL" + struct.pack(">HH", n, REC) + b"\0" * (REC - 8) + recs)
    os.replace(tmp, os.path.join(vm, "ALL.IDX"))
    print(f"{n} games in Surprise me", file=sys.stderr)
    # smart rows: games with details only, no CD games (they start slowly)
    rated = []
    for full, name in all_games:
        if is_cd(name):
            continue
        m = meta_for(card, name)
        if m and m["rating"] > 0:
            rated.append((full, name, m))
    random.seed(1)
    sd = os.path.join(vm, "SMART")
    os.makedirs(sd, exist_ok=True)
    manifest = []
    for title, fn, flags, choose in ROWS:
        items = choose(rated)
        if len(items) < 3:
            continue
        k = write_list(os.path.join(sd, fn), items)
        manifest.append(f"{title}|{fn}|{flags}")
        print(f"{title}: {k} games", file=sys.stderr)
    tmp = os.path.join(sd, "LISTS.TMP")
    open(tmp, "w", encoding="utf-8").write("\n".join(manifest) + "\n")
    os.replace(tmp, os.path.join(sd, "LISTS.TXT"))


if __name__ == "__main__":
    main()
