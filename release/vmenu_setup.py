#!/usr/bin/env python3
"""Visual Menu setup: puts the Visual Menu on a Mega EverDrive Pro SD card.

Put the EverDrive's SD card in your computer, then:

  python3 vmenu_setup.py install CARD     install the menu, fetch art, build the lists
  python3 vmenu_setup.py update CARD      after adding or removing games: art + lists only
  python3 vmenu_setup.py uninstall CARD   put Krikzz's menu back
  python3 vmenu_setup.py check CARD       say what is installed, change nothing

CARD is the SD card's folder: /Volumes/NAME on a Mac, E:\\ on Windows, /media/you/NAME on Linux.

What it changes on the card:
  MEGA/megaos.dat     becomes the Visual Menu (the menu the cart starts at power-on)
  MEGA/krikzz-os.dat  a copy of Krikzz's menu, which the Visual Menu uses to start some games
  VMENU/              art, folder lists, settings (everything the menu reads)
Your games and saves are never moved, renamed or deleted. Before anything is written the
card's MEGA folder is copied to backups/ next to this script.

Art comes from the libretro-thumbnails project and game details from the LaunchBox games
database, downloaded on this computer the first time (and cached for next time).
Needs Python 3.9+ with Pillow and numpy:  python3 -m pip install pillow numpy
"""
import argparse
import concurrent.futures as cf
import datetime
import filecmp
import io
import os
import shutil
import sys
import urllib.request
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
MENU = os.path.join(HERE, "vmenu.md")
WORK = os.path.join(HERE, "work")
CACHE = os.path.join(WORK, "cache")
LB_ZIP_URL = "https://gamesdb.launchbox-app.com/Metadata.zip"
os.environ.setdefault("VMENU_CACHE", CACHE)
os.environ.setdefault("VMENU_LB_XML", os.path.join(CACHE, "Metadata.xml"))
sys.path.insert(0, os.path.join(HERE, "lib"))

FULL_TILES = 450                  # the menu's limit for full-screen pictures
KINDS = ("box", "title", "snap", "full", "meta", "sbox", "stkb", "stks")


def say(*a):
    print(*a, flush=True)


# ------------------------------------------------------------------ the card
def is_ours(path):
    """True if this menu file is the Visual Menu (its ROM header says so)."""
    try:
        with open(path, "rb") as f:
            head = f.read(0x200)
    except OSError:
        return False
    return b"VMENU" in head[0x100:0x200]


def check_card(card):
    mega = os.path.join(card, "MEGA")
    if not os.path.isfile(os.path.join(mega, "megaos.dat")):
        sys.exit(f"{card} has no MEGA/megaos.dat: is this the Mega EverDrive Pro's SD card?")
    return mega


def write_verified(src_bytes, dst):
    tmp = dst + ".tmp"
    with open(tmp, "wb") as f:
        f.write(src_bytes)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, dst)
    with open(dst, "rb") as f:
        if f.read() != src_bytes:
            sys.exit(f"{dst} didn't read back the same: stop and check the card")


def backup(card, mega):
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    dst = os.path.join(HERE, "backups", f"MEGA-{stamp}")
    shutil.copytree(mega, dst)
    say(f"Backed up the card's MEGA folder to {dst}")
    return dst


def install_menu(mega):
    os_path = os.path.join(mega, "megaos.dat")
    krikzz = os.path.join(mega, "krikzz-os.dat")
    if not os.path.isfile(MENU):
        sys.exit("vmenu.md is missing from this folder")
    if not is_ours(os_path):
        # Krikzz's menu (new, or put back by a firmware update): keep it as krikzz-os.dat
        with open(os_path, "rb") as f:
            write_verified(f.read(), krikzz)
        say("Kept Krikzz's menu as MEGA/krikzz-os.dat")
    elif not os.path.isfile(krikzz):
        sys.exit("The Visual Menu is installed but MEGA/krikzz-os.dat is gone. Put Krikzz's megaos.dat "
                 "(from his OS download for the Mega EverDrive Pro) in MEGA as krikzz-os.dat and run again.")
    with open(MENU, "rb") as f:
        write_verified(f.read(), os_path)
    say("Installed the Visual Menu as MEGA/megaos.dat")


# ------------------------------------------------------------------ art
def get_launchbox():
    xml = os.environ["VMENU_LB_XML"]
    if os.path.isfile(xml):
        return
    os.makedirs(CACHE, exist_ok=True)
    say("Downloading the LaunchBox games database (years, developers, players, ratings)...")
    try:
        with urllib.request.urlopen(LB_ZIP_URL, timeout=120) as r:
            data = r.read()
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            with z.open("Metadata.xml") as src, open(xml + ".tmp", "wb") as dst:
                shutil.copyfileobj(src, dst)
        os.replace(xml + ".tmp", xml)
    except Exception as e:  # the menu works without it: no year/developer/rating
        say(f"  couldn't get it ({e}); games will have art but fewer details")


def make_art(card, jobs):
    import fetch_art
    import theme_art
    import vma_cap
    art = os.path.join(WORK, "art")
    games = fetch_art.scan(card)
    say(f"{len(games)} games on the card. Fetching art (first run takes a while)...")
    with cf.ThreadPoolExecutor(jobs) as ex:
        futs = [ex.submit(fetch_art.do_game, n, r, art, ("box", "snap", "title"), False) for n, r in games.items()]
        for i, _ in enumerate(cf.as_completed(futs), 1):
            if i % 50 == 0 or i == len(futs):
                say(f"  {i}/{len(futs)}")
    get_launchbox()
    lb = theme_art.lb_meta() if os.path.isfile(os.environ["VMENU_LB_XML"]) else {}
    say("Making the theme pictures...")
    for i, (n, repo) in enumerate(games.items(), 1):
        try:
            theme_art.do_game(n, art, lb, repo)
        except Exception as e:  # one bad picture shouldn't stop the run
            say(f"  skipped {n}: {e}")
        if i % 50 == 0 or i == len(games):
            say(f"  {i}/{len(games)}")
    full = os.path.join(art, "full")
    if os.path.isdir(full):
        for fn in os.listdir(full):
            p = os.path.join(full, fn)
            b = open(p, "rb").read()
            try:
                c = vma_cap.cap_blob(b, FULL_TILES)
            except Exception as e:
                say(f"  couldn't fit {fn}: {e}")
                continue
            if c != b:
                open(p, "wb").write(c)
    theme_art.do_folders(card, art)
    return art


def art_name(game):
    h = f"{zlib.crc32(game.encode('utf-8')) & 0xFFFFFFFF:08X}"
    return h[0], h + ".VMA"


def copy_art(art, card):
    written = 0
    for kind in KINDS:
        src_dir = os.path.join(art, kind)
        if not os.path.isdir(src_dir):
            continue
        for fn in sorted(os.listdir(src_dir)):
            if not fn.endswith(".vma"):
                continue
            sub, name = art_name(fn[:-4])
            dst_dir = os.path.join(card, "VMENU", kind.upper(), sub)
            os.makedirs(dst_dir, exist_ok=True)
            dst, src = os.path.join(dst_dir, name), os.path.join(src_dir, fn)
            if os.path.exists(dst) and filecmp.cmp(dst, src, shallow=False):
                continue
            with open(src, "rb") as f:
                write_data(f.read(), dst)
            written += 1
    pv = os.path.join(HERE, "lib", "preview")
    os.makedirs(os.path.join(card, "VMENU", "PREVIEW"), exist_ok=True)
    for fn in os.listdir(pv):
        with open(os.path.join(pv, fn), "rb") as f:
            write_data(f.read(), os.path.join(card, "VMENU", "PREVIEW", fn))
    useos = os.path.join(card, "VMENU", "USEOS.TXT")
    if not os.path.exists(useos):
        shutil.copyfile(os.path.join(HERE, "lib", "USEOS.TXT"), useos)
    say(f"{written} pictures copied to the card")


def write_data(data, dst):
    tmp = dst + ".TMP"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, dst)


def build_lists(card):
    import mkindex
    import mksmart
    n = mkindex.write(card, mkindex.build(mkindex.walk(card)))
    say(f"{n} folder lists written")
    argv, sys.argv = sys.argv, ["mksmart.py", card]
    try:
        mksmart.main()
    finally:
        sys.argv = argv


def tidy(card):
    """macOS leaves ._ files next to what it writes on FAT cards; the cart would list them."""
    n = 0
    for root in (os.path.join(card, "VMENU"), os.path.join(card, "MEGA")):
        for dirpath, _, files in os.walk(root):
            for fn in files:
                if fn.startswith("._"):
                    os.remove(os.path.join(dirpath, fn))
                    n += 1
    if n:
        say(f"Removed {n} macOS ._ files")


# ------------------------------------------------------------------ commands
def cmd_check(card):
    mega = check_card(card)
    ours = is_ours(os.path.join(mega, "megaos.dat"))
    say("Menu: " + ("Visual Menu" if ours else "Krikzz's menu"))
    say("Krikzz's menu kept as krikzz-os.dat: " + ("yes" if os.path.isfile(os.path.join(mega, "krikzz-os.dat")) else "no"))
    say("VMENU folder: " + ("yes" if os.path.isdir(os.path.join(card, "VMENU")) else "no"))


def cmd_install(card, jobs, menu_only=False):
    mega = check_card(card)
    backup(card, mega)
    install_menu(mega)
    if not menu_only:
        cmd_update(card, jobs, check=False)
    tidy(card)
    say("Done. Eject the card safely, put it back in the cart and turn the console on.")


def cmd_update(card, jobs, check=True):
    if check:
        check_card(card)
    art = make_art(card, jobs)
    copy_art(art, card)
    build_lists(card)
    tidy(card)


def cmd_uninstall(card):
    mega = check_card(card)
    os_path, krikzz = os.path.join(mega, "megaos.dat"), os.path.join(mega, "krikzz-os.dat")
    if not is_ours(os_path):
        say("Krikzz's menu is already the card's menu. Nothing to do.")
        return
    if not os.path.isfile(krikzz):
        sys.exit("MEGA/krikzz-os.dat is missing. Put Krikzz's megaos.dat back from his OS download instead.")
    backup(card, mega)
    with open(krikzz, "rb") as f:
        write_verified(f.read(), os_path)
    say("Krikzz's menu is back. The VMENU folder is only used by the Visual Menu: delete it if you like.")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("install", "update", "uninstall", "check"))
    ap.add_argument("card")
    ap.add_argument("--jobs", type=int, default=8, help="art downloads at once (default 8)")
    ap.add_argument("--menu-only", action="store_true", help="install: only the menu file, no art or lists")
    a = ap.parse_args()
    card = os.path.abspath(a.card)
    if a.command == "check":
        cmd_check(card)
    elif a.command == "install":
        cmd_install(card, a.jobs, a.menu_only)
    elif a.command == "update":
        cmd_update(card, a.jobs)
    else:
        cmd_uninstall(card)


if __name__ == "__main__":
    main()
