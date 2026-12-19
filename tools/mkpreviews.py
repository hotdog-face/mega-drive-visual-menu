"""mkpreviews.py: the small screen previews Settings shows (assets/preview).

Each PNG is an emulator capture of a theme (or the screensaver); it becomes a
16 x 12 tile (128 x 96) single-palette .vma, written as assets/preview/<NAME>.VMA.
install_sd.py copies them to VMENU/PREVIEW/ on the card; mkdemo.py embeds them.

  mkpreviews.py      (re-run after a theme's look changes, with fresh captures)
"""
import os
import sys
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vmart

HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets", "preview")
for fn in sorted(os.listdir(HERE)):
    if not fn.endswith(".png") or fn.endswith(".check.png"):
        continue
    im = Image.open(os.path.join(HERE, fn)).convert("RGB")
    w, h = im.size
    if h > w * 0.75 + 8:                 # a window capture: drop the title bar
        im = im.crop((0, h - int(w * 0.75), w, h))
    im = im.resize((128, 96), Image.LANCZOS)
    blob, prev = vmart.convert(im, 16, 12, npal=1)
    name = fn[:-4].upper() + ".VMA"
    open(os.path.join(HERE, name), "wb").write(blob)
    prev.save(os.path.join(HERE, fn[:-4] + ".check.png"))
    print(name, len(blob), "bytes", (len(blob) - 104 - 384) // 32, "tiles")
