/* Shapes theme (early-90s Japanese Mega Drive print style): one game at a time
 * on cream paper, flat starbursts in the game's own key colours with an
 * off-register pale copy, a yellow circle crossed by thin double lines, a blue
 * sawtooth band, registration dots, the box art with a hard black shadow, and
 * a huge black title with a key-colour drop shadow. Moving to the next game morphs the shape
 * colours (palette 3 fades channel by channel) and slides the new title in.
 *
 * Planes: B = shapes (palette 3, colours from the game's META);
 *         A = box art (SBOX, palettes 1-2). Sprites: all type. No shadow mode. */
#include "ui.h"
#include "vdp.h"
#include "theme_common.h"
#include "theme_gfx.h"
#include "pad.h"

#define T_BG        16          /* shapes_bg tiles: up to 560 */
#define T_BOX       580         /* SBOX: up to 300 tiles, two slots: */
#define T_BOX2      180         /* the next box loads here while one shows */
#define BOX_MAX     300
#define T_TITLE     880         /* title lines: 880 and 990 (22 x 5), 1426 (22 x 4) */
#define T_INFO      1100        /* 22 x 4 */
#define T_DOTS      1190        /* 8: the ring and the small dot, 2 x 2 each */
#define T_HINT      1230        /* 24 x 2 */
#define T_HEAD      1280        /* 16 x 2 */
#define T_BAR       1320        /* 2 x 1, solid key colour */
#define T_TOAST     1330        /* 20 x 2 */
#define T_FAVFX     1380        /* 46: favorite star animation */
#define BOX_X       25
#define BOX_Y       5

#define PAPER       RGB(7, 7, 6)
#define BLUE        RGB(0, 2, 6)

static const Ramp type = {0, 3, 1, 1};
static u8 tl_name[NAME_MAX + 1], tl_n, tl_done, tl_big, tl_fit[3];   /* the title, a line at a time */
static u8 tl_start[3], tl_len[3];
static u8 head_ok, title_ok, info_ok, dots_ok, hint_key;
static u16 hint_w;
static enum { B_IDLE, B_FADE, B_LOAD, B_SHOW } box;
static void dots_init(void);

/* default key colours (folders, games without META) */
static const u16 def_keys[3] = {RGB(7, 4, 0), RGB(0, 2, 7), RGB(7, 1, 1)};

static u16 key1;

/* Line scrolling: the sawtooth band runs like a conveyor, and a new box slides
 * in from the right onto its shadow. Written during the blank (vblank_hook). */
#define BAND_Y      206
static u16 tick, slide_px, slide_done;
static u32 hs[224];

static void hscroll(void) {
    u16 i, b = (u16) (-(s16) (tick >> 1)) & 15;
    for (i = BAND_Y; i < 224; i++) hs[i] = b;               /* plane B only */
    vdp_write_vram(VRAM_HSCROLL + BAND_Y * 4, hs + BAND_Y, (224 - BAND_Y) * 4);
    if (!slide_done) {
        u32 a = (u32) slide_px << 16;                       /* plane A only */
        for (i = BOX_Y * 8; i < (BOX_Y + 19) * 8; i++) hs[i] = a;
        vdp_write_vram(VRAM_HSCROLL + BOX_Y * 8 * 4, hs + BOX_Y * 8, 19 * 8 * 4);
        slide_done = slide_px == 0;
    }
}

static void set_keys(const u16 *k) {
    key1 = k[0];
    pal_now(48 + 1, RGB(7, 7, 7));               /* the burst pops white, then takes the colour */
    if (box != B_SHOW) pal_to(48 + 4, k[0]);     /* no box yet: shadow blends into the burst */
    pal_to(48 + 1, k[0]);
    pal_to(48 + 2, k[1]);
    pal_to(48 + 3, k[2]);
    pal_to(6, k[0]);            /* the title bar and the A button follow key colour 1 */
}

static void init(void) {
    flash_x = 232;                                /* letter-jump badge: over the cover */
    flash_y = 92;
    u16 i;
    vdp_display(0);
    *(vu16 *) 0xC00004 = 0x8C81;                 /* H40, no shadow */
    *(vu16 *) 0xC00004 = 0x8700;
    for (i = 0; i < 64; i++) pal_now(i, PAPER);
    /* sprite inks on paper: 1 black type, 2 blue (secondary type, pills),
     * 3-4 greys for edges, 5 white (letters on pills), 6 key colour 1 */
    pal_now(1, RGB(0, 0, 0));
    pal_now(2, BLUE);
    pal_now(3, RGB(3, 3, 3));
    pal_now(4, RGB(6, 6, 5));
    pal_now(5, RGB(7, 7, 7));
    pal_now(6, def_keys[0]);
    pal_now(7, RGB(6, 6, 6));
    pal_now(8, RGB(5, 5, 5));
    pal_now(9, RGB(0, 0, 0));
    for (i = 1; i < 4; i++) pal_now(48 + i, def_keys[i - 1]);
    pal_now(48 + 4, def_keys[0]);                /* box shadow, black once a box shows */
    pal_now(48 + 5, RGB(0, 0, 0));
    pal_now(48 + 6, BLUE);
    pal_now(48 + 7, RGB(7, 6, 0));
    pal_now(48 + 8, RGB(7, 5, 5));               /* pale misprint copy */
    pal_commit();
    vdp_write_vram(T_BG * 32, shapes_bg_tiles, shapes_bg_ntiles * 32);
    memset(scratch, 0x66, 64);
    vdp_write_vram(T_BAR * 32, scratch, 64);
    plane_fill(VRAM_PLANE_A, 0, 0, 64, 32, 0);
    {
        u16 x, y;
        for (y = 0; y < 28; y++) {
            for (x = 0; x < 40; x++) {
                u16 m = shapes_bg_map[y * 40 + x];
                vdp_fill_plane(VRAM_PLANE_B, x, y, 1, 1, m ? (3 << 13) | (T_BG + m - 1) : 0);
            }
        }
    }
    head_ok = title_ok = info_ok = 0;
    dots_init();
    hint_key = 0xFF;
    box = B_IDLE;
    *(vu16 *) 0xC00004 = 0x8B03;                 /* scroll by line */
    tick = 0;
    slide_px = 0;
    slide_done = 0;
    vblank_hook = hscroll;
    fav_fx_init(T_FAVFX, 6);
    vdp_display(1);
}

static void refresh(u8 what) {
    if (what == R_FAV) { info_ok = 0; return; }
    if (what & R_DIR) head_ok = 0;
    title_ok = info_ok = 0;
    tl_done = tl_n = 0;
    if (box == B_LOAD || box == B_FADE) {   /* the old box stays up until the next one is in */
        vma_close();
        box = B_IDLE;
    }
}

static void rest(void) {
    set_keys(meta_ok ? meta.keys : def_keys);
    info_ok = 0;                /* meta just arrived */
    box = B_FADE;
}

/* ------------------------------------------------------------------ text */

static void draw_head(void) {
    Canvas c = cv(16, 2);
    u8 name[NAME_MAX + 1];
    canvas_clear(&c, 0);
    disc(&c, 5, 7, 5, 1);
    disc(&c, 5, 7, 3, 0);
    canvas_rect(&c, 0, 2, 5, 11, 1);
    str_copy(name, folder_name(), sizeof (name));
    upper(name);
    text_draw_fit(&c, &f_demi, 16, 2, name, NAME_MAX, white, 126);
    canvas_upload(&c, T_HEAD);
    head_ok = 1;
}

/* The title, planned once (font and line breaks), then drawn a line per work
 * call into its own canvas, so no single render holds the pad for long. The
 * key-colour drop shadow was dropped in the speed pass (it doubled the cost). */
static const u16 tl_tile[3] = {880, 990, 1426};     /* 22 x 5, 22 x 5, 22 x 4 */

/* chars from s that fit in maxw, broken at a space when it can be; *word = 0 if a word is too wide */
static u16 line_cut(const Font *f, const u8 *name, u16 s, u16 n, u16 maxw, u8 *word) {
    u16 cut = s, w = 0;
    while (cut < n) {
        u8 ch = name[cut];
        if (ch >= 'a' && ch <= 'z' && f->last < 'a') ch -= 32;
        if (ch < f->first || ch > f->last) ch = '?';
        if (w + f->adv[ch - f->first] > maxw) break;
        w += f->adv[ch - f->first];
        cut++;
    }
    *word = 1;
    if (cut < n && name[cut] != ' ') {
        u16 sp = cut;
        while (sp > s && name[sp] != ' ') sp--;
        if (sp > s) cut = sp;
        else *word = 0;
    }
    return cut;
}

static void title_plan(void) {
    const Font *f = &f_hero;
    u16 n, s, cut, lines, maxw = 172;
    u8 word;
    if (count) clean_name(&cur, tl_name, sizeof (tl_name));
    else str_copy(tl_name, (const u8 *) "Empty folder", sizeof (tl_name));
    upper(tl_name);
    n = str_len(tl_name);
    /* the big face if it fits on two lines, else the smaller one on three */
    for (s = 0, lines = 0; s < n && lines < 3; lines++) {
        cut = line_cut(f, tl_name, s, n, maxw, &word);
        if (!word) { lines = 9; break; }
        s = cut + (tl_name[cut] == ' ');
    }
    tl_big = !(s < n || lines > 2);
    if (!tl_big) f = &f_title;
    for (s = 0, tl_n = 0; s < n && tl_n < (tl_big ? 2 : 3); tl_n++) {
        cut = line_cut(f, tl_name, s, n, maxw, &word);
        tl_start[tl_n] = s;
        tl_fit[tl_n] = tl_n == (tl_big ? 1 : 2);      /* the last line takes the rest, with ... */
        tl_len[tl_n] = tl_fit[tl_n] ? n - s : cut - s;
        s = cut + (tl_name[cut] == ' ');
    }
    tl_done = 0;
}

static void draw_title_line(void) {
    Canvas c = cv(22, tl_done < 2 ? 5 : 4);
    const Font *f = tl_big ? &f_hero : &f_title;
    u8 i = tl_done;
    canvas_clear(&c, 0);
    if (tl_fit[i]) text_draw_fit(&c, f, 0, 0, tl_name + tl_start[i], tl_len[i], type, 172);
    else text_draw(&c, f, 0, 0, tl_name + tl_start[i], tl_len[i], type, 173);
    canvas_upload(&c, tl_tile[i]);
    tl_done++;
    if (tl_done >= tl_n) title_ok = 1;
}

static void draw_title(void) {
    if (!tl_done && !title_ok) title_plan();
    if (tl_n) draw_title_line();
    else title_ok = 1;
}

static void draw_info(void) {
    Canvas c = cv(22, 4);
    u8 line[64];
    canvas_clear(&c, 0);
    if (count && cur.is_dir) {
        text_draw(&c, &f_demi, 0, 0, (const u8 *) (cur.kind == LIST_JUKE ? "Music player" : "Folder"), 12, light, 176);
    } else if (meta_ok) {
        u16 i;
        str_copy(line, meta.dev, sizeof (line));
        if (meta.year) {
            u8 y[10] = {' ', ' ', '/', ' ', ' ', 0};
            y[4] = '0' + meta.year / 1000;
            y[5] = '0' + meta.year / 100 % 10;
            y[6] = '0' + meta.year / 10 % 10;
            y[7] = '0' + meta.year % 10;
            y[8] = 0;
            str_append(line, y, sizeof (line));
        }
        if (cur_fav) star(&c, 0, 3, 6);                 /* in Favorites */
        text_draw_fit(&c, &f_demi, cur_fav ? 10 : 0, 0, line, 63, light, 174);
        for (i = 0; meta.genre[i] && meta.genre[i] != ',' && i < 30; i++) line[i] = meta.genre[i];
        line[i] = 0;
        if (meta.players) {
            u8 p[16] = {',', ' ', '1', ' ', 'p', 'l', 'a', 'y', 'e', 'r', 0};
            if (meta.players > 1) {
                p[3] = '-';
                p[4] = '0' + (meta.players > 9 ? 9 : meta.players);
                str_copy(p + 5, (const u8 *) " players", 10);
            }
            str_append(line, i ? p : p + 2, sizeof (line));
        }
        text_draw_fit(&c, &f_med, 0, 15, line, 63, light, 174);
    }
    canvas_upload(&c, T_INFO);
    info_ok = 1;
}

/* The position dots: a ring and a small dot drawn once (init), placed as
 * sprites every frame, so they follow the cursor the same frame it moves. */
static void dots_init(void) {
    Canvas c = cv(2, 2);
    canvas_clear(&c, 0);
    disc(&c, 5, 7, 5, 1);
    disc(&c, 5, 7, 3, 0);
    disc(&c, 5, 7, 2, 1);
    canvas_upload(&c, T_DOTS);
    canvas_clear(&c, 0);
    disc(&c, 5, 7, 2, 3);
    canvas_upload(&c, T_DOTS + 4);
    dots_ok = 1;
}

static void draw_hints(u8 key) {
    Canvas c = cv(24, 2);
    s16 x = 0;
    canvas_clear(&c, 0);
    x = hint(&c, x, 'A', 6, key & 1 ? "OPEN" : "PLAY");
    if (key & 2) x = hint(&c, x + 8, 'B', 2, "BACK");
    x = hint_start(&c, x + 8, "OPTIONS");
    canvas_upload(&c, T_HINT);
    hint_w = x;
    hint_key = key;
}

/* ------------------------------------------------------------------ box */

static u16 box_base;            /* the slot the box loads into */
static u16 box_shown;           /* the slot on screen: a load never goes there */

static void box_swap(void) {
    u16 i;
    plane_fill(VRAM_PLANE_A, BOX_X, BOX_Y, 14, 19, 0);
    plane_put(VRAM_PLANE_A, BOX_X, BOX_Y, (1 << 13) + box_base, 0, 0);
    for (i = 0; i < 32; i++) pal_now(16 + i, vma.pal[i]);
    pal_now(48 + 4, RGB(0, 0, 0));
    box_shown = box_base;
}

static void box_frame(void) {
    switch (box) {
    case B_FADE:
        box = B_IDLE;
        if (!count || (vma_open("SBOX") && vma_open("BOX"))) {
            plane_fill(VRAM_PLANE_A, BOX_X, BOX_Y, 14, 19, 0);
            pal_to(48 + 4, key1);           /* no box, no shadow */
            return;
        }
        box_base = box_shown == T_BOX ? T_BOX2 : T_BOX;   /* not the one on screen (a cancelled load flips too) */
        box = B_LOAD;
        return;
    case B_LOAD:
        if (!vma_step(box_base, BOX_MAX)) return;
        if (!vma_complete(BOX_MAX)) { box = B_IDLE; return; }   /* closed mid-load: keep the one shown */
        if (vma.w <= 14 && vma.h <= 19) {
            vblank_once = box_swap;         /* (no push-in: speed pass) */
        }
        box = B_SHOW;
        return;
    default:
        return;
    }
}

/* After the frame is out: one text render (the title is the big one), else
 * the box loads in the rest of the frame. While a direction is held only the
 * position dots are drawn. */
static void work(void) {
    u8 key, held = (pad_held() & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT)) != 0;
    if (held) return;
    if (!title_ok) { draw_title(); return; }
    if (!head_ok) { draw_head(); return; }
    if (!info_ok) { draw_info(); return; }
    key = (count && cur.is_dir ? 1 : 0) | (path[1] ? 2 : 0);
    if (key != hint_key) { draw_hints(key); return; }
    box_frame();
}

static void frame(void) {
    Canvas c;
    tick++;
    toast_frame(T_TOAST, 0, ink, 6);
    c = cv(16, 2);
    if (head_ok) spr_canvas(&c, 14, 6, T_HEAD, SPR_PRIO);
    {
        u8 i;
        for (i = 0; i < tl_done; i++) {
            c = cv(22, i < 2 ? 5 : 4);
            spr_canvas(&c, 16, 40 + i * (tl_big ? 38 : 27), tl_tile[i], SPR_PRIO);
        }
    }
    if (title_ok) spr_add(17, 126, 2, 1, SPR_PRIO | T_BAR);
    fav_fx_frame(20, 140, 0);
    if (info_ok) {
        c = cv(22, 4);
        spr_canvas(&c, 17, 134, T_INFO, SPR_PRIO);
    }
    if (dots_ok && count) {
        s16 i, first, n = count < 9 ? count : 9;
        c = cv(2, 2);
        first = (s16) cursor - n / 2;
        if (first < 0) first = 0;
        if (first + n > (s16) count) first = count - n;
        for (i = 0; i < n; i++)
            spr_canvas(&c, 14 + i * 12, 166, first + i == (s16) cursor ? T_DOTS : T_DOTS + 4, SPR_PRIO);
    }
    if (hint_key != 0xFF) {
        c = cv(24, 2);
        spr_canvas_w(&c, 14, 184, T_HINT, SPR_PRIO, hint_w);
    }
    ui_ready = (dots_ok ? 1 : 0) | (title_ok ? 2 : 0);
}

const Theme th_shapes = {"Shapes", 1, init, refresh, rest, frame, work};
