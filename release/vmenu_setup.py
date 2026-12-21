#!/usr/bin/env python3
"""Visual Menu setup: puts the Visual Menu on a Mega EverDrive Pro SD card.

Put the EverDrive's SD card in your computer, then:

  python3 vmenu_setup.py install CARD     install the menu, fetch art, build the lists
  python3 vmenu_setup.py update CARD      after adding or removing games: art + lists only
  python3 vmenu_setup.py uninstall CARD   put Krikzz's menu back
  python3 vmenu_setup.py check CARD       say what is installed, change nothing
  python3 vmenu_setup.py music CARD FILES  add songs to the Jukebox (audio files, or .mid for the FM chip)
  python3 vmenu_setup.py video CARD FILES  add videos (any video file) to the Videos folder

CARD is the SD card's folder: /Volumes/NAME on a Mac, E:\\ on Windows, /media/you/NAME on Linux.

What it changes on the card:
  MEGA/megaos.dat     becomes the Visual Menu (the menu the cart starts at power-on)
  MEGA/krikzz-os.dat  a copy of Krikzz's menu, which the Visual Menu uses to start some games
  VMENU/              art, folder lists, settings (everything the menu reads)
Your games and saves are never moved, renamed or deleted. Before anything is written the
card's MEGA folder is copied to backups/ next to this script.

Art comes from the libretro-thumbnails project and game details from the LaunchBox games
database, downloaded on this computer the first time (and cached for next time).
Needs Python 3.9+. The art also needs Pillow and NumPy: if they're missing, the setup offers to
install them into work/pyenv next to this script (nothing else on your computer changes).
music and video also need ffmpeg; MIDI songs also need pretty_midi (python3 -m pip install pretty_midi).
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


# ------------------------------------------------------------------ Python packages
PYENV = os.path.join(WORK, "pyenv")


def have_art_packages():
    try:
        import PIL.Image  # noqa: F401
        import numpy  # noqa: F401
        return True
    except ImportError:
        return False


def ensure_art_packages(required):
    """Pillow and NumPy make the art. If they're missing, offer to install them into work/pyenv
    (a private Python environment next to this script) and run again from there. Returns False if
    they're still missing and the caller can carry on without art; exits if `required`."""
    if have_art_packages():
        return True
    in_pyenv = os.path.abspath(sys.prefix) == os.path.abspath(PYENV)
    py = os.path.join(PYENV, "Scripts", "python.exe") if os.name == "nt" else os.path.join(PYENV, "bin", "python3")
    if not in_pyenv and os.path.exists(py):  # installed on an earlier run: use it
        restart_in(py)
    howto = ("Install them yourself with:  python3 -m pip install pillow numpy\n"
             "(Windows: py -m pip install pillow numpy), then run this again.")
    if not in_pyenv and sys.stdin.isatty():
        say("The art needs two Python packages that aren't installed here: Pillow and NumPy.")
        try:
            ans = input("Install them now, just for the Visual Menu setup (work/pyenv, about 60 MB)? [Y/n] ")
        except EOFError:
            ans = "n"
            print()
        if ans.strip().lower() in ("", "y", "yes"):
            import subprocess
            try:
                if not os.path.exists(py):
                    subprocess.check_call([sys.executable, "-m", "venv", PYENV])
                subprocess.check_call([py, "-m", "pip", "install", "--disable-pip-version-check", "-q", "pillow", "numpy"])
            except (subprocess.CalledProcessError, OSError) as e:
                say(f"Couldn't install them ({e}).")
                say(howto)
            else:
                say("Installed. Carrying on...")
                restart_in(py)
    else:
        say("Pillow and NumPy aren't installed, so there's no art this time.")
        say(howto)
    if required:
        sys.exit(1)
    return False


def restart_in(py):
    """Run this same command again with the Python in work/pyenv."""
    sys.stdout.flush()
    if os.name == "nt":  # execv doesn't replace the process on Windows
        import subprocess
        sys.exit(subprocess.call([py] + sys.argv))
    os.execv(py, [py] + sys.argv)


def card_basics(card):
    """What the menu needs to start games, art or not: the VMENU folder (it writes there before every
    launch) and USEOS.TXT (games that start through Krikzz's menu)."""
    os.makedirs(os.path.join(card, "VMENU"), exist_ok=True)
    useos = os.path.join(card, "VMENU", "USEOS.TXT")
    if not os.path.exists(useos):
        shutil.copyfile(os.path.join(HERE, "lib", "USEOS.TXT"), useos)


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
    # downloaded art first, then the pictures made for your own videos (so an update keeps them)
    for kind, src_dir in [(k, os.path.join(a, k)) for a in (art, os.path.join(WORK, "art-media")) for k in KINDS]:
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


# ------------------------------------------------------------------ music and video
AUDIO_EXTS = (".flac", ".m4a", ".mp3", ".ogg", ".opus", ".wav", ".aif", ".aiff", ".aac", ".wma", ".mka")
MIDI_EXTS = (".mid", ".midi")
VIDEO_EXTS = (".mp4", ".mkv", ".mov", ".avi", ".webm", ".m4v", ".mpg", ".mpeg", ".wmv", ".ts")
MAX_TRACKS = 64                   # the jukebox's limit
FONTS = ["/System/Library/Fonts/Supplemental/DIN Condensed Bold.ttf", "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
         "C:/Windows/Fonts/arialbd.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
         "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf"]


def need_ffmpeg():
    if not (shutil.which("ffmpeg") and shutil.which("ffprobe")):
        sys.exit("This needs ffmpeg (with ffprobe). Mac: brew install ffmpeg   Windows: winget install ffmpeg   "
                 "Linux: sudo apt install ffmpeg")


def font(size):
    from PIL import ImageFont
    for p in FONTS:
        if os.path.exists(p):
            try:
                return ImageFont.truetype(p, size)
            except OSError:
                pass
    try:
        return ImageFont.load_default(size)
    except TypeError:
        return ImageFont.load_default()


def latin1(s, n=60):
    """The menu's fonts are Latin-1: keep what it can draw, and no | (the list's separator)."""
    s = " ".join(str(s).replace("|", "/").split())[:n]
    return s.encode("latin-1", "replace").decode("latin-1")


def probe(path):
    import json
    import subprocess
    out = subprocess.run(["ffprobe", "-v", "quiet", "-print_format", "json", "-show_format", "-show_streams", path],
                         capture_output=True, text=True).stdout
    try:
        return json.loads(out)
    except ValueError:
        return {}


def expand(paths, exts):
    files = []
    for p in paths:
        if os.path.isdir(p):
            for root, _, fs in sorted(os.walk(p)):
                files += [os.path.join(root, f) for f in sorted(fs) if f.lower().endswith(exts) and not f.startswith("._")]
        elif os.path.isfile(p):
            files.append(p)
        else:
            sys.exit(f"{p}: not found")
    return files


def name_from_file(path):
    """"Artist - Title.mp3" -> ("Title", "Artist"); otherwise the file name is the title."""
    stem = os.path.splitext(os.path.basename(path))[0].replace("_", " ")
    if " - " in stem:
        a, t = stem.split(" - ", 1)
        return t.strip(), a.strip()
    return stem.strip(), ""


def title_card(w, h, title, sub, seed):
    """A plain cover when a song or clip has no picture: colour from the name, big title."""
    from PIL import Image, ImageDraw
    hue = zlib.crc32(seed.encode("utf-8")) % 360
    import colorsys
    c1 = tuple(int(v * 255) for v in colorsys.hsv_to_rgb(hue / 360, 0.75, 0.85))
    c2 = tuple(int(v * 255) for v in colorsys.hsv_to_rgb(((hue + 40) % 360) / 360, 0.85, 0.35))
    im = Image.new("RGB", (w, h), c2)
    d = ImageDraw.Draw(im)
    for y in range(h):                                  # diagonal-ish two-tone, posterises well
        d.line([(0, y), (w, y)], fill=c1 if y < h * 0.62 else c2)
    words, size = title.upper(), max(10, h // 5)
    f = font(size)
    while d.textlength(words, font=f) > w * 0.9 and size > 8:
        size -= 1
        f = font(size)
    d.text((w / 2, h * 0.36), words, font=f, fill=(255, 255, 255), anchor="mm")
    if sub:
        d.text((w / 2, h * 0.8), latin1(sub, 30).upper(), font=font(max(8, h // 10)), fill=(255, 255, 255), anchor="mm")
    return im


def song_cover(path, title, artist):
    """The song's own picture: embedded art, else cover/folder/front.jpg next to it, else a title card."""
    import subprocess
    import tempfile
    from PIL import Image
    tmp = os.path.join(tempfile.mkdtemp(prefix="vmenu-"), "cover.png")
    subprocess.run(["ffmpeg", "-v", "quiet", "-y", "-i", path, "-an", "-map", "0:v:0", "-frames:v", "1", tmp],
                   capture_output=True)
    if os.path.isfile(tmp) and os.path.getsize(tmp):
        return Image.open(tmp).convert("RGB")
    d = os.path.dirname(os.path.abspath(path))
    for fn in sorted(os.listdir(d)):
        if os.path.splitext(fn)[0].lower() in ("cover", "folder", "front", "album") and \
                fn.lower().endswith((".jpg", ".jpeg", ".png", ".webp")):
            return Image.open(os.path.join(d, fn)).convert("RGB")
    return title_card(224, 224, title, artist, title + artist)


def square(img):
    w, h = img.size
    s = min(w, h)
    return img.crop(((w - s) // 2, (h - s) // 2, (w - s) // 2 + s, (h - s) // 2 + s))


def read_tracks(music):
    p = os.path.join(music, "TRACKS.TXT")
    if not os.path.isfile(p):
        return []
    return [l for l in open(p, encoding="latin-1").read().splitlines() if l.strip()]


def next_name(lines, prefix, ext):
    used = {l.split("|")[0].upper() for l in lines}
    for n in range(1, 100):
        nm = f"{prefix}{n:02d}.{ext}"
        if nm not in used:
            return nm
    sys.exit("No free track numbers left")


def fm_compile(song_py):
    """A song file (md-music's song language) -> the jukebox's .FMS bytes."""
    import json
    import importlib
    os.environ.setdefault("VMENU_FM_KIT", os.path.join(HERE, "lib", "fm", "samples.json"))
    import mkfms
    songc = importlib.import_module("songc")
    inst_mod = mkfms.load_module(os.path.join(HERE, "lib", "instruments.py"), "instruments")
    inst = {"fm": {n: k for k, n in enumerate(inst_mod.FM)}, "psg": {n: k for k, n in enumerate(inst_mod.PSG)}}
    kit = json.load(open(os.environ["VMENU_FM_KIT"]))
    samples = {s["name"]: k for k, s in enumerate(kit["samples"])}
    s, c, data, worst, pool = mkfms.compile_one(song_py, songc, inst_mod, inst, samples)
    return data, c["frames"] / 60.0


def cmd_music(card, paths, title=None, artist=None, album="", year="", genre="", seconds=0, patches=None):
    import subprocess
    import tempfile
    ensure_art_packages(required=True)
    import mkmusic
    import vmart
    need_ffmpeg()
    check_card(card)
    files = expand(paths, AUDIO_EXTS + MIDI_EXTS)
    if not files:
        sys.exit("No songs found (audio files or .mid)")
    music = os.path.join(card, "VMENU", "MUSIC")
    os.makedirs(os.path.join(music, "ART"), exist_ok=True)
    lines = read_tracks(music)
    if len(lines) + len(files) > MAX_TRACKS:
        sys.exit(f"The jukebox holds {MAX_TRACKS} tracks: it has {len(lines)}, and this adds {len(files)}.")
    for f in files:
        info = probe(f) if not f.lower().endswith(MIDI_EXTS) else {}
        tags = {k.lower(): v for k, v in info.get("format", {}).get("tags", {}).items()}
        t0, a0 = name_from_file(f)
        t = title or tags.get("title") or t0
        a = artist or tags.get("artist") or tags.get("album_artist") or a0
        al, yr, gn = album or tags.get("album", ""), year or tags.get("date", "")[:4], genre or tags.get("genre", "")
        if f.lower().endswith(MIDI_EXTS):
            name = next_name(lines, "F", "FMS")
            work = tempfile.mkdtemp(prefix="vmenu-")
            song_py = os.path.join(work, "song.py")
            cmd = [sys.executable, os.path.join(HERE, "lib", "midi2song.py"), f, song_py, "--title", latin1(t, 40),
                   "--sub", latin1(a, 40)]
            if patches:
                cmd += ["--patches", patches]
            if seconds:
                cmd += ["--max-sec", str(seconds)]
            r = subprocess.run(cmd, capture_output=True, text=True)
            if r.returncode:
                sys.exit(f"{f}: couldn't arrange it for the FM chip:\n{r.stderr[-800:]}\n"
                         "(MIDI needs: python3 -m pip install pretty_midi)")
            data, secs = fm_compile(song_py)
            write_data(data, os.path.join(music, name))
            gn = gn or "FM"
        else:
            name = next_name(lines, "T", "PCM")
            mkmusic.convert(f, os.path.join(music, name), seconds)
            secs = os.path.getsize(os.path.join(music, name)) / mkmusic.RATE
        cover = square(song_cover(f, t, a))
        write_data(vmart.convert(cover, 14, 14, npal=2)[0], os.path.join(music, "ART", name.split(".")[0] + ".VMA"))
        lines.append("|".join(latin1(x) for x in (name, t, a, al, yr, gn)))
        say(f"  {name}  {int(secs) // 60}:{int(secs) % 60:02d}  {t}" + (f" - {a}" if a else ""))
    write_data(("\n".join(lines) + "\n").encode("latin-1"), os.path.join(music, "TRACKS.TXT"))
    tidy(card)
    say(f"The jukebox now has {len(lines)} tracks. It's the Jukebox row in the library.")


def video_art(frame, title, sub):
    """Every picture the menu shows for a game, made from a frame of the clip and its title."""
    import struct
    from PIL import Image, ImageDraw
    import theme_art
    import vma_cap
    import vmart

    def poster(w, h, band=0.24):
        im = theme_art.cover(frame, w, h).convert("RGB")
        d = ImageDraw.Draw(im)
        top = int(h * (1 - band))
        d.rectangle([0, top, w, h], fill=(10, 10, 16))
        d.line([0, top, w, top], fill=(230, 40, 50), width=max(2, h // 80))
        size = int(h * band * 0.5)
        f = font(size)
        while d.textlength(title.upper(), font=f) > w * 0.92 and size > 8:
            size -= 1
            f = font(size)
        d.text((w / 2, top + (h - top) * 0.42), title.upper(), font=f, fill=(255, 255, 255), anchor="mm")
        d.text((w / 2, top + (h - top) * 0.8), sub.upper(), font=font(max(8, int(h * band * 0.2))),
               fill=(255, 150, 150), anchor="mm")
        return im.convert("RGBA")

    box = poster(240, 320)
    snap = theme_art.cover(frame, 320, 224).convert("RGBA")
    kinds = {"box": vmart.convert(box, 15, 20)[0], "snap": vmart.convert(snap, 15, 11)[0],
             "title": vmart.convert(poster(320, 224), 15, 11)[0], "sbox": vmart.convert(box, 13, 18, npal=2)[0],
             "full": vma_cap.cap_blob(vmart.convert(snap, 40, 28, npal=2)[0], FULL_TILES),
             "stkb": theme_art.convert_rgba(theme_art.sticker(theme_art.fit_rgba(box, 116, 160), angle=-4, shadow=(6, 6))),
             "stks": theme_art.convert_rgba(theme_art.sticker(theme_art.cover(snap, 128, 96).convert("RGBA"), angle=4,
                                                              shadow=(5, 5)))}
    dev, gen = b"Video", latin1(sub, 31).encode("latin-1")
    kinds["meta"] = (b"VMM1" + struct.pack(">HBB", 0, 0, 0) +
                     b"".join(struct.pack(">H", vmart.to_md(c)) for c in theme_art.key_colours(box)[:3]) +
                     bytes([len(dev)]) + dev + bytes([len(gen)]) + gen)
    return kinds


def cmd_video(card, paths, title=None, folder="Videos", mode="h32", fps=15, rate=150):
    import subprocess
    import tempfile
    ensure_art_packages(required=True)
    from PIL import Image
    need_ffmpeg()
    check_card(card)
    files = expand(paths, VIDEO_EXTS)
    if not files:
        sys.exit("No video files found")
    if title and len(files) > 1:
        sys.exit("--title is for one video at a time")
    os.makedirs(os.path.join(card, folder), exist_ok=True)
    os.makedirs(os.path.join(card, "VMENU", "MDV"), exist_ok=True)
    media_art = os.path.join(WORK, "art-media")
    for f in files:
        info = probe(f)
        secs = float(info.get("format", {}).get("duration", 0) or 0)
        t = latin1(title or name_from_file(f)[0], 48)
        safe = "".join(ch for ch in t if ch not in '<>:"/\\|?*').strip(" .") or "Video"
        vid = f"{zlib.crc32(safe.encode('utf-8')) & 0xFFFFFFFF:08X}"
        length = f"{int(secs) // 3600}:{int(secs) % 3600 // 60:02d}:{int(secs) % 60:02d}" if secs >= 3600 \
            else f"{int(secs) // 60}:{int(secs) % 60:02d}"
        say(f"Encoding {os.path.basename(f)} ({length}) as \"{t}\". Long clips take a while: roughly "
            f"{max(1, round(secs / 60 * 1.5))} min on a fast computer.")
        work = tempfile.mkdtemp(prefix="vmenu-")
        rom, mdv = os.path.join(work, "launcher.md"), os.path.join(work, "stream.mdv")
        cmd = [sys.executable, os.path.join(HERE, "lib", "encode.py"), f, "-o", rom, "--title", t,
               "--mode", mode, "--fps", str(fps), "--rate", str(rate), "--seek-every", "5",
               "--stream", f"VMENU/MDV/{vid}.MDV", "--stream-out", mdv]
        if secs > 20 * 60:
            cmd += ["--frame-cache", os.path.join(work, "frames.cache")]   # long films don't fit in RAM
        env = dict(os.environ, VMENU_PLAYER=os.path.join(HERE, "lib", "player.bin"))
        r = subprocess.run(cmd, env=env)
        if r.returncode:
            sys.exit(f"{f}: the encoder stopped (see above)")
        if os.path.isfile(mdv):
            with open(mdv, "rb") as src:
                copy_big(src, os.path.join(card, "VMENU", "MDV", vid + ".MDV"))
        with open(rom, "rb") as src:
            write_verified(src.read(), os.path.join(card, folder, safe + ".md"))
        # its pictures in the menu: a frame from a quarter of the way in
        png = os.path.join(work, "frame.png")
        subprocess.run(["ffmpeg", "-v", "quiet", "-y", "-ss", str(secs * 0.25), "-i", f, "-frames:v", "1", png])
        frame = Image.open(png).convert("RGB") if os.path.isfile(png) else title_card(320, 224, t, "", t)
        for kind, blob in video_art(frame, t, f"Video {length}").items():
            os.makedirs(os.path.join(media_art, kind), exist_ok=True)
            write_data(blob, os.path.join(media_art, kind, safe + ".vma"))
            sub, nm = art_name(safe)
            dst = os.path.join(card, "VMENU", kind.upper(), sub)
            os.makedirs(dst, exist_ok=True)
            write_data(blob, os.path.join(dst, nm))
        shutil.rmtree(work, ignore_errors=True)
        say(f"  {folder}/{safe}.md" + (f" + VMENU/MDV/{vid}.MDV" if os.path.isfile(os.path.join(card, 'VMENU', 'MDV', vid + '.MDV')) else ""))
    build_lists(card)
    tidy(card)
    say(f"Done. The videos are in the {folder} folder in the menu.")


def copy_big(src, dst):
    tmp = dst + ".TMP"
    with open(tmp, "wb") as out:
        shutil.copyfileobj(src, out, 4 << 20)
        out.flush()
        os.fsync(out.fileno())
    os.replace(tmp, dst)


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
    vm = os.path.isdir(os.path.join(card, "VMENU"))
    say("VMENU folder: " + ("yes" if vm else "no"))
    if ours and not vm:
        say("Without VMENU the Visual Menu can't start games. Run: python3 vmenu_setup.py update " + card)
    say("Pillow and NumPy (for the art): " + ("yes" if have_art_packages() else
        "yes, in work/pyenv" if os.path.isdir(PYENV) else "no"))


def cmd_install(card, jobs, menu_only=False):
    mega = check_card(card)
    backup(card, mega)
    install_menu(mega)
    card_basics(card)
    if not menu_only:
        cmd_update(card, jobs, check=False)
    tidy(card)
    say("Done. Eject the card safely, put it back in the cart and turn the console on.")


def cmd_update(card, jobs, check=True):
    if check:
        check_card(card)
    # lists first: they need nothing extra, and with them (and VMENU) every game starts
    card_basics(card)
    build_lists(card)
    if ensure_art_packages(required=False):
        art = make_art(card, jobs)
        copy_art(art, card)
    else:
        say("Games will start, but without box art. Run update again once Pillow and NumPy are installed.")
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
    ap.add_argument("command", choices=("install", "update", "uninstall", "check", "music", "video"))
    ap.add_argument("card")
    ap.add_argument("files", nargs="*", help="music / video: files or folders to add")
    ap.add_argument("--jobs", type=int, default=8, help="art downloads at once (default 8)")
    ap.add_argument("--menu-only", action="store_true", help="install: only the menu file, no art or lists")
    ap.add_argument("--title", help="music / video: the title (default: from the file's tags or name)")
    ap.add_argument("--artist", help="music: the artist")
    ap.add_argument("--album", default="", help="music: the album")
    ap.add_argument("--year", default="", help="music: the year")
    ap.add_argument("--genre", default="", help="music: the genre")
    ap.add_argument("--seconds", type=float, default=0, help="music: keep only the first N seconds")
    ap.add_argument("--patches", help="music, MIDI: FM sounds for bass,lead,counter,chords,pad "
                                      "(default pbass,brass,epiano,epiano,pad; see lib/instruments.py)")
    ap.add_argument("--folder", default="Videos", help="video: the card folder for videos (default Videos)")
    ap.add_argument("--wide", action="store_true", help="video: 320 pixels wide instead of 256 (H40)")
    ap.add_argument("--fps", type=float, default=15, help="video: frames a second, 10 to 30 (default 15)")
    ap.add_argument("--rate", type=float, default=150, help="video: KB a second (default 150; more = sharper, bigger)")
    a = ap.parse_args()
    card = os.path.abspath(a.card)
    if a.command in ("music", "video") and not a.files:
        ap.error(f"{a.command}: name the files or folders to add")
    if a.command == "check":
        cmd_check(card)
    elif a.command == "install":
        cmd_install(card, a.jobs, a.menu_only)
    elif a.command == "update":
        cmd_update(card, a.jobs)
    elif a.command == "music":
        cmd_music(card, a.files, a.title, a.artist, a.album, a.year, a.genre, a.seconds, a.patches)
    elif a.command == "video":
        cmd_video(card, a.files, a.title, a.folder, "h40" if a.wide else "h32", a.fps, a.rate)
    else:
        cmd_uninstall(card)


if __name__ == "__main__":
    main()
