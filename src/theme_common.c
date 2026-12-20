#include "theme_common.h"

const u16 ui_pal[16] = {0, RGB(7, 7, 7), RGB(6, 6, 6), RGB(4, 4, 4), RGB(2, 2, 2), RGB(0, 0, 0),
                        RGB(6, 7, 0), RGB(4, 5, 0), RGB(1, 2, 0)};
const Ramp white = {0, 4, 3, 1}, light = {0, 4, 3, 2}, dim = {0, 4, 4, 3},
           ink = {0, 7, 8, 5}, lime = {0, 8, 7, 6};
static const Ramp on_lime = {0, 7, 8, 5}, on_grey = {0, 3, 4, 5};

Canvas cv(u8 wt, u8 ht) {
    Canvas c;
    c.buf = scratch;
    c.wt = wt;
    c.ht = ht;
    return c;
}

void chevron(Canvas *c, s16 x, s16 y, u8 col) {
    canvas_rect(c, x, y, 2, 2, col);
    canvas_rect(c, x + 2, y + 2, 2, 2, col);
    canvas_rect(c, x + 4, y + 4, 2, 1, col);
    canvas_rect(c, x + 2, y + 5, 2, 2, col);
    canvas_rect(c, x, y + 7, 2, 2, col);
}

void star(Canvas *c, s16 x, s16 y, u8 col) {
    static const u8 rows7[7] = {0x08, 0x08, 0x7F, 0x3E, 0x1C, 0x36, 0x22};
    u8 r, b;
    for (r = 0; r < 7; r++)
        for (b = 0; b < 7; b++)
            if (rows7[r] & (0x40 >> b)) canvas_rect(c, x + b, y + r, 1, 1, col);
}

void disc(Canvas *c, s16 cx, s16 cy, s16 r, u8 col) {
    s16 y, x;
    for (y = -r; y <= r; y++) {
        x = 0;
        while ((x + 1) * (x + 1) + y * y <= r * r + r) x++;
        canvas_rect(c, cx - x, cy + y, 2 * x + 1, 1, col);
    }
}

s16 hint(Canvas *c, s16 x, u8 letter, u8 col, const char *label) {
    u8 s[2];
    s[0] = letter;
    s[1] = 0;
    disc(c, x + 6, 7, 6, col);
    text_draw(c, &f_smallb, x + 6 - text_width(&f_smallb, s, 1) / 2, 2, s, 1, col == 6 ? on_lime : on_grey, 192);
    return text_draw(c, &f_smallb, x + 15, 2, (const u8 *) label, 20, white, 192);
}

s16 hint_start(Canvas *c, s16 x, const char *label) {
    static const Ramp on_pill = {0, 3, 4, 5};
    u16 w = text_width(&f_heavyxs, (const u8 *) "START", 5);
    disc(c, x + 6, 7, 6, 2);
    canvas_rect(c, x + 6, 1, w, 13, 2);
    disc(c, x + 6 + w, 7, 6, 2);
    text_draw(c, &f_heavyxs, x + 6, 3, (const u8 *) "START", 5, on_pill, 192);
    return text_draw(c, &f_smallb, x + w + 16, 2, (const u8 *) label, 20, white, 192);
}

void star_fill(Canvas *c, s16 cx, s16 cy, s16 r, u8 col) {
    /* filled 5-point star: per row, find where the 10-point outline crosses it
     * (even-odd), so only ~10 divisions a row */
    static const s8 px[10] = {0, 22, 95, 36, 59, 0, -59, -36, -95, -22};
    static const s8 py[10] = {-100, -31, -31, 12, 81, 38, 81, 12, -31, -31};
    s16 vx[10], vy[10], xs[10], y, i, j, n, k;
    for (i = 0; i < 10; i++) {
        vx[i] = px[i] * r / 100;
        vy[i] = py[i] * r / 100;
    }
    for (y = -r; y <= r; y++) {
        n = 0;
        for (i = 0, j = 9; i < 10; j = i++) {
            if ((vy[i] > y) != (vy[j] > y))
                xs[n++] = vx[i] + (s16) ((s32) (vx[j] - vx[i]) * (y - vy[i]) / (vy[j] - vy[i]));
        }
        for (i = 1; i < n; i++) {                /* sort the crossings */
            k = xs[i];
            for (j = i - 1; j >= 0 && xs[j] > k; j--) xs[j + 1] = xs[j];
            xs[j + 1] = k;
        }
        for (i = 0; i + 1 < n; i += 2) canvas_rect(c, cx + xs[i], cy + y, xs[i + 1] - xs[i] + 1, 1, col);
    }
}

/* ------------------------------------------------------------------ favorite star
 * Adding a favorite: the star pops out big with four sparks, then settles to
 * the little star the theme draws. Removing it: the star swells a little,
 * shrinks and drops away. Frames are drawn once per theme (fav_fx_init). */
#define FX_FRAMES   5
static const u8 fx_r[FX_FRAMES] = {3, 5, 8, 10, 11};
static const u8 add_seq[10] = {0, 1, 2, 3, 4, 4, 3, 2, 1, 0};
static const u8 del_seq[5] = {1, 2, 1, 0, 0};
static const u8 del_dy[5] = {0, 1, 3, 6, 10};
static u16 fx_tile;
static u8 fx_t, fx_on;          /* fx_t 0 = idle, else step * 2 + 1.. */

void fav_fx_init(u16 tile, u8 col) {
    u8 i;
    Canvas c;
    fx_tile = tile;
    fx_t = 0;
    for (i = 0; i < FX_FRAMES; i++) {
        c = cv(3, 3);
        canvas_clear(&c, 0);
        star_fill(&c, 12, 12, fx_r[i], col);
        canvas_upload(&c, tile + i * 9);
    }
    c = cv(1, 1);
    canvas_clear(&c, 0);
    disc(&c, 3, 3, 2, col);
    canvas_upload(&c, tile + FX_FRAMES * 9);
}

void fav_fx_start(u8 on) {
    fx_on = on;
    fx_t = 1;
}

void fav_fx_frame(s16 cx, s16 cy, u8 pal) {
    u8 step, idx, n;
    s16 dy = 0;
    Canvas c = cv(3, 3);
    if (!fx_t) return;
    step = (fx_t - 1) >> 1;
    n = fx_on ? sizeof (add_seq) : sizeof (del_seq);
    if (step >= n) { fx_t = 0; return; }
    idx = fx_on ? add_seq[step] : del_seq[step];
    if (!fx_on) dy = del_dy[step];
    spr_canvas(&c, cx - 12, cy - 12 + dy, fx_tile + idx * 9, SPR_PRIO | SPR_PAL(pal));
    if (fx_on && step < 7) {                    /* four sparks flying out */
        s16 d = 6 + step * 3;
        u16 t = SPR_PRIO | SPR_PAL(pal) | (fx_tile + FX_FRAMES * 9);
        spr_add(cx - 4 - d, cy - 4 - d, 1, 1, t);
        spr_add(cx - 4 + d, cy - 4 - d, 1, 1, t);
        spr_add(cx - 4 - d, cy - 4 + d, 1, 1, t);
        spr_add(cx - 4 + d, cy - 4 + d, 1, 1, t);
    }
    fx_t++;
}

/* A 1-pixel drop shadow (down and right) in `col` under everything drawn so far.
 * Walks backwards so a pixel only ever reads pixels it has not changed yet. */
void canvas_drop_shadow(Canvas *c, u8 col) {
    s16 w = c->wt * 8, h = c->ht * 8, x, y;
    u16 bpl = c->wt * 4;
    for (y = h - 1; y >= 0; y--) {
        u8 *row = c->buf + y * bpl, *up = row - bpl;
        for (x = w - 1; x >= 0; x--) {
            u8 *p = row + (x >> 1), sh = (x & 1) ? 0 : 4, n = 0;
            if ((*p >> sh) & 15) continue;
            if (x > 0) {
                u8 lx = x - 1, ls = (lx & 1) ? 0 : 4;
                n |= (row[lx >> 1] >> ls) & 15;
                if (y > 0) n |= (up[lx >> 1] >> ls) & 15;
            }
            if (y > 0) n |= (up[x >> 1] >> sh) & 15;
            if (n) *p = (*p & ~(15 << sh)) | (col << sh);
        }
    }
}
