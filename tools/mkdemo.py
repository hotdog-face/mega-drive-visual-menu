#!/usr/bin/env python3
"""Build src/demo_data.c: a small fake SD card for testing in emulators.

  mkdemo.py demo/tree.txt demo/VMENU src/demo_data.c

tree.txt lists one game path per line ("/Platformers/Kid Chameleon (USA, Europe).md").
Every .vma under VMENU is embedded as /VMENU/<kind>/<name>.vma.
"""
import os
import sys
import zlib


def c_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


BLOB_KINDS = ("full", "sbox", "stkb", "stks")    # what the themes read; every shown item has them (fill_art.py)
BLOB_BASE = 0x400000                             # ROM offset of the art blob: 512 KB bank 8 onward


def main():
    """mkdemo.py TREE VMENU[:VMENU2...] OUT.c [--blob OUT.bin]
    With --blob (the playtest build): art for the shown games and folders only, the theme kinds
    compressed (tools/lzw2.py) and de-duplicated into OUT.bin, read through the Sega mapper."""
    blob_out = None
    if "--blob" in sys.argv:
        k = sys.argv.index("--blob"); blob_out = sys.argv[k + 1]; del sys.argv[k:k + 2]
    tree_txt, vmenus, out = sys.argv[1:4]
    vmenus = vmenus.split(":")
    vmenu = vmenus[0]
    paths = [l.strip() for l in open(tree_txt, encoding="utf-8") if l.strip()]

    # Every folder on the way to each game becomes an entry too.
    entries = set()
    for p in paths:
        parts = p.strip("/").split("/")
        for i in range(len(parts)):
            parent = "/" + "/".join(parts[:i]) if i else "/"
            entries.add((parent, parts[i], i < len(parts) - 1))

    files = []
    blobbed = []                                     # (path, data) for the blob
    shown_names = None
    if blob_out:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import fill_art
        shown_names = set(fill_art.shown(paths)) | set(fill_art.MENU_ROWS)
    seen_art = set()
    for vm in vmenus:
        for kind in sorted(os.listdir(vm)):
            kd = os.path.join(vm, kind)
            if not os.path.isdir(kd):
                continue
            if blob_out and kind not in BLOB_KINDS + ("meta",):
                continue
            for fn in sorted(os.listdir(kd)):
                if not fn.endswith(".vma") or (kind, fn) in seen_art:
                    continue
                if shown_names is not None and fn[:-4] not in shown_names:
                    continue
                seen_art.add((kind, fn))
                crc = f"{zlib.crc32(fn[:-4].encode('utf-8')) & 0xFFFFFFFF:08X}"
                item = (f"/VMENU/{kind.upper()}/{crc[0]}/{crc}.VMA", open(os.path.join(kd, fn), "rb").read())
                (blobbed if blob_out and kind in BLOB_KINDS else files).append(item)

    # The Settings previews (assets/preview).
    pv = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets", "preview")
    for fn in sorted(os.listdir(pv)):
        if fn.endswith(".VMA"):
            files.append((f"/VMENU/PREVIEW/{fn}", open(os.path.join(pv, fn), "rb").read()))

    # The jukebox's test tracks (an original synth riff, assets/demo_music).
    mu = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets", "demo_music")
    for fn in sorted(os.listdir(mu)):
        if os.path.isdir(os.path.join(mu, fn)):          # ART/: the album covers
            for g in sorted(os.listdir(os.path.join(mu, fn))):
                files.append((f"/VMENU/MUSIC/{fn}/{g}", open(os.path.join(mu, fn, g), "rb").read()))
        else:
            files.append((f"/VMENU/MUSIC/{fn}", open(os.path.join(mu, fn), "rb").read()))

    # The folder lists the menu reads (tools/mkindex.py), for every folder.
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import mkindex
    tree = {}
    for parent, name, is_dir in entries:
        tree.setdefault(parent, []).append((name, is_dir))
        if is_dir:
            tree.setdefault(parent.rstrip("/") + "/" + name if parent != "/" else "/" + name, [])
    result = mkindex.build(tree)
    for path, (raw, rows) in result.items():
        sub, fn = mkindex.idx_name(path)
        files.append((f"/VMENU/IDX/{sub}/{fn}", mkindex.encode(raw, rows)))
    # Surprise me pool and smart rows (tools/mksmart.py does this for the card)
    import struct
    games = sorted({p for p in paths if p.lower().endswith((".md", ".gen"))})
    recs = b"".join(g.encode() + b"\0" * (160 - len(g.encode())) for g in games)
    files.append(("/VMENU/ALL.IDX", b"VMAL" + struct.pack(">HH", len(games), 160) + b"\0" * 152 + recs))
    def rating(g):
        fn = next((p for p in (os.path.join(vm, "meta", g.rsplit("/", 1)[1].rsplit(".", 1)[0] + ".vma")
                               for vm in vmenus) if os.path.exists(p)), None)
        if not fn:
            return 0, 0
        b = open(fn, "rb").read()
        return b[7] / 10, b[6]
    top = sorted([g for g in games if rating(g)[0] >= 3.5], key=lambda g: -rating(g)[0])
    two = [g for g in top if rating(g)[1] >= 2]
    files.append(("/VMENU/SMART/TOP.TXT", "".join(g + "\n" for g in top).encode()))
    files.append(("/VMENU/SMART/TWO.TXT", "".join(g + "\n" for g in two).encode()))
    files.append(("/VMENU/SMART/GEMS.TXT", "".join(g + "\n" for g in top[::-1]).encode()))
    files.append(("/VMENU/SMART/LISTS.TXT", b"Top rated|TOP.TXT|\nTwo-player games|TWO.TXT|\nUnplayed gems|GEMS.TXT|u\n"))
    have = {p for p, _ in files} | {p for p, _ in blobbed}
    files.append(("/VMENU/SHOW.LST", mkindex.show_list(result, lambda crc: f"/VMENU/FULL/{crc[0]}/{crc}.VMA" in have)))

    with open(out, "w", encoding="utf-8") as f:
        f.write("/* Generated by tools/mkdemo.py. */\n#include \"demo_data.h\"\n\n")
        # Folders first, then names, like the cart's sorted listing.
        # parent sorted by bytes (fs_demo.c binary-searches it), then folders first, then names
        ordered = sorted(entries, key=lambda e: (e[0].encode("utf-8"), not e[2], e[1].lower()))
        f.write("const DemoEntry demo_entries[] = {\n")
        for parent, name, is_dir in ordered:
            f.write(f"    {{{c_str(parent)}, {c_str(name)}, {int(is_dir)}}},\n")
        f.write("};\n")
        f.write(f"const u16 demo_entry_count = {len(ordered)};\n\n")
        # the blob: one compressed copy of each different picture, at BLOB_BASE in the ROM
        where = {}
        if blob_out:
            import hashlib, lzw2, pickle
            cache_d = os.path.expanduser("~/Library/Caches/vmenu-thumbs")
            os.makedirs(cache_d, exist_ok=True)         # (a disk clean-up may have removed it)
            cache_f = os.path.join(cache_d, "lzw2.pickle")
            cache = pickle.load(open(cache_f, "rb")) if os.path.exists(cache_f) else {}
            blob = bytearray(); at = {}
            for path, data in blobbed:
                h = hashlib.sha1(data).digest()
                if h not in at:
                    if h not in cache:
                        cache[h] = lzw2.compress(data)
                    at[h] = (len(blob), len(cache[h]))
                    blob += cache[h]
                    if len(blob) & 1: blob.append(0)
                where[path] = (BLOB_BASE + at[h][0], at[h][1], len(data))
            pickle.dump(cache, open(cache_f, "wb"))
            open(blob_out, "wb").write(blob)
            print(f"{blob_out}: {len(blobbed)} art files, {len(at)} different, {len(blob) // 1024} KB",
                  file=sys.stderr)
        for i, (_, data) in enumerate(files):
            f.write(f"static const u8 file{i}[{len(data)}] __attribute__((aligned(2))) = {{")
            f.write(",".join(str(b) for b in data))
            f.write("};\n")
        f.write("\nconst DemoFile demo_files[] = {\n")
        # sorted by path bytes: fs_demo.c finds files by binary search
        rows = [(path, f"file{i}", len(data), 0, 0) for i, (path, data) in enumerate(files)]
        rows += [(path, "0", raw, off, clen) for path, (off, clen, raw) in where.items()]
        for path, sym, n, off, clen in sorted(rows, key=lambda r: r[0].encode("utf-8")):
            f.write(f"    {{{c_str(path)}, {sym}, {n}, 0x{off:X}, {clen}}},\n")
        f.write("};\n")
        f.write(f"const u16 demo_file_count = {len(rows)};\n")
    print(f"{out}: {len(ordered)} entries, {len(files)} files", file=sys.stderr)


if __name__ == "__main__":
    main()
