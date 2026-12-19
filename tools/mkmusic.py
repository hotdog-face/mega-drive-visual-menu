#!/usr/bin/env python3
"""mkmusic.py: songs -> the jukebox's tracks (VMENU/MUSIC on the card).

Each song becomes T<nn>.PCM: 8-bit unsigned mono at 17547 Hz (the rate
the Z80 player in src/juke.c runs at), about 1.07 MB a minute. TRACKS.TXT lists
them as "T01.PCM|Title|Artist", in the order given (or sorted, for a folder).

  mkmusic.py OUT_DIR song.flac song2.m4a ...     (files, in that order)
  mkmusic.py OUT_DIR "/path/to/a folder"         (every song in it, sorted)
  mkmusic.py /Volumes/NAME/VMENU/MUSIC ...       (straight onto the card)

Options: --seconds N  keep only the first N seconds of each song
         --append     add to the tracks already in OUT_DIR

The sound is made for an 8-bit DAC: a low-pass at 8 kHz (nothing above half
the rate can play anyway), a gentle compressor so quiet parts stay above the
8-bit hiss, and loudness levelled between songs.
"""
import argparse
import json
import os
import subprocess
import sys

RATE = 17547
EXTS = (".flac", ".m4a", ".mp3", ".ogg", ".opus", ".wav", ".aif", ".aiff", ".aac", ".wma", ".mka", ".webm", ".mp4")


def tags(path):
    try:
        out = subprocess.run(["ffprobe", "-v", "quiet", "-print_format", "json", "-show_format", path],
                             capture_output=True, text=True, check=True).stdout
        t = {k.lower(): v for k, v in json.loads(out).get("format", {}).get("tags", {}).items()}
    except Exception:
        t = {}
    title = t.get("title") or os.path.splitext(os.path.basename(path))[0]
    artist = t.get("artist") or t.get("album_artist") or ""
    clean = lambda s: " ".join(s.replace("|", "/").split())[:60]
    return clean(title), clean(artist)


def convert(src, dst, seconds):
    cmd = ["ffmpeg", "-v", "error", "-y", "-i", src, "-vn"]
    if seconds:
        cmd += ["-t", str(seconds)]
    cmd += ["-af", "lowpass=f=8000,acompressor=threshold=0.125:ratio=3:attack=5:release=120,"
                   "loudnorm=I=-12:TP=-1:LRA=9,"
                   f"aresample={RATE}:dither_method=triangular_hp",
            "-ac", "1", "-ar", str(RATE), "-f", "u8", "-acodec", "pcm_u8", dst]
    subprocess.run(cmd, check=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("songs", nargs="+")
    ap.add_argument("--seconds", type=float, default=0)
    ap.add_argument("--append", action="store_true")
    a = ap.parse_args()

    songs = []
    for s in a.songs:
        if os.path.isdir(s):
            for root, _, files in sorted(os.walk(s)):
                songs += [os.path.join(root, f) for f in sorted(files)
                          if f.lower().endswith(EXTS) and not f.startswith("._")]
        else:
            songs.append(s)
    os.makedirs(a.out, exist_ok=True)
    listf = os.path.join(a.out, "TRACKS.TXT")
    lines = []
    if a.append and os.path.exists(listf):
        lines = [l for l in open(listf, encoding="latin-1").read().splitlines() if l.strip()]
    if len(lines) + len(songs) > 64:
        sys.exit(f"the jukebox holds 64 tracks; this would make {len(lines) + len(songs)}")

    total = 0
    for s in songs:
        n = len(lines) + 1
        name = f"T{n:02d}.PCM"
        title, artist = tags(s)
        convert(s, os.path.join(a.out, name), a.seconds)
        size = os.path.getsize(os.path.join(a.out, name))
        total += size
        # the menu draws Latin-1 fonts: drop what it cannot show
        lines.append(f"{name}|{title}|{artist}".encode("latin-1", "replace").decode("latin-1"))
        print(f"{name}  {size / 1e6:5.1f} MB  {size / RATE / 60:4.1f} min  {title} - {artist}")
    with open(listf, "w", encoding="latin-1", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print(f"{len(songs)} tracks, {total / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
