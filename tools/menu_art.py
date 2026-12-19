#!/usr/bin/env python3
"""menu_art.py OUT: art for menu rows that aren't games or folders (fill_art.MENU_ROWS).

Jukebox: a VU meter / equaliser scene in the menu's colours, so Broadcast and the other themes show
a picture there instead of a black screen. Written as the same kinds title_card.make writes."""
import math, os, random, sys
from PIL import Image, ImageDraw
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import title_card


def jukebox(name, path, w, h, top=0):
    rnd = random.Random(7)
    im = Image.new("RGB", (w, h), (14, 10, 40))
    d = ImageDraw.Draw(im)
    for y in range(h):                                  # dusk gradient, in 8 hard bands like the console would
        t = (y * 8 // h) / 8
        d.line([(0, y), (w, y)], fill=(int(14 + 60 * t), int(10 + 8 * t), int(40 + 50 * t)))
    n = 16
    gap = max(2, w // 80)
    bw = (w - gap * (n + 1)) / n
    base = h - h // 7
    seg = max(4, h // 28)
    for i in range(n):
        lvl = 0.35 + 0.6 * abs(math.sin(i * 0.55 + 0.6)) * (0.75 + 0.25 * rnd.random())
        segs = int((base - top - h * 0.12) * lvl / seg)
        x0 = gap + i * (bw + gap)
        for s in range(segs):
            y1 = base - s * seg
            f = s / max(1, (base - top) / seg)
            col = (40, 230, 255) if f < 0.45 else (210, 255, 30) if f < 0.7 else (255, 60, 150)
            d.rectangle([x0, y1 - seg + 2, x0 + bw, y1], fill=col)
        d.rectangle([x0, base - segs * seg - seg // 2 - 2, x0 + bw, base - segs * seg - seg // 2], fill=(255, 255, 255))
    d.rectangle([0, base + 3, w, h], fill=(10, 6, 28))
    return im


if __name__ == "__main__":
    out = sys.argv[1]
    title_card.card, keep = jukebox, title_card.card
    print("Jukebox", title_card.make(out, "Jukebox", None, ()))
    title_card.card = keep
