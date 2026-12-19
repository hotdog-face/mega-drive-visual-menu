/* The 16-bit console touches: the boot intro (built from the user's own Mega
 * Drive logo files, assets/intro/), and short chimes and ticks written for the
 * console's YM2612 (FM). All notes and patches are original. */
#include "retro.h"
#include "vdp.h"
#include "ui.h"
#include "text.h"
#include "spr.h"
#include "pad.h"

u8 fx_mode;
static u8 held;                 /* sfx_hold: another player owns the FM chip */

/* ================================================================== chips */

#define Z80_BUSREQ  (*(vu16 *) 0xA11100)
#define Z80_RESET   (*(vu16 *) 0xA11200)
#define YM(n)       (*(vu8 *) (0xA04000 + (n)))
#define PSG         (*(vu8 *) 0xC00011)

void ym_write(u8 port, u8 reg, u8 val) {
    u16 t = 0;
    while ((YM(0) & 0x80) && ++t < 1000) ;
    YM(port * 2) = reg;
    t = 0;
    while ((YM(0) & 0x80) && ++t < 1000) ;
    YM(port * 2 + 1) = val;
}

/* A bright FM bell: two operator pairs (algorithm 4), the second pair a 7:4
 * ratio for the shimmer. Values per register, operators in register order
 * (1, 3, 2, 4): DT/MUL, TL, RS/AR, D1R, D2R, SL/RR. */
static const u8 bell[25] = {
    0x2C,                       /* feedback 5, algorithm 4 */
    0x02, 0x07, 0x01, 0x04,
    0x22, 0x2C, 0x14, 0x20,
    0x1F, 0x1F, 0x1F, 0x1F,
    0x08, 0x0C, 0x06, 0x0B,
    0x02, 0x04, 0x02, 0x04,
    0x2F, 0x2F, 0x25, 0x28,
};

#define FM_CH 5
static u8 snd_ready;
static const u8 *ui_patch;                      /* the patch on the UI channels (0: the bell) */

static void fm_patch(u8 ch, const u8 *p) {
    u8 port = ch / 3, c = ch % 3, r, o;
    ym_write(port, 0xB0 + c, p[0]);
    ym_write(port, 0xB4 + c, 0xC0);             /* both speakers */
    for (r = 0; r < 6; r++)
        for (o = 0; o < 4; o++) ym_write(port, 0x30 + r * 16 + o * 4 + c, p[1 + r * 4 + o]);
}

void snd_init(void) {
    u16 t = 0;
    u8 ch;
    /* the Z80's reset line also holds the FM chip in reset: let both out, keep
     * the Z80 off its bus (it has no program) so the 68000 can play the FM */
    Z80_BUSREQ = 0x100;
    Z80_RESET = 0x100;
    while ((Z80_BUSREQ & 0x100) && ++t < 10000) ;
    for (ch = 0; ch < FM_CH; ch++) fm_patch(ch, bell);
    ui_patch = 0;
    snd_ready = 1;
}

static u8 key_code(u8 ch) { return ch < 3 ? ch : ch + 1; }

static void fm_off(u8 ch) { ym_write(0, 0x28, key_code(ch)); }

/* note 0-11 from C, octave = the chip's block */
static void fm_note(u8 ch, u8 oct, u8 note) {
    static const u16 fnum[12] = {644, 682, 723, 766, 811, 859, 910, 965, 1022, 1083, 1147, 1215};
    u8 port = ch / 3, c = ch % 3;
    u16 f = fnum[note];
    fm_off(ch);
    ym_write(port, 0xA4 + c, (oct << 3) | (f >> 8));
    ym_write(port, 0xA0 + c, f & 0xFF);
    ym_write(0, 0x28, 0xF0 | key_code(ch));
}

/* ---- sequences: FM events at frame t; PSG steps of (period, frames) */
typedef struct { u8 t, ch, oct, note; } FmEv;      /* ch 0xFF: all keys off; t 0xFF: end */

enum { C, Cs, D, Ds, E, F, Fs, G, Gs, A, As, B };
static const FmEv launch_chime[] = {
    {0, 0, 5, C}, {3, 1, 5, G}, {6, 2, 6, C}, {24, 0xFF, 0, 0}, {0xFF, 0, 0, 0}};

/* Menu sounds: FM, the way the console's own games sound (2026-12-17: the PSG squares read as "Nintendo").
 * Patches per register, operators in register order (1, 3, 2, 4): DT/MUL, TL, RS/AR, D1R, D2R, SL/RR.
 * Algorithm 4: op1 -> op2 and op3 -> op4, two carriers. */
static const u8 p_click[25] = {         /* metallic tick: high ratios, full feedback, gone in ~3 frames */
    0x3C,                               /* feedback 7, algorithm 4 */
    0x07, 0x03, 0x02, 0x01,
    0x16, 0x1E, 0x0C, 0x10,
    0x1F, 0x1F, 0x1F, 0x1F,
    0x16, 0x18, 0x14, 0x16,
    0x0C, 0x0C, 0x0C, 0x0C,
    0xFF, 0xFF, 0xFF, 0xFF,
};
static const u8 p_pluck[25] = {         /* brassy pluck with a bright attack, short tail */
    0x34,                               /* feedback 6, algorithm 4 */
    0x01, 0x02, 0x01, 0x01,
    0x1A, 0x24, 0x0C, 0x10,
    0x1F, 0x1F, 0x1F, 0x1F,
    0x0E, 0x10, 0x0A, 0x0C,
    0x06, 0x06, 0x06, 0x06,
    0x3F, 0x3F, 0x4D, 0x4D,
};
static const u8 p_glass[25] = {         /* glassy bell for favourites and notes */
    0x2C,                               /* feedback 5, algorithm 4 */
    0x0E, 0x05, 0x02, 0x01,
    0x22, 0x26, 0x10, 0x14,
    0x1F, 0x1F, 0x1F, 0x1F,
    0x0A, 0x0C, 0x08, 0x09,
    0x04, 0x04, 0x04, 0x04,
    0x2F, 0x2F, 0x37, 0x37,
};
static const u8 p_growl[25] = {         /* low gritty zap for delete */
    0x3C,
    0x00, 0x13, 0x00, 0x00,
    0x10, 0x14, 0x0E, 0x12,
    0x1F, 0x1F, 0x1F, 0x1F,
    0x08, 0x08, 0x06, 0x06,
    0x08, 0x08, 0x08, 0x08,
    0x2F, 0x2F, 0x3B, 0x3B,
};

#define UI_A 3                                  /* menu sounds use FM channels 4 and 5 */
#define UI_B 4
static const FmEv s_move[] = {{0, UI_A, 7, E}, {3, 0xFE, 0, 0}, {0xFF, 0, 0, 0}};
static const FmEv s_open[] = {{0, UI_A, 5, G}, {3, UI_B, 6, D}, {14, 0xFE, 0, 0}, {0xFF, 0, 0, 0}};
static const FmEv s_back[] = {{0, UI_A, 6, D}, {3, UI_B, 5, G}, {14, 0xFE, 0, 0}, {0xFF, 0, 0, 0}};
static const FmEv s_fav[] = {{0, UI_A, 6, C}, {3, UI_B, 6, G}, {6, UI_A, 7, E}, {24, 0xFE, 0, 0}, {0xFF, 0, 0, 0}};
static const FmEv s_unfav[] = {{0, UI_A, 6, G}, {4, UI_B, 6, C}, {16, 0xFE, 0, 0}, {0xFF, 0, 0, 0}};
static const FmEv s_del[] = {{0, UI_A, 3, G}, {4, UI_B, 3, D}, {8, UI_A, 2, A}, {26, 0xFE, 0, 0}, {0xFF, 0, 0, 0}};
static const FmEv s_toast[] = {{0, UI_A, 7, A}, {10, 0xFE, 0, 0}, {0xFF, 0, 0, 0}};

static const FmEv *fm_seq;
static u8 fm_t;
static void play_fm(const FmEv *s) {
    fm_seq = s;
    fm_t = 0;
    sfx_step();
}

void sfx_hold(u8 on) {
    held = on;
    fm_seq = 0;
    if (!on) ui_patch = 0;      /* the UI channels were used: patch them again */
}

void sfx_step(void) {
    if (held) return;
    if (fm_seq) {
        while (fm_seq->t == fm_t) {
            if (fm_seq->ch == 0xFF) {
                u8 ch;
                for (ch = 0; ch < FM_CH; ch++) fm_off(ch);
            } else if (fm_seq->ch == 0xFE) {
                fm_off(UI_A);
                fm_off(UI_B);
            } else fm_note(fm_seq->ch, fm_seq->oct, fm_seq->note);
            fm_seq++;
        }
        if (fm_seq->t == 0xFF) fm_seq = 0;
        else fm_t++;
    }
}

static void play_ui(const u8 *patch, const FmEv *seq) {
    if (ui_patch != patch) {                    /* 50 register writes, only when the sound changes */
        fm_patch(UI_A, patch);
        fm_patch(UI_B, patch);
        ui_patch = patch;
    }
    play_fm(seq);
}

void sfx(u8 id) {
    if (fx_mode || !snd_ready || held) return;
    switch (id) {
    case SFX_MOVE: play_ui(p_click, s_move); break;
    case SFX_OPEN: play_ui(p_pluck, s_open); break;
    case SFX_BACK: play_ui(p_pluck, s_back); break;
    case SFX_FAV: play_ui(p_glass, s_fav); break;
    case SFX_UNFAV: play_ui(p_glass, s_unfav); break;
    case SFX_DELETE: play_ui(p_growl, s_del); break;
    case SFX_TOAST: play_ui(p_glass, s_toast); break;
    case SFX_LAUNCH: ui_patch = 0; play_fm(launch_chime); break;
    }
}

/* ================================================================== intro
 * The user's 1988 Japanese Mega Drive logo, rebuilt for the screen and put
 * together like a console boot (art: tools/intro_art.py -> intro_gfx.c):
 *   0-15   white; the red field sweeps in from the top-left, the green one from
 *          the bottom-right (plane B, 2:1 pixel diagonals from 21 edge tiles each)
 *   8-27   the red M slides up the band into place (sprite, then plane A)
 *   25-33  the D's stem drops in; 36-48 the bowl's seven bars light in turn
 *   50-73  "MEGA DRIVE" wipes in along its italic lean (tiles re-masked per frame)
 *   72-79  SEGA comes up white in the green field
 *   84-105 one shine pass (shadow/highlight sprite stripe), hold, 8-frame fade
 * ~2.4 s with an original FM sting; any button cuts straight to the menu.
 * Plane A pixels hidden until revealed are white on the white band: their
 * colours (palette 1) are switched on when the sprite copy lands. */
#include "intro_gfx.h"

#define T_EDGE_R    TILE_ART0
#define T_EDGE_G    (T_EDGE_R + 21)
#define T_GLINT     (T_EDGE_G + 21)
#define T_SEGA      (T_GLINT + 16)
#define T_MARK      (T_SEGA + IA_SEGA_W * IA_SEGA_H)
#define T_MSPR      (T_MARK + IA_TILES)
#define T_SSPR      (T_MSPR + IA_M_W * IA_M_H)

#define VDP_DATA16  (*(vu16 *) 0xC00000)
#define VDP_CTRL32  (*(vu32 *) 0xC00004)
#define VRAM_W(a)   ((0x4000 | ((a) & 0x3FFF)) << 16 | ((a) >> 14))

#define C_RED       RGB(7, 1, 1)        /* #EE2222 -> nearest Mega Drive colour */
#define C_GREEN     RGB(0, 3, 1)        /* #007A2E */
#define C_WHITE     RGB(7, 7, 7)

enum { F_SWEEP = 16, F_M0 = 8, F_M1 = 28, F_S0 = 25, F_S1 = 34, F_BARS = 36, F_W0 = 50, F_W1 = 74,
       F_SEGA = 72, F_G0 = 84, F_G1 = 106, F_FADE = 134, F_END = 142 };

/* original sting: a plucked low C as the M lands, G for the stem, a bell
 * arpeggio with the bars, the full chord on SEGA, a high sparkle on the shine */
static const FmEv sting[] = {
    {F_M1 - 1, 0, 3, C}, {F_S1 - 1, 1, 3, G},
    {F_BARS, 2, 5, C}, {F_BARS + 4, 3, 5, E}, {F_BARS + 8, 4, 5, G}, {F_BARS + 12, 2, 6, C},
    {F_SEGA, 0, 4, C}, {F_SEGA + 1, 1, 4, G}, {F_SEGA + 2, 3, 6, E}, {F_SEGA + 3, 4, 6, G},
    {F_G0 + 6, 2, 7, C}, {F_FADE - 4, 0xFF, 0, 0}, {0xFF, 0, 0, 0}};

static u8 wdone[IA_WORDS];
#ifdef INTRO_PROF
static u16 prof_max, prof_f;
#endif


static u16 field_cell(s16 tx, s16 ty, s16 r, s16 g) {
    s16 b = tx * 8 + ty * 16, k = r - b, j = g - b;
    if (k >= 22) return PRIO | (TILE_SOLID + 1);
    if (k > 0) return PRIO | (T_EDGE_R + k - 1);
    if (j <= 0) {
        s16 sx = tx - IA_SEGA_X, sy = ty - IA_SEGA_Y;
        if (sx >= 0 && sx < IA_SEGA_W && sy >= 0 && sy < IA_SEGA_H)
            return PRIO | (T_SEGA + sy * IA_SEGA_W + sx);
        return PRIO | (TILE_SOLID + 2);
    }
    if (j < 22) return PRIO | (T_EDGE_G + j - 1);
    return PRIO;
}

static void field_row(s16 ty, s16 a, s16 b, s16 r, s16 g) {
    if (a < 0) a = 0;
    if (b > 39) b = 39;
    if (a > b) return;
    VDP_CTRL32 = VRAM_W(VRAM_PLANE_B + (ty * PLANE_W + a) * 2);
    for (; a <= b; a++) VDP_DATA16 = field_cell(a, ty, r, g);
}

/* the fields moved from (r0, g0) to (r1, g1): rewrite only the cells that changed */
static void fields(s16 r0, s16 g0, s16 r1, s16 g1) {
    s16 ty;
    for (ty = 0; ty < 28; ty++) {
        s16 b = ty * 16;
        field_row(ty, (r0 - b - 22) >> 3, (r1 - b) >> 3, r1, g1);
        field_row(ty, (g1 - b - 22) >> 3, (g0 - b) >> 3, r1, g1);
    }
}

/* 32 bytes of a mark tile, keeping nibbles equal to `lab` (recoloured `as`), or
 * with lab 0: everything except wordmark pixels whose wipe value is >= front */
static void tile_pick(u8 *d, const u8 *s, u8 lab, u8 as, s16 tx, s16 ty, s16 front) {
    u16 y, x;
    for (y = 0; y < 8; y++) {
        s32 v = (s32) IA_WIPE_A * (tx * 8) + (s32) IA_WIPE_B * (ty * 8 + y) + IA_WIPE_C;
        for (x = 0; x < 8; x += 2) {
            u8 b = *s++, h = b >> 4, l = b & 15;
            if (lab) {
                h = h == lab ? as : 0;
                l = l == lab ? as : 0;
            } else {
                if (h == 10 && (s16) (v >> 8) >= front) h = 0;
                v += IA_WIPE_A;
                if (l == 10 && (s16) (v >> 8) >= front) l = 0;
                v += IA_WIPE_A;
            }
            *d++ = h << 4 | l;
        }
    }
}

static const u8 *mark_tile(s16 tx, s16 ty) {
    u16 v;
    tx -= IA_X;
    ty -= IA_Y;
    if (tx < 0 || ty < 0 || tx >= IA_W || ty >= IA_H) return 0;
    v = ia_map[ty * IA_W + tx];
    return v ? ia_tiles + (v - 1) * 32 : 0;
}

/* sprite tiles for one label of the mark, in spr_canvas() order */
static void sprite_tiles(u16 tile, s16 bx, s16 by, u8 wt, u8 ht, u8 lab, u8 as) {
    u16 pi, pj, c, r;
    VDP_CTRL32 = VRAM_W(tile * 32);
    for (pj = 0; pj * 4 < ht; pj++) {
        u8 hj = ht - pj * 4 > 4 ? 4 : ht - pj * 4;
        for (pi = 0; pi * 4 < wt; pi++) {
            u8 wi = wt - pi * 4 > 4 ? 4 : wt - pi * 4;
            for (c = 0; c < wi; c++)
                for (r = 0; r < hj; r++) {
                    const u8 *s = mark_tile(bx + pi * 4 + c, by + pj * 4 + r);
                    const u16 *w = (const u16 *) scratch;
                    u16 i;
                    if (s) tile_pick(scratch, s, lab, as, 0, 0, 0);
                    else memset(scratch, 0, 32);
                    for (i = 0; i < 16; i++) VDP_DATA16 = w[i];
                }
        }
    }
}

static void intro_load(void) {
    u16 i, x, y, k;
    u8 *t = scratch;
    /* edge tiles: red where x + 2y < k, green where x + 2y >= k */
    for (k = 1; k <= 21; k++)
        for (i = 0; i < 2; i++) {
            u8 *d = t;
            for (y = 0; y < 8; y++)
                for (x = 0; x < 8; x += 2) {
                    u8 h = i ? (x + 2 * y >= k ? 2 : 0) : (x + 2 * y < k ? 1 : 0);
                    u8 l = i ? (x + 1 + 2 * y >= k ? 2 : 0) : (x + 1 + 2 * y < k ? 1 : 0);
                    *d++ = h << 4 | l;
                }
            vdp_write_vram((i ? T_EDGE_G : T_EDGE_R) * 32 + (k - 1) * 32, t, 32);
        }
    /* the shine: a 32x32 piece (tiles column-major) of a steep stripe, X - Y/2 in [3, 13) */
    for (i = 0; i < 16; i++) {
        u8 *d = t + i * 32;
        for (y = 0; y < 8; y++)
            for (x = 0; x < 8; x += 2) {
                s16 X = (i >> 2) * 8 + x, Y = (i & 3) * 8 + y, u = X - Y / 2;
                *d++ = ((u >= 3 && u < 13) ? 0xE0 : 0) | ((u + 1 >= 3 && u + 1 < 13) ? 0x0E : 0);
            }
    }
    vdp_write_vram(T_GLINT * 32, t, 16 * 32);
    vdp_write_vram(T_SEGA * 32, ia_sega, IA_SEGA_W * IA_SEGA_H * 32);
    for (i = 0; i < IA_TILES; i++) {            /* the mark, wordmark pixels held back */
        tile_pick(t, ia_tiles + i * 32, 0, 0, 0, 0, -32768);
        vdp_write_vram((T_MARK + i) * 32, t, 32);
    }
    for (i = 0; i < IA_WORDS; i++) wdone[i] = 0;
    sprite_tiles(T_MSPR, IA_M_X, IA_M_Y, IA_M_W, IA_M_H, 1, 1);
    sprite_tiles(T_SSPR, IA_S_X, IA_S_Y, IA_S_W, IA_S_H, 2, 2);
    vdp_fill_plane(VRAM_PLANE_A, 0, 0, 64, 32, PRIO);
    vdp_fill_plane(VRAM_PLANE_B, 0, 0, 64, 32, PRIO);
    for (y = 0; y < IA_H; y++) {
        VDP_CTRL32 = VRAM_W(VRAM_PLANE_A + ((IA_Y + y) * PLANE_W + IA_X) * 2);
        for (x = 0; x < IA_W; x++) {
            u16 v = ia_map[y * IA_W + x];
            VDP_DATA16 = v ? PRIO | PAL(1) | (T_MARK + v - 1) : PRIO;
        }
    }
}

static void wipe(s16 front) {
    u16 i;
    for (i = 0; i < IA_WORDS; i++) {
        const IaWord *w = &ia_words[i];
        if (wdone[i] || front <= w->vmin) continue;
        if (front > w->vmax) wdone[i] = 1;
        tile_pick(scratch, ia_tiles + w->tile * 32, 0, 0, w->tx, w->ty, front > w->vmax ? 32767 : front);
        vdp_write_vram((T_MARK + w->tile) * 32, scratch, 32);
    }
}

/* 0..n over n frames, easing out (fast start) or in (fast end) */
static s16 ease_out(s16 f, s16 n, s16 d) { s16 r = n - f; return d - (s16) ((s32) d * r * r / (n * n)); }
static s16 ease_in(s16 f, s16 n, s16 d) { return (s16) ((s32) d * f * f / (n * n)); }

void intro(void) {
    static const Canvas cm = {0, IA_M_W, IA_M_H}, cs = {0, IA_S_W, IA_S_H}, cg = {0, 4, 4};
    s16 f, r = 0, g = 768 + 22, i;
    u8 skip = 0;
    if (fx_mode == 2) return;
    vdp_display(0);
    spr_reset();
    spr_commit();
    intro_load();
    for (i = 0; i < 64; i++) pal_now(i, 0);
    pal_now(0, C_WHITE);
    pal_now(1, C_RED);
    pal_now(2, C_GREEN);
    pal_now(3, C_GREEN);                        /* SEGA: hidden in the green until F_SEGA */
    for (i = 1; i < 10; i++) pal_now(16 + i, C_WHITE);
    pal_now(16 + 10, 0);                        /* wordmark black (revealed by the wipe) */
    pal_now(48 + 1, C_RED);
    pal_now(48 + 2, C_GREEN);
    pal_commit();
    vdp_display(1);
    if (fx_mode == 0 && snd_ready && !held) {
        fm_patch(0, p_pluck);
        fm_patch(1, p_pluck);
        play_fm(sting);
    }
    for (f = 0; f < F_END && !skip; f++) {
        s16 r1 = r, g1 = g;
        if (f < F_SWEEP) {
            r1 = ease_out(f + 1, F_SWEEP, IA_R_FIELD);
            g1 = 768 + 22 - ease_out(f + 1, F_SWEEP, 768 + 22 - IA_G_FIELD);
        }
        spr_reset();
        if (f >= F_M0 && f < F_M1) {
            s16 d = 64 - ease_out(f - F_M0, F_M1 - F_M0, 64);
            spr_canvas(&cm, IA_M_X * 8 - 2 * d, IA_M_Y * 8 + d, T_MSPR, SPR_PRIO | SPR_PAL(3));
        }
        if (f == F_M1) pal_now(16 + 1, C_RED);
        if (f >= F_S0 && f < F_S1) {
            s16 d = 16 - ease_in(f - F_S0, F_S1 - F_S0, 16);
            spr_canvas(&cs, IA_S_X * 8 - d, IA_S_Y * 8 - 2 * d, T_SSPR, SPR_PRIO | SPR_PAL(3));
        }
        if (f == F_S1) pal_now(16 + 2, C_GREEN);
        if (f >= F_BARS && f < F_BARS + 14 && !((f - F_BARS) & 1)) pal_now(16 + 3 + (f - F_BARS) / 2, C_GREEN);
        if (f == F_SEGA) pal_to(3, C_WHITE);
        if (f >= F_G0 && f < F_G1) {
            s16 s = (s16) ((s32) (f - F_G0) * 112 / (F_G1 - F_G0 - 1)), gx = 37 + 2 * s, gy = 102 - s;
            for (i = 0; i < 3; i++) spr_canvas(&cg, gx + 16 * i, gy + 32 * i, T_GLINT, SPR_PRIO | SPR_PAL(3));
        }
        if (f == F_FADE) pal_black_to(0, 64);
        pal_step();
        vdp_vsync();
        pal_commit();
        spr_commit();
        if (r1 != r || g1 != g) fields(r, g, r1, g1);
        r = r1;
        g = g1;
        if (f == F_G0) vdp_reg(12, 0x89);       /* H40 + shadow/highlight: the stripe brightens */
        if (f == F_G1) vdp_reg(12, 0x81);
        sfx_step();
        if (f >= F_W0 && f <= F_W1) wipe((s16) ((s32) (f - F_W0) * 272 / (F_W1 - F_W0)));
        if (pad_poll() & 0xFF) skip = 1;
#ifdef INTRO_PROF
        { u16 v = *(vu16 *) 0xC00008 >> 8; if (v >= 0xE0) v = 0; if (v > prof_max) { prof_max = v; prof_f = f; } }
#endif
#ifdef INTRO_SKIPAT
        if (f == INTRO_SKIPAT) skip = 1;
#endif
#ifdef INTRO_FREEZE
        if (f == INTRO_FREEZE) for (;;) vdp_vsync();   /* screenshots of one moment */
#endif
    }
    /* straight to black: the menu eases up from it (main.c) */
    for (i = 0; i < 64; i++) pal_now(i, 0);
    if (skip) {
        vdp_vsync();
        pal_commit();
    }
    vdp_reg(12, 0x81);
    spr_reset();
    spr_commit();
    vdp_fill_plane(VRAM_PLANE_A, 0, 0, 64, 32, 0);
    vdp_fill_plane(VRAM_PLANE_B, 0, 0, 64, 32, 0);
#ifdef INTRO_PROF
    {   /* the latest scanline any intro frame's work reached, and in which frame */
        u8 b[24];
        b[0] = 'L'; b[1] = '0' + prof_max / 100; b[2] = '0' + prof_max / 10 % 10; b[3] = '0' + prof_max % 10;
        b[4] = ' '; b[5] = 'F'; b[6] = '0' + prof_f / 100; b[7] = '0' + prof_f / 10 % 10; b[8] = '0' + prof_f % 10; b[9] = 0;
        pal_now(15, C_WHITE); pal_commit();
        txt_print(2, 2, TXT_WHITE, b, 12);
        for (;;) vdp_vsync();
    }
#endif
    if (snd_ready && !held) {
        u8 ch;
        fm_seq = 0;
        for (ch = 0; ch < FM_CH; ch++) fm_off(ch);
        fm_patch(0, bell);
        fm_patch(1, bell);
        ui_patch = 0;
    }
}
