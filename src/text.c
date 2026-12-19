#include "text.h"
#include "vdp.h"

#define VDP_DATA32  (*(vu32 *) 0xC00000)
#define VDP_CTRL32  (*(vu32 *) 0xC00004)

static u8 fix(const Font *f, u8 ch) {
    if (ch >= 'a' && ch <= 'z' && f->last < 'a') ch -= 32;
    if (ch < f->first || ch > f->last) ch = '?';
    return ch - f->first;
}

u16 text_width(const Font *f, const u8 *s, u16 n) {
    u16 w = 0;
    while (n-- && *s) w += f->adv[fix(f, *s++)];
    return w;
}

void canvas_clear(Canvas *c, u8 colour) {
    memset(c->buf, (colour << 4) | colour, c->wt * c->ht * 32);
}

void canvas_rect(Canvas *c, s16 x, s16 y, s16 w, s16 h, u8 colour) {
    s16 W = c->wt * 8, H = c->ht * 8, pitch = c->wt * 4, j, x0 = x, x1 = x + w;
    u8 both = (colour << 4) | colour;
    if (x0 < 0) x0 = 0;
    if (x1 > W) x1 = W;
    if (y < 0) { h += y; y = 0; }
    if (y + h > H) h = H - y;
    if (x0 >= x1 || h <= 0) return;
    /* a row at a time: a lone left half byte, whole bytes, a lone right half byte */
    for (j = y; j < y + h; j++) {
        u8 *line = c->buf + j * pitch;
        s16 i = x0, e = x1;
        if (i & 1) { line[i >> 1] = (line[i >> 1] & 0xF0) | colour; i++; }
        if (e & 1 && e > i) { e--; line[e >> 1] = (line[e >> 1] & 0x0F) | (colour << 4); }
        if (e > i) {
            u8 *p = line + (i >> 1), *q = line + (e >> 1);
            while (p < q) *p++ = both;
        }
    }
}

/* Glyphs are 2 bits a pixel, 4 pixels a byte. Each half byte (2 pixels) maps
 * through a 16-entry table to one canvas byte and its mask, so a glyph row is
 * drawn a byte (4 pixels) at a time and blank bytes cost one test. About 6x
 * faster than the pixel-at-a-time loop it replaced, which spent up to 8 frames
 * on one Broadcast title (2026-12-17 speed pass). */
s16 text_draw(Canvas *c, const Font *f, s16 x, s16 y, const u8 *s, u16 n, const u8 *ramp, s16 max_x) {
    s16 W = c->wt * 8, H = c->ht * 8, pitch = c->wt * 4;
    u8 px[16], mk[16];
    u8 i;
    for (i = 0; i < 16; i++) {
        u8 a = i >> 2, b = i & 3;
        px[i] = (a ? ramp[a] << 4 : 0) | (b ? ramp[b] : 0);
        mk[i] = (a ? 0xF0 : 0) | (b ? 0x0F : 0);
    }
    if (max_x > W) max_x = W;
    while (n-- && *s) {
        u8 gi = fix(f, *s++), gw = f->w[gi], rb = (gw + 3) >> 2;
        s16 gx = x + f->x[gi], row;
        const u8 *g = f->bits + f->offs[gi];
        if (gx + gw > max_x) break;
        for (row = 0; row < f->h && gw; row++, g += rb) {
            s16 py = y + row, col;
            u8 *line;
            if (py < 0 || py >= H) continue;
            line = c->buf + py * pitch;
            if (gx < 0) {                       /* left edge: the slow way, rare */
                for (col = 0; col < gw; col++) {
                    u8 lv = (g[col >> 2] >> (6 - ((col & 3) << 1))) & 3;
                    s16 p = gx + col;
                    if (!lv || p < 0) continue;
                    if (p & 1) line[p >> 1] = (line[p >> 1] & 0xF0) | ramp[lv];
                    else line[p >> 1] = (line[p >> 1] & 0x0F) | (ramp[lv] << 4);
                }
                continue;
            }
            {
                u8 *d = line + (gx >> 1), k;
                if (!(gx & 1)) {
                    for (k = 0; k < rb; k++, d += 2) {
                        u8 b = g[k], h, l;
                        if (!b) continue;
                        h = b >> 4;
                        l = b & 15;
                        if (h) d[0] = (d[0] & ~mk[h]) | px[h];
                        if (l) d[1] = (d[1] & ~mk[l]) | px[l];
                    }
                } else {
                    for (k = 0; k < rb; k++, d += 2) {
                        u8 b = g[k];
                        u16 v, m;
                        if (!b) continue;
                        v = (px[b >> 4] << 8) | px[b & 15];
                        m = (mk[b >> 4] << 8) | mk[b & 15];
                        if (m & 0xF000) d[0] = (d[0] & ~(u8) (m >> 12)) | (u8) (v >> 12);
                        if (m & 0x0FF0) d[1] = (d[1] & ~(u8) (m >> 4)) | (u8) (v >> 4);
                        if (m & 0x000F) d[2] = (d[2] & ~(u8) (m << 4)) | (u8) (v << 4);
                    }
                }
            }
        }
        x += f->adv[gi];
    }
    return x;
}

void canvas_upload(const Canvas *c, u16 tile) {
    u16 pitch = c->wt * 4, pj, pi, tx, ty, r;
    u32 addr = (u32) tile * 32;
    VDP_CTRL32 = ((0x4000 | (addr & 0x3FFF)) << 16) | (addr >> 14);
    for (pj = 0; pj * 4 < c->ht; pj++) {
        u16 hj = c->ht - pj * 4 > 4 ? 4 : c->ht - pj * 4;
        for (pi = 0; pi * 4 < c->wt; pi++) {
            u16 wi = c->wt - pi * 4 > 4 ? 4 : c->wt - pi * 4;
            for (tx = pi * 4; tx < pi * 4 + wi; tx++) {
                for (ty = pj * 4; ty < pj * 4 + hj; ty++) {
                    const u8 *p = c->buf + ty * 8 * pitch + tx * 4;
                    for (r = 0; r < 8; r++, p += pitch)
                        VDP_DATA32 = *(const u32 *) p;      /* canvases start 4-aligned, lines are wt*4 bytes */
                }
            }
        }
    }
}

s16 text_draw_fit(Canvas *c, const Font *f, s16 x, s16 y, const u8 *s, u16 n, const u8 *ramp, s16 max_x) {
    u16 len = 0, dots = text_width(f, (const u8 *) "...", 3), fit = 0;
    s16 w = x;
    /* one pass: how many chars fit with the dots after them, and whether all fit */
    while (len < n && s[len]) {
        w += f->adv[fix(f, s[len])];
        len++;
        if (w + dots <= max_x) fit = len;
    }
    if (w <= max_x) return text_draw(c, f, x, y, s, len, ramp, max_x + 1);
    len = fit;
    while (len && s[len - 1] == ' ') len--;
    x = text_draw(c, f, x, y, s, len, ramp, max_x + 1);
    return text_draw(c, f, x, y, (const u8 *) "...", 3, ramp, max_x + 8);
}
