#!/usr/bin/env python3
"""mkrelease.py [VERSION] : assemble dist/VisualMenu-VERSION/ (and a .zip) for people to download.

Contents: the menu (build/vmenu.md, run `make` first), release/vmenu_setup.py and README.md,
and lib/ with the art and list tools it runs. Nothing copyrighted by others goes in: no games,
no box art, no Krikzz OS files (the setup tool downloads art on the user's computer and keeps
the user's own copy of Krikzz's menu).
"""
import datetime
import os
import shutil
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LIB = ["vmart.py", "fetch_art.py", "theme_art.py", "mkindex.py", "mksmart.py", "vma_cap.py"]

ver = sys.argv[1] if len(sys.argv) > 1 else datetime.date.today().strftime("%Y.%m.%d")
out = os.path.join(ROOT, "dist", f"VisualMenu-{ver}")
if os.path.exists(out):
    shutil.rmtree(out)                          # our own build output only
os.makedirs(os.path.join(out, "lib", "preview"))
menu = os.path.join(ROOT, "build", "vmenu.md")
assert os.path.getsize(menu) == 0x40000, "run make first"
shutil.copyfile(menu, os.path.join(out, "vmenu.md"))
for f in ("vmenu_setup.py", "README.md", "LICENSE.md"):
    shutil.copyfile(os.path.join(ROOT, "release", f), os.path.join(out, f))
for f in LIB:
    shutil.copyfile(os.path.join(HERE, f), os.path.join(out, "lib", f))
pv = os.path.join(ROOT, "assets", "preview")
for f in sorted(os.listdir(pv)):
    if f.endswith(".VMA"):
        shutil.copyfile(os.path.join(pv, f), os.path.join(out, "lib", "preview", f))
shutil.copyfile(os.path.join(ROOT, "release", "USEOS.TXT"), os.path.join(out, "lib", "USEOS.TXT"))
# music and video: the converters, the FM song compiler and the prebuilt video player
if os.path.isdir(os.path.join(ROOT, "music")):         # the public repo: music/ and video/ inside it
    MUS, VID = os.path.join(ROOT, "music"), os.path.join(ROOT, "video")
    SONGC = INST = MIDI = MUS
else:                                                    # the workshop: md-chip and md-video next door
    WS = os.path.dirname(ROOT)
    MUS, VID = os.path.join(WS, "md-chip"), os.path.join(WS, "md-video")
    SONGC, INST, MIDI = os.path.join(MUS, "disc", "tools"), os.path.join(MUS, "disc", "songs"), MUS
if not os.path.exists(os.path.join(VID, "build", "player.bin")):
    import subprocess
    subprocess.run(["make", "-s", "-C", VID], check=True)
MEDIA = [(os.path.join(HERE, "mkmusic.py"), "mkmusic.py"), (os.path.join(HERE, "mkfms.py"), "mkfms.py"),
         (os.path.join(SONGC, "songc.py"), "songc.py"), (os.path.join(SONGC, "mdsong.py"), "mdsong.py"),
         (os.path.join(INST, "instruments.py"), "instruments.py"), (os.path.join(MIDI, "midi2song.py"), "midi2song.py"),
         (os.path.join(VID, "tools", "encode.py"), "encode.py"),
         (os.path.join(VID, "build", "player.bin"), "player.bin"),
         (os.path.join(ROOT, "assets", "fm", "samples.json"), os.path.join("fm", "samples.json"))]
os.makedirs(os.path.join(out, "lib", "fm"))
for src, dst in MEDIA:
    shutil.copyfile(src, os.path.join(out, "lib", dst))
z = out + ".zip"
with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED) as zf:
    for dp, _, fs in os.walk(out):
        for f in fs:
            p = os.path.join(dp, f)
            zf.write(p, os.path.relpath(p, os.path.dirname(out)))
print(out)
print(z, os.path.getsize(z), "bytes")
