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
shutil.copyfile(os.path.join(ROOT, "sd", "VMENU", "USEOS.TXT"), os.path.join(out, "lib", "USEOS.TXT"))
z = out + ".zip"
with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED) as zf:
    for dp, _, fs in os.walk(out):
        for f in fs:
            p = os.path.join(dp, f)
            zf.write(p, os.path.relpath(p, os.path.dirname(out)))
print(out)
print(z, os.path.getsize(z), "bytes")
