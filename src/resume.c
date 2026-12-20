/* Resume: pick a save state before a game starts.
 *
 * Krikzz's in-game menu (START+DOWN) and its hotkeys keep save states in
 * MEGA/gamedata/<rom file>/NN.SAV: slots 00..09, plus 98 (the game as it was
 * just before the last load) and 99 (what a slot held before the last save
 * overwrote it). Quick save / quick load (START+A / START+B, set in launch.c)
 * always use slot 00.
 *
 * When A is pressed on a game that has saves, this screen shows them newest
 * first, each as a half-size picture of the saved screen, drawn here from the
 * state's own VRAM, CRAM, VSRAM and VDP registers. A on a save puts it in
 * slot 00 (the old slot 00 moves to a free slot first, so nothing is lost),
 * then the game starts and START+B in the game jumps into it. The last card
 * starts the game fresh. C shows the saved screen full size.
 *
 * SaveState layout (Krikzz, everdrive.h): cpu ram 0x00000, vdp ram 0x10000,
 * vdp regs as 0x8Rvv words 0x20000, cram 0x20140, vsram 0x201C0. */
#include "ui.h"
#include "theme_common.h"
#include "vdp.h"
#include "pad.h"
#include "dbg.h"
#include "retro.h"
#include "resume.h"

#define VDP_DATA16  (*(vu16 *) 0xC00000)
#define VDP_CTRL32  (*(vu32 *) 0xC00004)
#ifndef VRAM_WR
#define VRAM_WR(a)  (((u32) (0x4000 | ((a) & 0x3FFF)) << 16) | ((u32) (a) >> 14))
#endif

#define T_THUMB     16          /* 20 x 14 tiles of picture */
#define T_SOLID     300         /* 16 solid tiles, one per UI colour */
#define T_TITLE     320         /* 20 x 4 */
#define T_NAME      400         /* 30 x 2 */
#define T_LABEL     460         /* 30 x 2 */
#define T_WHEN      520         /* 30 x 2 */
#define T_HINTS     580         /* 36 x 2 */
#define T_ARROWS    660         /* 2 x (1 x 2) */
#define T_NEW       680         /* 20 x 4: NEW GAME on the last card */
#define TX          10          /* picture position in cells */
#define TY          7
#define TW          20
#define TH          14

enum { C_BG, C_INK, C_AA1, C_AA3, C_TRACK, C_DIM, C_FILL, C_ONFILL };

typedef struct {
    u8 slot;
    u16 date, time;
} Save;

static Save saves[12];
static u8 nsaves;
/* paths in scratch[]'s tail (canvases use at most its first 2.5 KB) */
#define dir         (scratch + 6400)
#define sav_path    (scratch + 6784)
#define tmp_src     (scratch + 7168)
static const LoadStyle *ls;
static const u8 *game_name;
static u16 game_len;
static const u8 ramp_ink[4] = {0, C_AA1, C_AA3, C_INK};
static const u8 ramp_dim[4] = {0, C_AA1, C_DIM, C_DIM};
static const u8 ramp_on[4] = {0, C_FILL, C_ONFILL, C_ONFILL};

/* ------------------------------------------------------------ files */
static void put2(u8 *p, u8 v) { p[0] = '0' + v / 10; p[1] = '0' + v % 10; }

static void slot_path(u8 slot) {
    u16 n = str_len(dir);
    str_copy(sav_path, dir, PATH_MAX);
    if (n + 8 >= PATH_MAX) return;
    sav_path[n] = '/';
    put2(sav_path + n + 1, slot);
    str_copy(sav_path + n + 3, (const u8 *) ".SAV", 5);
}

static u32 stamp(const Save *s) { return ((u32) s->date << 16) | s->time; }

static void find_saves(void) {
    static const u8 probe[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 98, 99};
    u8 i, j;
    u32 size;
    nsaves = 0;
    for (i = 0; i < 12; i++) {
        Save s;
        slot_path(probe[i]);
        if (fs_info(sav_path, &size, &s.date, &s.time) || size < 0x20240) continue;
        s.slot = probe[i];
        /* newest first */
        for (j = nsaves; j && stamp(&saves[j - 1]) < stamp(&s); j--) saves[j] = saves[j - 1];
        saves[j] = s;
        nsaves++;
    }
}

/* ------------------------------------------------------------ labels */
static u8 *put_num(u8 *p, u16 v) {
    u8 t[6], n = 0;
    do { t[n++] = '0' + v % 10; v /= 10; } while (v);
    while (n) *p++ = t[--n];
    return p;
}

static u8 *put_str(u8 *p, const char *s) {
    while (*s) *p++ = *s++;
    return p;
}

static u32 fat_minutes(u16 d, u16 t) {
    static const u16 before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    u16 y = (d >> 9) + 1980, m = (d >> 5) & 15, day = d & 31;
    u32 days;
    if (y < 2000 || m < 1 || m > 12) return 0;
    y -= 2000;
    days = (u32) y * 365 + (y + 3) / 4 + before[m - 1] + day + (m > 2 && !(y & 3));
    return (days * 24 + (t >> 11)) * 60 + ((t >> 5) & 63);
}

static void slot_label(const Save *s, u8 *out) {
    u8 *p = out;
    if (s->slot == 0) p = put_str(p, "Quick save");
    else if (s->slot == 98) p = put_str(p, "Before your last load");
    else if (s->slot == 99) p = put_str(p, "Before your last save");
    else { p = put_str(p, "Slot "); p = put_num(p, s->slot); }
    *p = 0;
}

static void when_label(const Save *s, u8 *out) {
    static const char *const mon[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    u8 *p = out;
    u32 now, then = fat_minutes(s->date, s->time);
    u16 h = s->time >> 11, mi = (s->time >> 5) & 63, m = (s->date >> 5) & 15;
    if (then && !fs_clock(&now) && now >= then && now - then < 7UL * 24 * 60) {
        u32 d = now - then;
        if (d < 2) p = put_str(p, "Just now");
        else if (d < 60) { p = put_num(p, (u16) d); p = put_str(p, " minutes ago"); }
        else if (d < 120) p = put_str(p, "An hour ago");
        else if (d < 24 * 60) { p = put_num(p, (u16) (d / 60)); p = put_str(p, " hours ago"); }
        else if (d < 48 * 60) p = put_str(p, "Yesterday");
        else { p = put_num(p, (u16) (d / (24 * 60))); p = put_str(p, " days ago"); }
    } else if (m >= 1 && m <= 12) {
        p = put_str(p, mon[m - 1]);
        *p++ = ' ';
        p = put_num(p, s->date & 31);
        p = put_str(p, ", ");
        p = put_num(p, (u16) (h % 12 ? h % 12 : 12));
        *p++ = ':';
        put2(p, (u8) mi);
        p += 2;
        p = put_str(p, h < 12 ? " AM" : " PM");
    }
    *p = 0;
}

/* ------------------------------------------------------------ the picture
 * The saved screen at half size (every other pixel and line), drawn like the
 * VDP would: planes B and A with their scroll, the window, sprites, priority.
 * Colours: the game's three busiest palette lines go to our lines 1-3; each
 * picture tile takes whichever of them most of its pixels use. */
static const u8 *SB;                    /* the state, for fs_peek (the CPU can't see it on the cart) */
/* the state's VRAM through a cache of 64 x 32-byte lines (one tile each) */
#define vc_data ((u8 (*)[32]) (scratch + 4000))
#define vc_tag  ((u16 *) (scratch + 6048))
static u8 vb(u16 a) {
    u16 l = a >> 5, s = l & 63;
    if (vc_tag[s] != l) { fs_peek(SB, 0x10000 + ((u32) l << 5), vc_data[s], 32); vc_tag[s] = l; }
    return vc_data[s][a & 31];
}
static u8 R[24];                        /* its VDP registers */
static u8 h40, use[3];
#define near_   ((u8 (*)[64]) (scratch + 3200))
#define cram    ((u16 *) (scratch + 3392))
#define vs      ((u16 *) (scratch + 3520))
static u16 pa, pb, pwin, hs, sat, wcells;
static u8 pw_sh, hmode, vmode;
static u16 pwm, phm;                    /* plane size masks in pixels */
/* While drawing, these live in scratch[] (tiles go out from its first 640 bytes):
 * one tile row of picture (colour 0..63, 0xFF backdrop), the sprites on a line
 * (0 none, else 0x80*prio | 0x40 | colour) and the sprite list. */
#define rowbuf  ((u8 (*)[160]) (scratch + 1024))
#define spl     (scratch + 2304)
#define sp_x    ((s16 *) (scratch + 2560))
#define sp_y    ((s16 *) (scratch + 2720))
#define sp_a    ((u16 *) (scratch + 2880))
#define sp_w    (scratch + 3040)
#define sp_h    (scratch + 3120)
static u8 nsp;

static u16 rd16(u16 a) { return ((u16) vb(a) << 8) | vb((u16) (a + 1)); }

static u16 rgb_dist(u16 a, u16 b) {
    s16 dr = ((a >> 1) & 7) - ((b >> 1) & 7), dg = ((a >> 5) & 7) - ((b >> 5) & 7), db = ((a >> 9) & 7) - ((b >> 9) & 7);
    return (u16) (dr * dr * 3 + dg * dg * 4 + db * db * 2);
}

/* Krikzz's in-game save sometimes leaves something else in VRAM where the sprite table goes (Shinobi III's
 * "before your last load/save" states); the game rebuilds it from its RAM copy every frame, so it plays fine
 * but the picture would have no sprites. When VRAM gives 2 or fewer, look for the game's own list in its
 * 64 KB of RAM (state offset 0): entry 0 links to 1 and entry 1 to 2, the links never repeat or run past
 * the limit, and the list ends with link 0. The longest such list of 6 or more is used. */
static u16 ram_chain(u16 a, u8 maxn) {
    u8 e[8], seen[80];
    u16 n = 0, k = 0, i;
    for (i = 0; i < 80; i++) seen[i] = 0;
    for (;;) {
        u8 link;
        if ((u32) a + k * 8 + 8 > 0x10000) return 0;
        fs_peek(SB, (u32) a + k * 8, e, 8);
        link = e[3] & 0x7F;
        n++;
        if (!link) return n;
        if (link >= maxn || seen[link]) return 0;
        seen[link] = 1;
        k = link;
    }
}

static void ram_sprites(void) {
    u8 *buf = scratch + 1024;                   /* rowbuf: free until drawing starts */
    u8 maxn = h40 ? 80 : 64;
    u32 off;
    u16 best = 0, best_n = 5, i;
    for (off = 0; off < 0x10000; off += 496) {
        u16 len = (off + 512 > 0x10000) ? (u16) (0x10000 - off) : 512;
        fs_peek(SB, off, buf, len);
        for (i = 0; i + 12 <= len && i < 496; i += 2) {
            if ((buf[i + 3] & 0x7F) == 1 && (buf[i + 11] & 0x7F) == 2) {
                u16 n = ram_chain((u16) (off + i), maxn);
                if (n > best_n) { best_n = n; best = (u16) (off + i); }
            }
        }
    }
    if (best_n < 6) return;
    {
        u8 e[8];
        u16 k = 0;
        nsp = 0;
        while (nsp < maxn) {
            u8 link;
            fs_peek(SB, (u32) best + k * 8, e, 8);
            link = e[3] & 0x7F;
            sp_y[nsp] = (s16) ((((u16) e[0] << 8) | e[1]) & 0x3FF) - 128;
            sp_w[nsp] = ((e[2] >> 2) & 3) + 1;
            sp_h[nsp] = (e[2] & 3) + 1;
            sp_a[nsp] = ((u16) e[4] << 8) | e[5];
            sp_x[nsp] = (s16) ((((u16) e[6] << 8) | e[7]) & 0x1FF) - 128;
            nsp++;
            if (!link) break;
            k = link;
        }
    }
}

static void state_setup(const u8 *base) {
    u16 i, cnt[4] = {0, 0, 0, 0};
    const u8 *st = scratch + 4000;          /* regs, CRAM, VSRAM (0x240 bytes), before the cache uses it */
    SB = base;
    fs_peek(base, 0x20000, scratch + 4000, 0x240);
    for (i = 0; i < 24; i++) R[i] = 0;
    for (i = 0; i < 32; i++) {
        u16 w = ((u16) st[i * 2] << 8) | st[1 + i * 2];
        if ((w & 0xE000) == 0x8000 && ((w >> 8) & 0x1F) < 24) R[(w >> 8) & 0x1F] = (u8) w;
    }
    for (i = 0; i < 64; i++) cram[i] = (((u16) st[0x140 + i * 2] << 8) | st[0x141 + i * 2]) & 0xEEE;
    for (i = 0; i < 40; i++) vs[i] = ((u16) st[0x1C0 + i * 2] << 8) | st[0x1C1 + i * 2];
    for (i = 0; i < 64; i++) vc_tag[i] = 0xFFFF;
    h40 = (R[12] & 0x81) != 0;
    pa = (R[2] & 0x38) << 10;
    pb = (R[4] & 7) << 13;
    pwin = (R[3] & (h40 ? 0x3C : 0x3E)) << 10;
    wcells = h40 ? 64 : 32;
    sat = (R[5] & (h40 ? 0x7E : 0x7F)) << 9;
    hs = (R[13] & 0x3F) << 10;
    hmode = R[11] & 3;
    vmode = (R[11] >> 2) & 1;
    {
        static const u8 sh[4] = {5, 6, 5, 7};
        u8 w = sh[R[16] & 3], h = sh[(R[16] >> 4) & 3];
        pw_sh = w;
        pwm = (8u << w) - 1;
        phm = (8u << h) - 1;
    }
    /* sprites in link order */
    nsp = 0;
    {
        u16 k = 0;
        while (nsp < 80) {
            u16 a = sat + k * 8;
            u8 sz = vb((u16) (a + 2)), link = vb((u16) (a + 3)) & 0x7F;
            sp_y[nsp] = (s16) (rd16(a) & 0x3FF) - 128;
            sp_w[nsp] = ((sz >> 2) & 3) + 1;
            sp_h[nsp] = (sz & 3) + 1;
            sp_a[nsp] = rd16(a + 4);
            sp_x[nsp] = (s16) (rd16(a + 6) & 0x1FF) - 128;
            nsp++;
            if (!link || link >= 80) break;
            k = link;
        }
    }
    if (nsp <= 2) ram_sprites();
    /* which palette lines the screen uses most (by name table cells + sprite cells) */
    {
        u16 x, y;
        for (y = 0; y < 28; y++)
            for (x = 0; x < (h40 ? 40 : 32); x++) {
                cnt[(rd16(pb + ((y << pw_sh) + x) * 2) >> 13) & 3]++;
                cnt[(rd16(pa + ((y << pw_sh) + x) * 2) >> 13) & 3]++;
            }
        for (i = 0; i < nsp; i++) if (sp_x[i] > -32 && sp_y[i] > -32) cnt[(sp_a[i] >> 13) & 3] += sp_w[i] * sp_h[i] * 2;
    }
    {
        u8 a, b, drop = 0;
        for (a = 1; a < 4; a++) if (cnt[a] < cnt[drop]) drop = a;
        for (a = b = 0; a < 4; a++) if (a != drop) use[b++] = a;
    }
    for (i = 0; i < 3; i++) {
        u16 c, k, best, bd, d;
        for (c = 0; c < 64; c++) {
            if ((c >> 4) == use[i] && (c & 15)) { near_[i][c] = c & 15; continue; }
            best = 1; bd = 0xFFFF;
            for (k = 1; k < 16; k++) {
                d = rgb_dist(cram[c], cram[use[i] * 16 + k]);
                if (d < bd) { bd = d; best = k; }
            }
            near_[i][c] = (u8) best;
        }
    }
}


/* One line of a scrolled plane at half width: out[ox] = 0 (transparent) or
 * 0x80*prio | 0x40 | colour. A tile's name entry and row are fetched once for
 * the (up to 4) output pixels it covers. */
static void plane_line(u16 base, s16 sy, s16 hsc, u8 vsi, u8 *out, u16 outw) {
    u16 ox = 0;
    while (ox < outw) {
        u16 sx = ox << 1, col = sx >> 4, e, tx, py, px;
        s16 v = (s16) (vs[vmode && col * 2 + 1 < 40 ? col * 2 + vsi : vsi] & 0x3FF);
        u16 row;
        u8 hi, flip;
        py = (u16) (sy + v) & phm;
        px = (u16) (sx - hsc) & pwm;
        e = rd16(base + ((((py >> 3) << pw_sh) + (px >> 3)) << 1));
        row = (u16) (((e & 0x7FF) << 5) + (((e & 0x1000) ? 7 - (py & 7) : (py & 7)) << 2));
        hi = (u8) (((e >> 8) & 0x80) | 0x40 | ((e >> 9) & 0x30));
        flip = (e & 0x800) ? 7 : 0;
        for (tx = px & 7; tx < 8 && ox < outw; tx += 2, ox++) {
            u16 x = tx ^ flip;
            u8 b = vb((u16) (row + (x >> 1))), c = (x & 1) ? (b & 15) : (b >> 4);
            out[ox] = c ? (u8) (hi | c) : 0;
        }
    }
}

/* the window's part of a line (no scroll) over out[], for output columns lo..hi-1 */
static void window_line(s16 sy, u8 *out, u16 lo, u16 hi) {
    u16 ox;
    for (ox = lo; ox < hi; ox++) {
        u16 sx = ox << 1;
        u16 e = rd16(pwin + (((u16) (sy >> 3) * wcells + (sx >> 3)) << 1));
        u16 x = (sx & 7) ^ ((e & 0x800) ? 7 : 0);
        u16 row = (u16) (((e & 0x7FF) << 5) + (((e & 0x1000) ? 7 - (sy & 7) : (sy & 7)) << 2));
        u8 b = vb((u16) (row + (x >> 1))), c = (x & 1) ? (b & 15) : (b >> 4);
        out[ox] = c ? (u8) (((e >> 8) & 0x80) | 0x40 | ((e >> 9) & 0x30) | c) : 0;
    }
}

static void sprites_line(s16 y, u16 outw) {
    s16 i;
    memset(spl, 0, outw);
    for (i = (s16) nsp - 1; i >= 0; i--) {         /* the first sprite wins: draw it last */
        s16 ry = y - sp_y[i], x;
        u16 e = sp_a[i], cy, w = sp_w[i] * 8;
        if (ry < 0 || ry >= sp_h[i] * 8) continue;
        if (e & 0x1000) ry = sp_h[i] * 8 - 1 - ry;
        cy = (u16) ry >> 3;
        for (x = (sp_x[i] + 1) & ~1; x < sp_x[i] + (s16) w; x += 2) {
            s16 rx = x - sp_x[i], o = x >> 1;
            u16 cx, t;
            u8 c, b;
            if (o < 0 || o >= (s16) outw) continue;
            if (e & 0x800) rx = w - 1 - rx;
            cx = (u16) rx >> 3;
            t = (e & 0x7FF) + cx * sp_h[i] + cy;
            b = vb((u16) ((t << 5) + ((ry & 7) << 2) + ((rx & 7) >> 1)));
            c = (rx & 1) ? (b & 15) : (b >> 4);
            if (c) spl[o] = (u8) (((e >> 8) & 0x80) | 0x40 | ((e >> 9) & 0x30) | c);
        }
    }
}

#define lineA   (scratch + 3600)
#define lineB   (scratch + 3760)

static void render_row(u8 trow, u16 outw, u16 y0) {
    u8 py;
    u8 wh = R[17], wv = R[18];
    u16 wx = (u16) (wh & 0x1F) * 8, wy = (u16) (wv & 0x1F) * 8;    /* in output pixels / lines */
    for (py = 0; py < 8; py++) {
        s16 sy = (s16) (y0 + (trow * 8 + py) * 2);
        u16 hl = hmode == 3 ? (u16) sy : hmode == 2 ? (u16) (sy & ~7) : 0;
        s16 hsa = (s16) (rd16(hs + hl * 4) & 0x3FF), hsb = (s16) (rd16(hs + hl * 4 + 2) & 0x3FF);
        u16 ox;
        u8 *out = rowbuf[py];
        sprites_line(sy, outw);
        plane_line(pb, sy, hsb, 1, lineB, outw);
        if (wy && ((wv & 0x80) ? (u16) sy >= wy * 2 : (u16) sy < wy * 2)) window_line(sy, lineA, 0, outw);
        else {
            plane_line(pa, sy, hsa, 0, lineA, outw);
            if (wx) {
                if (wh & 0x80) { if (wx < outw) window_line(sy, lineA, wx, outw); }
                else window_line(sy, lineA, 0, wx < outw ? wx : outw);
            }
        }
        for (ox = 0; ox < outw; ox++) {
            u8 a = lineA[ox], b = lineB[ox], s = spl[ox], c;
            if (s & 0x80) c = s;
            else if (a & 0x80) c = a;
            else if (b & 0x80) c = b;
            else if (s) c = s;
            else if (a) c = a;
            else c = b;
            out[ox] = c ? (c & 0x3F) : 0xFF;
        }
    }
}

/* one row of picture tiles from rowbuf, into VRAM at T_THUMB + trow * TW */
static void emit_row(u8 trow, u16 outw, u8 xoff) {
    u16 t, tiles = outw / 8;
    u8 bd = R[7] & 0x3F;
    u16 map[TW];
    for (t = 0; t < TW; t++) map[t] = PAL(0) | (T_SOLID + C_TRACK);
    for (t = 0; t < tiles; t++) {
        u8 votes[3] = {0, 0, 0}, k, best = 0, y, x;
        u32 *dst = (u32 *) (scratch + t * 32);
        for (y = 0; y < 8; y++)
            for (x = 0; x < 8; x++) {
                u8 c = rowbuf[y][t * 8 + x];
                if (c == 0xFF) c = bd;
                for (k = 0; k < 3; k++) if ((c >> 4) == use[k]) votes[k]++;
            }
        for (k = 1; k < 3; k++) if (votes[k] > votes[best]) best = k;
        for (y = 0; y < 8; y++) {
            u32 v = 0;
            for (x = 0; x < 8; x++) {
                u8 c = rowbuf[y][t * 8 + x];
                if (c == 0xFF) c = bd;
                v = (v << 4) | near_[best][c];
            }
            dst[y] = v;
        }
        map[t + xoff] = PAL(best + 1) | (T_THUMB + trow * TW + t);
    }
    vdp_write_vram((T_THUMB + trow * TW) * 32, scratch, tiles * 32);
    VDP_CTRL32 = VRAM_WR(VRAM_PLANE_B + ((TY + trow) * PLANE_W + TX) * 2);
    for (t = 0; t < TW; t++) VDP_DATA16 = map[t];
}

static u8 interruptible;
static u16 pending;

static void draw_picture(const u8 *base) {
    u8 r, i;
    u16 outw, y0;
    state_setup(base);
    for (i = 0; i < 3; i++) {
        u8 k;
        for (k = 1; k < 16; k++) pal_now(16 * (i + 1) + k, cram[use[i] * 16 + k]);
    }
    outw = h40 ? 160 : 128;
    y0 = (R[1] & 8) ? 8 : 0;                        /* 240-line mode: the middle 224 */
    for (r = 0; r < TH; r++) {
        render_row(r, outw, y0);
        emit_row(r, outw, h40 ? 0 : 2);
        frame_end();                                /* it appears a row at a time */
        if (interruptible) {                        /* a press mid-draw: act on it now */
            pending = pad_poll() | usb_poll();
            if (pending & (PAD_A | PAD_B | PAD_C | PAD_START | PAD_LEFT | PAD_RIGHT)) return;
            pending = 0;
        }
    }
}

/* ------------------------------------------------------------ the screen */
static void solid_tiles(void) {
    u16 i;
    for (i = 0; i < 16; i++) {
        u32 v = i * 0x11111111UL;
        u32 *d = (u32 *) (scratch + i * 32);
        u8 y;
        for (y = 0; y < 8; y++) d[y] = v;
    }
    vdp_write_vram(T_SOLID * 32, scratch, 16 * 32);
}

static void text_canvas(u16 tile, u8 wt, u8 ht, const Font *f, const u8 *s, const u8 *ramp, u8 centre) {
    Canvas c = cv(wt, ht);
    u16 n = str_len(s);
    s16 x = 0;
    canvas_clear(&c, 0);
    if (centre) {
        s16 w = (s16) text_width(f, s, n);
        x = ((s16) (wt * 8) - w) / 2;
        if (x < 0) x = 0;
    }
    text_draw_fit(&c, f, x, f == &f_title ? 2 : 1, s, n, ramp, wt * 8);
    canvas_upload(&c, tile);
}

/* the button hints along the bottom: 0 a save (A Resume, B Back, C Full screen), 1 the new-game card */
static u8 footer_mode;                  /* shown mode + 1; 0: none yet */
static void footer(u8 mode) {
    Canvas c = cv(36, 2);
    static const char *const lab[2][3] = {{"Resume", "Back", "Full screen"}, {"Start", "Back", ""}};
    static const u8 let[3] = {'A', 'B', 'C'};
    s16 x = 0;
    u8 k;
    footer_mode = mode + 1;
    canvas_clear(&c, 0);
    for (k = 0; k < 3 && lab[mode][k][0]; k++) {
        disc(&c, x + 6, 7, 6, C_FILL);
        text_draw(&c, &f_smallb, x + 3, 2, &let[k], 1, ramp_on, x + 12);
        x = text_draw(&c, &f_small, x + 16, 2, (const u8 *) lab[mode][k], str_len((const u8 *) lab[mode][k]), ramp_ink, 288) + 14;
    }
    canvas_upload(&c, T_HINTS);
}

static void screen_init(void) {
    u16 i;
    vdp_display(0);
    vdp_init();
    spr_reset();
    spr_commit();
    for (i = 0; i < 64; i++) pal_now(i, ls->bg);
    pal_now(C_INK, ls->ink);
    pal_now(C_AA1, mix_rgb(ls->bg, ls->ink, 1));
    pal_now(C_AA3, mix_rgb(ls->bg, ls->ink, 3));
    pal_now(C_TRACK, ls->track);
    pal_now(C_DIM, mix_rgb(ls->bg, ls->ink, 2));
    pal_now(C_FILL, ls->fill);
    pal_now(C_ONFILL, ls->bg);
    solid_tiles();
    text_canvas(T_TITLE, 20, 4, ls->f, (const u8 *) "RESUME", ramp_ink, 0);
    {
        u8 name[64];
        u16 n = game_len < sizeof (name) - 1 ? game_len : sizeof (name) - 1;
        memcpy(name, game_name, n);
        name[n] = 0;
        text_canvas(T_NAME, 30, 2, &f_list, name, ramp_dim, 0);
    }
    footer(0);
    {   /* < and > */
        Canvas c = cv(1, 2);
        canvas_clear(&c, 0);
        chevron(&c, 1, 3, C_INK);
        canvas_upload(&c, T_ARROWS + 2);
        canvas_clear(&c, 0);
        {
            /* draw "<" by hand: rows of a 6 x 9 arrow pointing left */
            static const u8 dx[9] = {4, 3, 2, 1, 0, 1, 2, 3, 4};
            u8 y;
            for (y = 0; y < 9; y++) canvas_rect(&c, dx[y] + 1, 3 + y, 2, 1, C_INK);
        }
        canvas_upload(&c, T_ARROWS);
    }
    text_canvas(T_NEW, 20, 4, ls->f, (const u8 *) "NEW GAME", ramp_on, 1);
    /* the picture's drop shadow: one cell right and down, in the track colour */
    plane_fill(VRAM_PLANE_B, TX + 1, TY + TH, TW, 1, PAL(0) | (T_SOLID + C_TRACK));
    plane_fill(VRAM_PLANE_B, TX + TW, TY + 1, 1, TH, PAL(0) | (T_SOLID + C_TRACK));
}

static void card_text(u8 idx) {
    u8 a[48], b[48];
    if (idx < nsaves) {
        slot_label(&saves[idx], a);
        when_label(&saves[idx], b);
    } else {
        str_copy(a, (const u8 *) "Start from the beginning", sizeof (a));
        b[0] = 0;
    }
    text_canvas(T_LABEL, 30, 2, &f_list, a, ramp_ink, 1);
    text_canvas(T_WHEN, 30, 2, &f_small, b, ramp_dim, 1);
}

static u8 new_card;

static void show_card(u8 idx) {
    const u8 *base;
    card_text(idx);
    new_card = idx >= nsaves;
    if (footer_mode != new_card + 1) footer(new_card);
    if (new_card) {
        plane_fill(VRAM_PLANE_B, TX, TY, TW, TH, PAL(0) | (T_SOLID + C_FILL));
        return;
    }
    slot_path(saves[idx].slot);
    if (fs_map(sav_path, &base)) {
        plane_fill(VRAM_PLANE_B, TX, TY, TW, TH, PAL(0) | (T_SOLID + C_TRACK));
        return;
    }
    plane_fill(VRAM_PLANE_B, TX, TY, TW, TH, PAL(0) | (T_SOLID + C_BG));    /* the new one wipes in on black */
    draw_picture(base);
}

static u8 no_hints;
static void sprites(u8 idx, u8 total) {
    Canvas c;
    spr_reset();
    c = cv(20, 4);
    spr_canvas(&c, 24, 6, T_TITLE, SPR_PRIO);
    c = cv(30, 2);
    spr_canvas(&c, 24, 34, T_NAME, SPR_PRIO);
    spr_canvas(&c, 40, 178, T_LABEL, SPR_PRIO);
    spr_canvas(&c, 40, 194, T_WHEN, SPR_PRIO);
    c = cv(36, 2);
    if (!no_hints) spr_canvas(&c, 24, 208, T_HINTS, SPR_PRIO);
    if (new_card) {
        c = cv(20, 4);
        spr_canvas(&c, TX * 8, TY * 8 + 40, T_NEW, SPR_PRIO);
    }
    if (idx) spr_add(TX * 8 - 18, TY * 8 + 48, 1, 2, SPR_PRIO | T_ARROWS);
    if (idx + 1 < total) spr_add((TX + TW) * 8 + 14, TY * 8 + 48, 1, 2, SPR_PRIO | (T_ARROWS + 2));
}

/* C: the saved screen itself, full size, until a button */
static void full_view(u8 idx) {
    const u8 *base;
    u16 i;
    if (idx >= nsaves) return;
    slot_path(saves[idx].slot);
    if (fs_map(sav_path, &base)) return;
    state_setup(base);
    vdp_display(0);
    /* registers first: the VDP caches sprite table entries as VRAM is written */
    for (i = 0; i < 19; i++) {
        if (i == 1 || i == 15) continue;
        *(vu16 *) 0xC00004 = (u16) (0x8000 | (i << 8) | (i ? R[i] : R[0] & ~0x10));   /* no H-ints */
    }
    *(vu16 *) 0xC00004 = 0x8F02;
    VDP_CTRL32 = VRAM_WR(0);
    {
        const u16 *w = (const u16 *) (scratch + 4000);
        u16 k;
        for (i = 0; i < 128; i++) {                 /* 512 bytes at a time */
            fs_peek(base, 0x10000 + (u32) i * 512, scratch + 4000, 512);
            for (k = 0; k < 256; k++) VDP_DATA16 = w[k];
        }
    }
    VDP_CTRL32 = 0xC0000000;                        /* CRAM 0 */
    for (i = 0; i < 64; i++) VDP_DATA16 = cram[i];
    VDP_CTRL32 = 0x40000010;                        /* VSRAM 0 */
    for (i = 0; i < 40; i++) VDP_DATA16 = vs[i];
    *(vu16 *) 0xC00004 = 0x8F02;
    *(vu16 *) 0xC00004 = (u16) (0x8100 | ((R[1] & 0x08) | 0x44));   /* display on, its V30 bit */
    for (i = 0; i < 20; i++) vdp_vsync();
    for (;;) {
        u16 k;
        vdp_vsync();
        k = pad_poll() | usb_poll();
        if (k & (PAD_A | PAD_B | PAD_C | PAD_START | PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN)) break;
    }
    vdp_display(0);
}

u8 resume_pick(const u8 *full, const LoadStyle *style) {
    const u8 *f = full, *e;
    u8 idx = 0, total, redraw = 1, chosen;
    u16 n;
    for (e = full; *e; e++) if (*e == '/') f = e + 1;
    str_copy(dir, (const u8 *) "/MEGA/gamedata/", PATH_MAX);
    n = str_len(dir);
    str_copy(dir + n, f, PATH_MAX - n);
    find_saves();
    if (!nsaves) return RESUME_NONE;
    ls = style;
    game_name = f;
    for (e = f; *e && *e != '.' && !(*e == ' ' && e[1] == '('); e++);
    game_len = (u16) (e - f);
    total = nsaves + 1;
    pending = 0;
    interruptible = 1;
    for (;;) {
        u16 k;
        if (redraw) {
            footer_mode = 0;
            screen_init();
            new_card = idx >= nsaves;
            sprites(idx, total);
            vdp_display(1);
            frame_end();
            show_card(idx);
            redraw = 0;
        }
        sprites(idx, total);
        frame_end();
        k = pending ? pending : pad_poll() | usb_poll();
        pending = 0;
        if (k & PAD_B) { vdp_display(0); return RESUME_BACK; }
        if ((k & PAD_RIGHT) && idx + 1 < total) {
            idx++;
            sfx(SFX_MOVE);
            new_card = idx >= nsaves;
            sprites(idx, total);
            frame_end();
            show_card(idx);
        }
        if ((k & PAD_LEFT) && idx) {
            idx--;
            sfx(SFX_MOVE);
            new_card = 0;
            sprites(idx, total);
            frame_end();
            show_card(idx);
        }
        if ((k & PAD_C) && idx < nsaves) {
            full_view(idx);
            redraw = 1;
        }
        if (k & (PAD_A | PAD_START)) {
            vdp_display(0);
            if (idx >= nsaves) return RESUME_FRESH;
            chosen = saves[idx].slot;
            if (chosen != 0) {
                u8 free_slot = 0, s;
                u32 sz;
                u16 d, t;
                /* keep the current quick save: it moves to a free slot (or the oldest of 1..9) */
                slot_path(0);
                if (!fs_info(sav_path, &sz, &d, &t)) {
                    u32 oldest = 0xFFFFFFFFUL;
                    u8 old_slot = 9;
                    u8 *src = tmp_src;
                    for (s = 1; s <= 9; s++) {
                        slot_path(s);
                        if (fs_info(sav_path, &sz, &d, &t)) { free_slot = s; break; }
                        if ((((u32) d << 16) | t) < oldest) { oldest = ((u32) d << 16) | t; old_slot = s; }
                    }
                    if (!free_slot) free_slot = old_slot;
                    if (free_slot == saves[idx].slot) {
                        /* the oldest is the one being resumed: it stays; use another */
                        free_slot = free_slot == 9 ? 8 : free_slot + 1;
                    }
                    slot_path(0);
                    str_copy(src, sav_path, PATH_MAX);
                    slot_path(free_slot);
                    if (fs_copy(src, sav_path)) return RESUME_FAIL;
                }
                {
                    u8 *src = tmp_src;
                    slot_path(saves[idx].slot);
                    str_copy(src, sav_path, PATH_MAX);
                    slot_path(0);
                    if (fs_copy(src, sav_path)) return RESUME_FAIL;
                }
            }
            /* say how to get into it, on the picture, for a moment */
            screen_init();
            new_card = 0;
            text_canvas(T_LABEL, 30, 2, &f_list, (const u8 *) "Press START + B in the game", ramp_ink, 1);
            text_canvas(T_WHEN, 30, 2, &f_small, (const u8 *) "to jump into this save", ramp_dim, 1);
            no_hints = 1;
            interruptible = 0;
            sprites(0, 1);
            vdp_display(1);
            frame_end();
            slot_path(chosen);
            {
                const u8 *base;
                if (!fs_map(sav_path, &base)) draw_picture(base);
            }
            for (n = 0; n < 150; n++) {
                sprites(0, 1);
                frame_end();
                if ((pad_poll() | usb_poll()) & (PAD_A | PAD_START)) break;
            }
            vdp_display(0);
            no_hints = 0;
            return RESUME_GO;
        }
    }
}
