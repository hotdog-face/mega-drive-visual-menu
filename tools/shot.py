#!/usr/bin/env python3
"""shot.py: an exact screenshot of our menu from the console's video memory (USB, no camera/TV).

  shot.py [OUT.png] [--scale N]     default reports/shot/<time>.png, scale 2

Asks the menu for VRAM + CRAM (debug "*v"), then draws what the VDP would: plane B, plane A and
sprites, low priority under high, per-line horizontal scroll (the ripple), H/V flips. Vertical
scroll is full-screen (VSRAM). Only works while
our menu is running (not in games or Krikzz's menu: use grab.py for those)."""
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

PLANE_B, PLANE_A, SAT, HSCROLL = 0xE000, 0xC000, 0xF800, 0xFC00
W, H, PW = 320, 224, 64     # 64-cell planes (512 px wide), 32 cells high


def palette(cram):
    pal = []
    for i in range(64):
        c = (cram[i * 2] << 8 | cram[i * 2 + 1]) & 0xEEE
        lv = lambda n: [0, 52, 87, 116, 144, 172, 206, 255][n >> 1]
        pal.append((lv(c & 15), lv(c >> 4 & 15), lv(c >> 8 & 15)))
    return pal


def tile_px(vram, t, x, y, hf, vf):
    sx, sy = (7 - x if hf else x), (7 - y if vf else y)
    b = vram[(t * 32 + sy * 4 + sx // 2) & 0xFFFF]
    return b >> 4 if sx % 2 == 0 else b & 15


def render(vram, cram, vsram=bytes(80)):
    from PIL import Image
    pal = palette(cram)
    # layers: (prio, colour index or 0) per pixel
    lay = {k: [[0] * W for _ in range(H)] for k in ("B0", "A0", "S0", "B1", "A1", "S1")}
    for name, base, off in (("B", PLANE_B, 2), ("A", PLANE_A, 0)):
        vs = (vsram[off] << 8 | vsram[off + 1]) & 0x3FF
        for y0 in range(H):
            y = y0
            hs = vram[HSCROLL + y * 4 + off] << 8 | vram[HSCROLL + y * 4 + off + 1]
            hs = hs - 0x400 if hs & 0x200 else hs & 0x3FF
            yy = (y + vs) % 256
            ty, py = yy // 8, yy % 8
            for x in range(W):
                px_ = (x - hs) % (PW * 8)
                e = vram[base + (ty * PW + px_ // 8) * 2] << 8 | vram[base + (ty * PW + px_ // 8) * 2 + 1]
                ci = tile_px(vram, e & 0x7FF, px_ % 8, py, e >> 11 & 1, e >> 12 & 1)
                if ci:
                    lay[name + str(e >> 15)][y][x] = (e >> 13 & 3) * 16 + ci
    # sprites: linked list from 0, drawn front (first) to back
    order, i, seen = [], 0, set()
    while i not in seen and len(order) < 80:
        seen.add(i); order.append(i)
        i = vram[SAT + i * 8 + 3] & 0x7F
        if i == 0:
            break
    for s in reversed(order):
        e = vram[SAT + s * 8: SAT + s * 8 + 8]
        sy = ((e[0] << 8 | e[1]) & 0x3FF) - 128
        sw, sh = (e[2] >> 2 & 3) + 1, (e[2] & 3) + 1
        at = e[4] << 8 | e[5]
        sx = ((e[6] << 8 | e[7]) & 0x1FF) - 128
        t0, p, hf, vf, pr = at & 0x7FF, at >> 13 & 3, at >> 11 & 1, at >> 12 & 1, at >> 15
        for cx in range(sw):
            for cy in range(sh):
                tx = sw - 1 - cx if hf else cx
                tyy = sh - 1 - cy if vf else cy
                t = t0 + tx * sh + tyy
                for y in range(8):
                    for x in range(8):
                        X, Y = sx + cx * 8 + x, sy + cy * 8 + y
                        if 0 <= X < W and 0 <= Y < H:
                            ci = tile_px(vram, t, x, y, hf, vf)
                            if ci:
                                lay["S" + str(pr)][Y][X] = p * 16 + ci
    im = Image.new("RGB", (W, H))
    px = im.load()
    bg = pal[0]
    for y in range(H):
        for x in range(W):
            c = 0
            for k in ("S1", "A1", "B1", "S0", "A0", "B0"):
                if lay[k][y][x]:
                    c = lay[k][y][x]; break
            px[x, y] = pal[c] if c else bg
    return im


def main():
    import mdlink
    from PIL import Image
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    scale = int(sys.argv[sys.argv.index("--scale") + 1]) if "--scale" in sys.argv else 2
    if "--scale" in sys.argv:
        args = [a for a in args if a != str(scale)]
    out = args[0] if args else None
    if not out:
        d = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "reports", "shot")
        os.makedirs(d, exist_ok=True)
        out = os.path.join(d, time.strftime("%Y%m%d-%H%M%S") + ".png")
    L = mdlink.Link()
    L.s.read(L.s.in_waiting)
    L.fifo("*v")
    L.s.timeout = 5
    if L.rx(4) != b"VRAM":
        sys.exit("no answer: is our menu running? (games and Krikzz's menu don't answer; use grab.py)")
    vram, cram, vsram = L.rx(0x10000), L.rx(128), L.rx(80)
    im = render(vram, cram, vsram)
    if scale > 1:
        im = im.resize((W * scale, H * scale), Image.NEAREST)
    im.save(out)
    print(out)


if __name__ == "__main__":
    main()
