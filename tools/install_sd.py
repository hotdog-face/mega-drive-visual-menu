#!/usr/bin/env python3
"""Copy the menu and its art to the SD card in a FAT-friendly layout.

Art is stored as /VMENU/<kind>/<h>/<CRC32>.VMA: an 8.3 name (the CRC32 of the
game's file name without extension, as UTF-8 bytes) in one of 16 subfolders
picked by the first hex digit. Short names keep every folder small, need no
long-name entries, and are quick for the cart to look up.

Files are written data-only, so macOS adds no "._" sidecar files.

  install_sd.py ART_DIR CARD [--menu build/vmenu.md]

It also writes the folder lists (tools/mkindex.py) and folder art.
"""
import argparse
import filecmp
import os
import shutil
import sys
import zlib


def art_name(game):
    crc = zlib.crc32(game.encode("utf-8")) & 0xFFFFFFFF
    h = f"{crc:08X}"
    return h[0], h + ".VMA"


def copy_data(src, dst):
    tmp = dst + ".TMP"
    with open(src, "rb") as f, open(tmp, "wb") as g:
        g.write(f.read())
    os.replace(tmp, dst)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("art")
    ap.add_argument("card")
    ap.add_argument("--menu")
    a = ap.parse_args()

    if a.menu:
        copy_data(a.menu, os.path.join(a.card, "0 Visual Menu.md"))
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import mkindex
    import theme_art
    # folders get art from a game inside them (copied within ART_DIR first)
    theme_art.do_folders(a.card, a.art)
    written = skipped = 0
    for kind in ("box", "title", "snap", "full", "save", "meta", "sbox", "stkb", "stks"):
        src_dir = os.path.join(a.art, kind)
        if not os.path.isdir(src_dir):
            continue
        for fn in sorted(os.listdir(src_dir)):
            if not fn.endswith(".vma"):
                continue
            sub, name = art_name(fn[:-4])
            dst_dir = os.path.join(a.card, "VMENU", kind.upper(), sub)
            os.makedirs(dst_dir, exist_ok=True)
            dst = os.path.join(dst_dir, name)
            src = os.path.join(src_dir, fn)
            if os.path.exists(dst) and os.path.getsize(dst) == os.path.getsize(src) and filecmp.cmp(dst, src, shallow=False):  # 2026-12-17: compare bytes, new art can keep the same size
                skipped += 1
                continue
            copy_data(src, dst)
            written += 1
        print(f"{kind}: done", file=sys.stderr)
    print(f"{written} written, {skipped} already there")
    # the Settings previews (assets/preview, tools/mkpreviews.py)
    pv = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets", "preview")
    os.makedirs(os.path.join(a.card, "VMENU", "PREVIEW"), exist_ok=True)
    for fn in sorted(os.listdir(pv)):
        if fn.endswith(".VMA"):
            copy_data(os.path.join(pv, fn), os.path.join(a.card, "VMENU", "PREVIEW", fn))
    # what each folder lists: only things that start, single-game folders as games
    n = mkindex.write(a.card, mkindex.build(mkindex.walk(a.card)))
    print(f"{n} folder lists written")


if __name__ == "__main__":
    main()
