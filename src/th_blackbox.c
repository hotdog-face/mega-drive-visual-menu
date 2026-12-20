/* Mega Drive JP theme (index 3; was "Black Box"): the colours and graphic
 * language of the 1988 Japanese Mega Drive logo (the user's own logo files, the
 * boot intro uses the same palette). A white field crossed by the logo's 2:1
 * diagonal: a red wedge top-left (the folder name in white on it), a green
 * wedge bottom-right with white rays fanning from the corner like the D's
 * sunburst. Cover in a black case rule with a green corner, list on the white,
 * selection = a flat red bar with italic ends and white type, title in solid
 * black slanted like the MEGA DRIVE wordmark, developer in green. Flat colours
 * only (no gradients: readability first).
 *
 * Built for speed (2026-12-17 speed pass): the highlight costs no drawing at
 * all. Each list row is drawn once into its slot; the selected row is the same
 * tiles shown with palette 3 (white type), over a red bar of fixed plane tiles.
 * Text renders happen in work(), one a call, after the frame is out; the cover
 * loads only when the cursor rests, a piece at a time, into the slot not shown.
 *
 * Planes: B = the wedges (palette 0); A = cover (SBOX/BOX, palettes 1-2), its
 * frame and the bar (palette 0). Sprites: type, toast.
 * Palette 0 here: 0/5 white, 1 black, 2-4 greys, 6 red (7-8 red-white mixes),
 * 9 green (10-11 green-white mixes). The shared ramps then read: white = black
 * type, ink = white on red, lime = red type. */
#include "ui.h"
#include "vdp.h"
#include "theme_common.h"
#include "pad.h"
#include "intro_gfx.h"

#define T_BG        16          /* 16 background / frame tiles */
#define T_BOXA      32          /* cover: two slots of up to 300 tiles */
#define T_BOXB      340
#define BOX_MAX     300
#define T_ROWS      640         /* NSLOT x 40 (20 x 2) */
#define T_TITLE     1040        /* 22 x 4 */
#define T_META      1128        /* 20 x 2 */
#define T_CRUMB     1168        /* 16 x 2 */
#define T_HINT      1200        /* 32 x 2 */
#define T_TOAST     1280        /* 20 x 2 */
#define T_FAVFX     1320        /* 46 */
#define T_CORNER    1408        /* the green corner's tiles (window area: unused) */

#define NSLOT       10
#define VIEW        8
#define LIST_X      152         /* rows: 2 tiles apart from tile row 5, so the bar is plane tiles */
#define LIST_C      18          /* the bar: columns 18-38 */
#define ROW_R0      5
#define ROW_W       160
#define TITLE_Y     170
#define META_Y      200

#define BOX_C0      2           /* cover area, tiles: 14 x 19 at (2, 5) */
#define BOX_R0      5
#define BOX_W       14
#define BOX_H       19

/* background tiles (palette 0) */
enum { B_RE8 = 0, B_RE16, B_BAR_LT, B_BAR_LB, B_BAR_RT, B_BAR_RB, B_X1, B_X2,
       B_FR_T, B_FR_B, B_FR_L, B_FR_R, B_FR_TL, B_FR_TR, B_FR_BL, B_FR_BR };
enum { C_INK = 1, C_RED = 6, C_GREEN = 9 };
#define R_FIELD     136         /* red: X + 2Y < R_FIELD */
#define JP_RED      RGB(7, 1, 1)        /* the intro's colours (#EE2222, #007A2E nearest) */
#define JP_GREEN    RGB(0, 3, 1)
static const Ramp green = {0, 11, 10, 9};

static void slant(Canvas *c, s16 base);

static u16 slot_key[NSLOT];     /* entry index + 1; 0 = empty */
static u8 slot_w[NSLOT];
static u8 title_typed, title_big;
static u8 crumb_ok, title_ok, meta_ok_drawn, meta_pending, hint_key;
static u16 hint_w;
static enum { X_IDLE, X_OPEN, X_LOAD, X_SHOW } box;
static u16 box_base, box_shown; /* the slot loading, the slot on screen (never the same) */
static s16 bar_r;               /* tile row of the bar on plane A, -1 = none */

/* ------------------------------------------------------------------ set-up */

static void bg_tiles(void) {
    Canvas c = cv(16, 1);
    u8 y;
    canvas_clear(&c, 0);
    /* the red wedge's edge: red where x + 2y < 8 or < 16 (2:1, as in the logo) */
    for (y = 0; y < 8; y++) {
        if (8 - 2 * y > 0) canvas_rect(&c, 0, y, 8 - 2 * y, 1, C_RED);
        canvas_rect(&c, 8, y, 16 - 2 * y > 8 ? 8 : 16 - 2 * y, 1, C_RED);
    }
    /* the selection bar's italic ends, 16 px tall leaning 1:2: left edge 7 - y/2, right 8 - y/2 */
    for (y = 0; y < 16; y++) {
        s16 e = 7 - y / 2;
        canvas_rect(&c, (y < 8 ? 16 : 24) + e, y & 7, 8 - e, 1, C_RED);
        canvas_rect(&c, y < 8 ? 32 : 40, y & 7, 8 - y / 2, 1, C_RED);
    }
    /* the case frame: a 2 px black rule just outside the cover, green top-left corner */
    canvas_rect(&c, 64, 5, 8, 2, C_INK);            /* top */
    canvas_rect(&c, 72, 1, 8, 2, C_INK);            /* bottom */
    canvas_rect(&c, 85, 0, 2, 8, C_INK);            /* left */
    canvas_rect(&c, 89, 0, 2, 8, C_INK);            /* right */
    /* top-left: plain black corner (the green accent read as a glitch, 12-18) */
    canvas_rect(&c, 101, 5, 3, 2, C_INK);
    canvas_rect(&c, 101, 5, 2, 3, C_INK);
    canvas_rect(&c, 104, 5, 3, 2, C_INK);           /* top-right */
    canvas_rect(&c, 105, 5, 2, 3, C_INK);
    canvas_rect(&c, 117, 0, 2, 3, C_INK);           /* bottom-left */
    canvas_rect(&c, 117, 1, 3, 2, C_INK);
    canvas_rect(&c, 120, 1, 3, 2, C_INK);           /* bottom-right */
    canvas_rect(&c, 121, 0, 2, 3, C_INK);
    canvas_upload(&c, T_BG);
    vdp_write_vram(T_CORNER * 32, jp_corner_tiles, JP_CTILES * 32);
}

/* plane B cell (x, r) of the field: white, the red wedge or the green corner */
static u16 bg_cell(s16 x, s16 r) {
    s16 k = R_FIELD - 8 * x - 16 * r;
    if (k > 0) return k >= 22 ? TILE_SOLID + C_RED : T_BG + (k >= 16 ? B_RE16 : B_RE8);
    if (x >= 40 - JP_CW && x < 40 && r >= 28 - JP_CH && r < 28) {
        u8 m = jp_corner_map[(r - 28 + JP_CH) * JP_CW + x - 40 + JP_CW];
        if (m) return m == 1 ? TILE_SOLID + C_GREEN : T_CORNER + m - 2;
    }
    return 0;
}

static void bg_plane(void) {
    s16 r, x;
    plane_fill(VRAM_PLANE_B, 0, 0, 64, 32, 0);
    for (r = 0; r < 28; r++)
        for (x = 0; x < 40; x++) {
            u16 t = bg_cell(x, r);
            if (t) plane_fill(VRAM_PLANE_B, x, r, 1, 1, t);
        }
}

/* Covers are converted for a black backdrop: their black is colour 0, which
 * the VDP draws see-through. Put solid black on plane B behind the cover
 * (and give the field back when the cover goes). */
static s16 back_c, back_r, back_w, back_h;
static void cover_back(s16 c0, s16 r0, s16 w, s16 h) {
    s16 r, x;
    for (r = back_r; r < back_r + back_h; r++)
        for (x = back_c; x < back_c + back_w; x++)
            if (!(w && x >= c0 && x < c0 + w && r >= r0 && r < r0 + h))    /* only what the new one leaves */
                plane_fill(VRAM_PLANE_B, x, r, 1, 1, bg_cell(x, r));
    if (w) plane_fill(VRAM_PLANE_B, c0, r0, w, h, TILE_SOLID + C_INK);
    back_c = c0; back_r = r0; back_w = w; back_h = h;
}

static void init(void) {
    flash_x = 48;                                /* letter-jump badge: over the cover, left of the list */
    flash_y = 92;
    u16 i;
    vdp_display(0);
    *(vu16 *) 0xC00004 = 0x8C81;                 /* H40, no shadow */
    *(vu16 *) 0xC00004 = 0x8700;                 /* backdrop: colour 0 (white here) */
    for (i = 0; i < 64; i++) pal_now(i, 0);
    pal_now(0, RGB(7, 7, 7));
    pal_now(1, 0);                               /* type: black, antialiased into the white */
    pal_now(2, RGB(1, 1, 1));
    pal_now(3, RGB(4, 4, 4));
    pal_now(4, RGB(6, 6, 6));
    pal_now(5, RGB(7, 7, 7));
    pal_now(6, JP_RED);
    pal_now(7, RGB(7, 3, 3));
    pal_now(8, RGB(7, 5, 5));
    pal_now(9, JP_GREEN);
    pal_now(10, RGB(2, 4, 3));
    pal_now(11, RGB(5, 6, 5));
    pal_now(48 + 1, RGB(7, 7, 7));               /* palette 3: the selected row, white on the red bar */
    pal_now(48 + 2, RGB(7, 7, 7));
    pal_now(48 + 3, RGB(7, 5, 5));
    pal_now(48 + 4, RGB(7, 3, 3));
    pal_now(48 + 6, RGB(7, 7, 7));
    pal_commit();
    bg_tiles();
    plane_fill(VRAM_PLANE_A, 0, 0, 64, 32, 0);
    bg_plane();
    back_w = 0;
    for (i = 0; i < NSLOT; i++) slot_key[i] = 0;
    crumb_ok = title_ok = title_typed = meta_ok_drawn = meta_pending = 0;
    hint_key = 0xFF;
    box = X_IDLE;
    box_base = box_shown = T_BOXA;
    bar_r = -1;
    fav_fx_init(T_FAVFX, 6);
    vdp_display(1);
}

static void refresh(u8 what) {
    u8 i;
    if (what == R_FAV) {
        slot_key[cursor % NSLOT] = 0;            /* the row's star */
        meta_pending = 1;
        return;
    }
    if (what & R_DIR) {
        crumb_ok = 0;
        for (i = 0; i < NSLOT; i++) slot_key[i] = 0;
    }
    title_ok = title_typed = 0;
    meta_ok_drawn = 0;
    meta_pending = 0;
    if (box == X_OPEN || box == X_LOAD) {        /* moved on: drop the load, the cover on screen stays */
        vma_close();
        box = X_IDLE;
    }
    if (what & R_FAV) meta_pending = 1;
}

static void rest(void) {
    meta_pending = 1;
    box = X_OPEN;
}

/* ------------------------------------------------------------------ drawing */

static void draw_row(u16 idx) {
    Canvas c = cv(20, 2);
    const Entry *e = &rows[idx - top];
    u8 name[NAME_MAX + 1], fav = entry_is_fav(e);
    s16 x;
    canvas_clear(&c, 0);
    clean_name(e, name, sizeof (name));
    x = text_draw_fit(&c, &f_list, 6, 2, name, NAME_MAX, e->is_dir ? white : light, ROW_W - (e->is_dir || fav ? 18 : 6));
    if (e->is_dir) chevron(&c, x + 4, 4, 3);
    if (fav) star(&c, x + 4, 4, 6);
    canvas_upload(&c, T_ROWS + (idx % NSLOT) * 40);
    slot_key[idx % NSLOT] = idx + 1;
    x += e->is_dir || fav ? 14 : 4;
    slot_w[idx % NSLOT] = x > ROW_W ? ROW_W : x;
}

static void draw_crumb(void) {
    Canvas c = cv(16, 2);
    u8 name[NAME_MAX + 1];
    canvas_clear(&c, 0);
    str_copy(name, folder_name(), sizeof (name));
    upper(name);
    text_draw_fit(&c, &f_smallb, 0, 3, name, NAME_MAX, ink, 84);     /* stays on the red wedge */
    slant(&c, 15);
    canvas_upload(&c, T_CRUMB);
    crumb_ok = 1;
}

/* Italic, like the MEGA DRIVE wordmark: each pixel row above `base` moves right
 * 1 px per 4 rows (whole bytes plus a nibble step, ~0.4 frame for the title). */
static void slant(Canvas *c, s16 base) {
    s16 y, pitch = c->wt * 4;
    for (y = 0; y < c->ht * 8 && y < base; y++) {
        s16 sh = (base - y) >> 2, k = sh >> 1, i;
        u8 *p = c->buf + y * pitch;
        if (!sh) continue;
        if (sh & 1) {                            /* odd: new[i] = lo(old[i-k-1]) : hi(old[i-k]) */
            for (i = pitch - 1; i > k; i--) p[i] = (p[i - k - 1] << 4) | (p[i - k] >> 4);
            p[k] = p[0] >> 4;
            for (i = k - 1; i >= 0; i--) p[i] = 0;
        } else {
            for (i = pitch - 1; i >= k; i--) p[i] = p[i - k];
            for (i = k - 1; i >= 0; i--) p[i] = 0;
        }
    }
}

/* The title in two work calls, so neither holds the pad long: the type (call 1),
 * then the italic slant and upload (call 2). Its canvas sits at scratch + 4096,
 * clear of what the toast and the picture loader use between the two calls. */
static Canvas title_cv(void) {
    Canvas c;
    c.buf = scratch + 4096;
    c.wt = 22;
    c.ht = 4;
    return c;
}

static void draw_title(void) {
    Canvas c = title_cv();
    u8 name[NAME_MAX + 1];
    canvas_clear(&c, 0);
    if (count) clean_name(&cur, name, sizeof (name));
    else str_copy(name, (const u8 *) "Empty folder", sizeof (name));
    upper(name);
    title_big = text_width(&f_title, name, NAME_MAX) <= 150;      /* clear of the green corner */
    if (title_big) text_draw(&c, &f_title, 0, 2, name, NAME_MAX, white, 152);
    else text_draw_fit(&c, &f_listb, 0, 8, name, NAME_MAX, white, 150);
    title_typed = 1;
}

static void finish_title(void) {
    Canvas c = title_cv();
    slant(&c, title_big ? 26 : 22);
    canvas_upload(&c, T_TITLE);
    title_typed = 0;
    title_ok = 1;
}

static void draw_meta(void) {
    Canvas c = cv(20, 2);
    u8 line[48];
    s16 x = 0;
    canvas_clear(&c, 0);
    line[0] = 0;
    if (count && cur.is_dir) str_copy(line, (const u8 *) (cur.kind == LIST_JUKE ? "MUSIC PLAYER" : "FOLDER"), sizeof (line));
    else if (meta_ok) { str_copy(line, meta.dev, sizeof (line)); upper(line); }
    if (cur_fav) { star(&c, 0, 4, 6); x = 11; }
    x = text_draw_fit(&c, &f_smallb, x, 2, line, 40, green, meta_ok && meta.year ? 92 : 124);
    if (meta_ok && meta.year && !cur.is_dir) {
        u8 y[6];
        y[0] = ' ';
        y[1] = '0' + meta.year / 1000;
        y[2] = '0' + meta.year / 100 % 10;
        y[3] = '0' + meta.year / 10 % 10;
        y[4] = '0' + meta.year % 10;
        y[5] = 0;
        text_draw(&c, &f_smallb, x + 4, 2, y, 6, white, 132);
    }
    canvas_upload(&c, T_META);
    meta_ok_drawn = 1;
}

static void draw_hints(u8 key) {
    Canvas c = cv(32, 2);
    s16 x = 0;
    canvas_clear(&c, 0);
    x = hint(&c, x, 'A', 6, key & 1 ? "OPEN" : "PLAY");
    if (key & 2) x = hint(&c, x + 8, 'B', 2, "BACK");
    x = hint_start(&c, x + 8, "OPTIONS");
    canvas_upload(&c, T_HINT);
    hint_w = x;
    hint_key = key;
}

/* ------------------------------------------------------------------ cover */

static void box_swap(void) {
    u16 i, w = vma.w, h = vma.h, c0 = BOX_C0 + (BOX_W - w) / 2, r0 = BOX_R0 + (BOX_H - h) / 2, p = 0;
    plane_fill(VRAM_PLANE_A, BOX_C0 - 1, BOX_R0 - 1, BOX_W + 2, BOX_H + 2, 0);
    (void) i;
    plane_put(VRAM_PLANE_A, c0, r0, (1 << 13) + box_base, 0, 0);
    plane_fill(VRAM_PLANE_A, c0, r0 - 1, w, 1, p | (T_BG + B_FR_T));
    plane_fill(VRAM_PLANE_A, c0, r0 + h, w, 1, p | (T_BG + B_FR_B));
    plane_fill(VRAM_PLANE_A, c0 - 1, r0, 1, h, p | (T_BG + B_FR_L));
    plane_fill(VRAM_PLANE_A, c0 + w, r0, 1, h, p | (T_BG + B_FR_R));
    plane_fill(VRAM_PLANE_A, c0 - 1, r0 - 1, 1, 1, p | (T_BG + B_FR_TL));
    plane_fill(VRAM_PLANE_A, c0 + w, r0 - 1, 1, 1, p | (T_BG + B_FR_TR));
    plane_fill(VRAM_PLANE_A, c0 - 1, r0 + h, 1, 1, p | (T_BG + B_FR_BL));
    plane_fill(VRAM_PLANE_A, c0 + w, r0 + h, 1, 1, p | (T_BG + B_FR_BR));
    cover_back(c0, r0, w, h);
    for (i = 0; i < 32; i++) pal_now(16 + i, vma.pal[i]);
    box_shown = box_base;
}

static void box_clear(void) {                   /* no cover for this one: an empty field, not the last game's box */
    plane_fill(VRAM_PLANE_A, BOX_C0 - 1, BOX_R0 - 1, BOX_W + 2, BOX_H + 2, 0);
    cover_back(0, 0, 0, 0);
}

static void box_frame(void) {
    switch (box) {
    case X_OPEN:
        box = X_IDLE;
        if (!count || (vma_open("SBOX") && vma_open("BOX"))) {
            vblank_once = box_clear;
            return;
        }
        box_base = box_shown == T_BOXA ? T_BOXB : T_BOXA;     /* (a cancelled load may have used it) */
        box = X_LOAD;
        return;
    case X_LOAD:
        if (!vma_step(box_base, BOX_MAX)) return;
        if (!vma_complete(BOX_MAX)) { box = X_IDLE; return; }   /* closed mid-load: keep the one shown */
        vblank_once = vma.w && vma.w <= BOX_W && vma.h <= BOX_H ? box_swap : box_clear;
        box = X_SHOW;
        return;
    default:
        return;
    }
}

/* ------------------------------------------------------------------ frame */

/* After the frame is out: at most one text render, else the cover loads. */
static void work(void) {
    u16 i;
    u8 key, held = (pad_held() & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT)) != 0;
    if (count) {
        for (i = top; i < top + view_rows && i < count; i++) {
            if (slot_key[i % NSLOT] != i + 1) { draw_row(i); return; }
        }
    }
    if (held) return;
    if (title_typed) { finish_title(); return; }
    if (!title_ok) { draw_title(); return; }
    if (!crumb_ok) { draw_crumb(); return; }
    if (meta_pending && !meta_ok_drawn) { draw_meta(); meta_pending = 0; return; }
    key = (count && cur.is_dir ? 1 : 0) | (path[1] ? 2 : 0);
    if (key != hint_key) { draw_hints(key); return; }
    box_frame();
}

static void frame(void) {
    u16 i;
    s16 r = count ? ROW_R0 + (s16) (cursor - top) * 2 : -1, y;
    Canvas c;
    if (r != bar_r) {                           /* the red bar: two plane rows, no drawing */
        if (bar_r >= 0) plane_fill(VRAM_PLANE_A, LIST_C, bar_r, 21, 2, 0);
        if (r >= 0) {
            plane_fill(VRAM_PLANE_A, LIST_C + 1, r, 19, 2, TILE_SOLID + C_RED);
            plane_fill(VRAM_PLANE_A, LIST_C, r, 1, 1, T_BG + B_BAR_LT);
            plane_fill(VRAM_PLANE_A, LIST_C, r + 1, 1, 1, T_BG + B_BAR_LB);
            plane_fill(VRAM_PLANE_A, LIST_C + 20, r, 1, 1, T_BG + B_BAR_RT);
            plane_fill(VRAM_PLANE_A, LIST_C + 20, r + 1, 1, 1, T_BG + B_BAR_RB);
        }
        bar_r = r;
    }
    toast_frame(T_TOAST, 0, ink, 6);
    c = cv(32, 2);
    if (hint_key != 0xFF) spr_canvas_w(&c, 314 - hint_w, 6, T_HINT, SPR_PRIO, hint_w);
    c = cv(16, 2);
    if (crumb_ok) spr_canvas(&c, 10, 6, T_CRUMB, SPR_PRIO);
    if (count) fav_fx_frame(LIST_X + slot_w[cursor % NSLOT] - 6, r * 8 + 8, 0);
    c = cv(20, 2);
    for (i = top; i < top + view_rows && i < count; i++) {
        u16 s = i % NSLOT;
        if (slot_key[s] != i + 1) continue;
        y = (ROW_R0 + (s16) (i - top) * 2) * 8 - 1;
        spr_canvas_w(&c, LIST_X, y, T_ROWS + s * 40, SPR_PRIO | (i == cursor ? SPR_PAL(3) : 0), slot_w[s]);
    }
    if (title_ok) { c = cv(22, 4); spr_canvas(&c, LIST_X - 4, TITLE_Y, T_TITLE, SPR_PRIO); }
    if (meta_ok_drawn) { c = cv(20, 2); spr_canvas(&c, LIST_X - 2, META_Y, T_META, SPR_PRIO); }
    ui_ready = (count ? 1 : 0) | (title_ok ? 2 : 0);
}

const Theme th_blackbox = {"Mega Drive JP", VIEW, init, refresh, rest, frame, work};
