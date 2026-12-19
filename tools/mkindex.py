#!/usr/bin/env python3
"""Write the menu's folder index files to the SD card (or a copy of its tree).

  mkindex.py /Volumes/NAME            write /Volumes/NAME/VMENU/IDX/...
  mkindex.py /Volumes/NAME --dry-run  print what each folder would list

For every folder the menu lists only what starts something:
  * files the cart can start (.md .gen .smd .bin .sms .sg .32x .nes .cue .iso);
    a .bin next to a .cue is a CD track and stays hidden
  * folders with at least one of those somewhere inside
  * a folder holding exactly one game is listed as that game, so one press
    starts it (the menu keeps the folder in the entry's "link")
Nothing on the card is moved or renamed: these are only lists, in VMENU/IDX.
Run it again after adding or removing games (install_sd.py does). If a folder
changes and its index doesn't, the menu notices and falls back to its own
filtered listing of that folder.

The format is read by src/list.c.
"""
import argparse
import os
import re
import shutil
import stat
import struct
import sys
import zlib

NAME_MAX = 120
GAME_EXT = {".md", ".gen", ".smd", ".sms", ".sg", ".32x", ".iso", ".nes"}
ROOT_HIDDEN = {"VMENU", "MEGA", "System Volume Information"}


def shown(name, is_dir, at_root):
    """Same rules as fs_shown() in src/list.c: 0 hide, 1 show, 2 .bin, 3 .cue."""
    if name.startswith("."):
        return 0
    if is_dir:
        return 0 if at_root and name in ROOT_HIDDEN else 1
    if at_root and name.startswith("0 Visual Menu"):
        return 0                                # this menu itself
    ext = os.path.splitext(name)[1].lower()
    if ext in GAME_EXT:
        return 1
    if ext == ".cue":
        return 3
    if ext == ".bin":
        return 2
    return 0


def filtered(entries, at_root):
    """The cart's own filtered listing of a folder: [(name, is_dir)]."""
    marks = [(n, d, shown(n, d, at_root)) for n, d in entries]
    cue = any(k == 3 for _, _, k in marks)
    return [(n, d) for n, d, k in marks if k == 1 or k == 3 or (k == 2 and not cue)]


def ascii_upper(s):
    return "".join(c.upper() if "a" <= c <= "z" else c for c in s)


def idx_name(path):
    crc = zlib.crc32(ascii_upper(path).encode("utf-8")) & 0xFFFFFFFF
    return f"{crc >> 28:X}", f"{crc:08X}.IDX"


def join(a, b):
    return "/" + b if a == "/" else a + "/" + b


def build(tree):
    """tree: {folder path: [(name, is_dir)]} for every folder, paths like "/A/B".
    Returns {folder path: (raw count, [(is_dir, name, link)])}."""
    games = {}

    def count(path):
        """Games inside a folder (recursively): list of (relative folder, file)."""
        if path in games:
            return games[path]
        out = []
        for name, is_dir in filtered(tree.get(path, []), path == "/"):
            if is_dir:
                out += [(join(name, rel) if rel else name, f) for rel, f in count(join(path, name))]
            else:
                out.append(("", name))
            if len(out) > 1:
                break           # only 0, 1 or "more" matters
        games[path] = out
        return out

    result = {}
    for path, entries in tree.items():
        rows_dirs, rows_games = [], []
        listing = filtered(entries, path == "/")
        for name, is_dir in listing:
            if not is_dir:
                rows_games.append((0, name, ""))
                continue
            inside = count(join(path, name))
            if not inside:
                continue
            if len(inside) == 1:
                rel, f = inside[0]
                link = join(name, rel) if rel else name
                if len(link.encode()) <= NAME_MAX and len(f.encode()) <= NAME_MAX:
                    rows_games.append((0, f, link))
                    continue
            rows_dirs.append((1, name, ""))
        rows_dirs.sort(key=lambda r: r[1].lower())
        rows_games.sort(key=lambda r: r[1].lower())
        result[path] = (len(listing), rows_dirs + rows_games)
    return result


def clean_name(name):
    """The name the menu shows (main.c clean_name)."""
    n = name.rsplit(".", 1)[0] if "." in name else name
    for i in range(len(n) - 1):
        if n[i] == " " and n[i + 1] in "([":
            n = n[:i]
            break
    if n.endswith(", The"):
        n = "The " + n[:-5]
    m = re.match(r"^\d{1,3} (.+)$", n)
    return m.group(1) if m else n


def show_list(result, has_full):
    """VMENU/SHOW.LST for the attract mode: 64-byte records of the art CRC (hex)
    and the name to show, for every game with full-screen art."""
    seen, out = set(), b""
    for path in sorted(result):
        for is_dir, name, link in result[path][1]:
            if is_dir:
                continue
            stem = name.rsplit(".", 1)[0] if "." in name else name
            crc = f"{zlib.crc32(stem.encode('utf-8')) & 0xFFFFFFFF:08X}"
            if crc in seen or not has_full(crc):
                continue
            seen.add(crc)
            shown = clean_name(name).encode("utf-8")[:55]
            out += crc.encode() + shown + b"\0" * (56 - len(shown))
    return out


def encode(raw, rows):
    recs = b""
    offs = []
    head = 12 + 2 * len(rows)
    head += (-head) % 4
    for is_dir, name, link in rows:
        n, l = name.encode("utf-8"), link.encode("utf-8")
        offs.append((head + len(recs)) // 4)
        r = bytes([is_dir, len(n), len(l), 0]) + n + l
        recs += r + b"\0" * ((-len(r)) % 4)
    if offs and offs[-1] > 0xFFFF:
        raise ValueError("folder index too big")
    out = b"VMI1" + struct.pack(">HHI", len(rows), raw, 0) + b"".join(struct.pack(">H", o) for o in offs)
    out += b"\0" * ((-len(out)) % 4)
    return out + recs + b"\0" * 256     # the menu reads a whole record's worth


def walk(root):
    tree = {}
    for dirpath, dirnames, filenames in os.walk(root):
        rel = "/" + os.path.relpath(dirpath, root).replace(os.sep, "/")
        rel = "/" if rel == "/." else rel
        if rel.startswith("/VMENU") or rel.startswith("/MEGA"):
            dirnames[:] = []
            continue
        entries = []
        for n in dirnames + filenames:
            st = os.lstat(os.path.join(dirpath, n))
            if getattr(st, "st_flags", 0) & stat.UF_HIDDEN:
                continue                        # the cart hides these (DIR_OPT_HIDESYS)
            entries.append((n, n in dirnames))
        dirnames[:] = [d for d in dirnames if not d.startswith(".")]
        tree[rel] = entries
    return tree


def write(root, result):
    out = os.path.join(root, "VMENU", "IDX")
    if os.path.isdir(out):
        shutil.rmtree(out)                      # only our own generated lists
    n = 0
    for path, (raw, rows) in result.items():
        if not rows and path != "/":
            continue
        sub, fn = idx_name(path)
        os.makedirs(os.path.join(out, sub), exist_ok=True)
        with open(os.path.join(out, sub, fn), "wb") as f:
            f.write(encode(raw, rows))
        n += 1
    full = os.path.join(root, "VMENU", "FULL")
    show = show_list(result, lambda crc: os.path.exists(os.path.join(full, crc[0], crc + ".VMA")))
    with open(os.path.join(root, "VMENU", "SHOW.LST"), "wb") as f:
        f.write(show)
    print(f"{len(show) // 64} games in the attract mode", file=sys.stderr)
    return n


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    result = build(walk(a.root))
    if a.dry_run:
        for path in sorted(result):
            raw, rows = result[path]
            print(f"{path}  ({raw} on card, {len(rows)} listed)")
            for is_dir, name, link in rows:
                print(f"    {'[dir] ' if is_dir else ''}{name}{'   <- ' + link if link else ''}")
        return
    print(f"wrote {write(a.root, result)} folder lists to {a.root}/VMENU/IDX", file=sys.stderr)


if __name__ == "__main__":
    main()
