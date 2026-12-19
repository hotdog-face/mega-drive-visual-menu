#!/usr/bin/env python3
"""title_card.py OUT NAME [NAME ...] [--kind tools|homebrew|...]: original title-card art for things
with no box art anywhere (tools, homebrew, hacks, folders). Only fills kinds that are missing, so a game
with a real screenshot keeps it and gets a card for its box.

Card: deep colour from the name, a bold diagonal band, a small category tag, the title in DIN Condensed."""
import hashlib, colorsys, os, re, sys
from PIL import Image, ImageDraw, ImageFont
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vmart, theme_art

FONT = "/System/Library/Fonts/Supplemental/DIN Condensed Bold.ttf"
SMALL = "/System/Library/Fonts/Supplemental/DIN Alternate Bold.ttf"


def title_of(name):
    t = re.sub(r"^(zJPN-|\d{1,3}\.?\s+)", "", name)
    t = re.sub(r"\s*[\(\[].*$", "", t).strip()
    return t or name


def credit_of(name):
    tags = re.findall(r"[\(\[]([^\)\]]*)[\)\]]", name)
    tail = re.sub(r".*[\)\]]\s*", "", name) if re.search(r"[\)\]]", name) else ""
    keep = [t for t in tags if not re.fullmatch(r"(USA|Europe|Japan|World|J|U|E|JU|En|Unl|!|Rev.*)", t)]
    return "  /  ".join(keep[:2] + ([tail] if tail else []))[:40]


def tag_of(name, path):
    n, p = name.lower(), (path or "").lower()
    if "tools & service" in p or re.search(r"test|program|check|tester|diagnostic|replay|cdx|gems|midi|player", n):
        return "TOOL"
    if "music" in n or "/music" in p: return "MUSIC"
    if "/videos" in p: return "VIDEO"
    if "hack" in n: return "HACK"
    if "t+eng" in n: return "TRANSLATION"
    if "(pd)" in n or "unl" in n or "itch" in p or "homebrew" in p: return "HOMEBREW"
    if path is None or not os.path.splitext(path)[1]: return "FOLDER"
    return {".nes": "NES", ".32x": "32X", ".cue": "SEGA CD", ".iso": "SEGA CD"}.get(os.path.splitext(p)[1], "GENESIS")


def colours(name):
    h = int(hashlib.md5(name.encode()).hexdigest()[:6], 16)
    hue = (h % 360) / 360
    bg = tuple(int(c * 255) for c in colorsys.hsv_to_rgb(hue, 0.75, 0.32))
    band = tuple(int(c * 255) for c in colorsys.hsv_to_rgb((hue + 0.08) % 1, 0.85, 0.95))
    return bg, band


def wrap(draw, text, font, width):
    words, lines, cur = text.split(), [], ""
    for w in words:
        t = (cur + " " + w).strip()
        if draw.textlength(t, font=font) <= width or not cur:
            cur = t
        else:
            lines.append(cur); cur = w
    return lines + [cur]


def card(name, path, w, h, top=0):
    """top: lines kept clear for the menu's top strip (the full-screen backdrop)."""
    bg, band = colours(name)
    im = Image.new("RGB", (w, h), bg)
    d = ImageDraw.Draw(im)
    # diagonal band across the lower part, and a thin echo line
    y0 = int(h * (0.62 if h > w else 0.80))
    d.polygon([(0, y0), (w, y0 - h * 0.22), (w, y0 - h * 0.10), (0, y0 + h * 0.12)], fill=band)
    d.line([(0, y0 + h * 0.17), (w, y0 - h * 0.05)], fill=band, width=max(2, h // 80))
    tag = tag_of(name, path)
    fs = ImageFont.truetype(SMALL, max(10, h // 16))
    tw = d.textlength(tag, font=fs)
    pad = h // 40
    m = h // 14 + top
    d.rectangle([w // 14, m, w // 14 + tw + 2 * pad, m + fs.size + pad], fill=band)
    d.text((w // 14 + pad, m + pad // 2), tag, font=fs, fill=bg)
    # title: largest size whose wrapped lines fit the top 55 %
    title = title_of(name).upper()
    for size in range(h // 4, 8, -2):
        f = ImageFont.truetype(FONT, size)
        lines = wrap(d, title, f, w * 0.86)
        if len(lines) * size * 0.95 <= h * 0.40 and all(d.textlength(l, font=f) <= w * 0.86 for l in lines):
            break
    y = m + fs.size + pad * 3
    for l in lines:
        d.text((w // 14, y), l, font=f, fill=(255, 255, 255))
        y += int(size * 0.95)
    cr = credit_of(name)
    if cr:
        fc = ImageFont.truetype(SMALL, max(9, h // 22))
        d.text((w // 14, h - h // 14 - fc.size), cr, font=fc, fill=(235, 235, 235))
    return im


def has(dirs, kind, name):
    return any(os.path.exists(os.path.join(d, kind, name + ".vma")) for d in dirs)


def make(out, name, path=None, dirs=()):
    dirs = list(dirs) + [out]
    box, snap = card(name, path, 240, 320).convert("RGBA"), card(name, path, 320, 224).convert("RGBA")
    made = []

    def save(kind, blob):
        os.makedirs(os.path.join(out, kind), exist_ok=True)
        open(os.path.join(out, kind, name + ".vma"), "wb").write(blob); made.append(kind)
    if not has(dirs, "box", name): save("box", vmart.convert(box, 15, 20)[0])
    if not has(dirs, "snap", name): save("snap", vmart.convert(snap, 15, 11)[0])
    if not has(dirs, "title", name): save("title", vmart.convert(snap, 15, 11)[0])
    if not has(dirs, "sbox", name): save("sbox", vmart.convert(box, 13, 18, npal=2)[0])
    if not has(dirs, "full", name): save("full", vmart.convert(card(name, path, 320, 224, top=22).convert("RGBA"), 40, 28, npal=2)[0])
    if not has(dirs, "stkb", name):
        save("stkb", theme_art.convert_rgba(theme_art.sticker(theme_art.fit_rgba(box, 116, 160), angle=-4,
                                                               shadow=(6, 6), shadow_col=(255, 40, 150))))
    if not has(dirs, "stks", name):
        save("stks", theme_art.convert_rgba(theme_art.sticker(theme_art.cover(snap, 128, 96).convert("RGBA"),
                                                               angle=4, shadow=(5, 5))))
    return made


if __name__ == "__main__":
    out = sys.argv[1]
    for n in sys.argv[2:]:
        print(n, make(out, n))
