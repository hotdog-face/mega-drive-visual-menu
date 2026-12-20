/* Sticker theme (after Golden Wolf): black ground with a magenta halftone
 * sweep, the box and a gameplay shot as tilted die-cut stickers, a lime star
 * slapped across the corner, and caption blocks (white button + coloured
 * label) for the details. A new game's stickers "slap" on: they arrive at
 * full white and settle into their colours.
 *
 * Planes: B = halftone (palette 3); A = STKB (palette 1) + STKS (palette 2),
 * both sparse maps. Sprites: all type, the star. No shadow mode. */
#include "ui.h"
#include "vdp.h"
#include "theme_common.h"
#include "theme_gfx.h"
#include "pad.h"

#define T_HT        16          /* halftone tiles */
#define T_STKB      32          /* up to 420 */
#define T_STKS      460         /* up to 420 */
#define STK_MAX     420
#define T_HEAD      900         /* 24 x 2 */
#define T_CAP1      950         /* 22 x 2: developer / year */
#define T_CAP2      1000        /* 22 x 3: title */
#define T_LINE      1070        /* 20 x 2: genre, players, rating */
#define T_HINT      1110        /* 24 x 2 */
#define T_STAR      1664        /* 5 x 5 */
#define T_TOAST     1690        /* 20 x 2 */
#define T_FAVFX     1730        /* 46: favorite star animation */
#define T_POS       1778        /* 6 x 2: the position, 3/40 */
#define T_SPARE     1160        /* 376 (to 1535): a third sticker slot */

#define HOT         RGB(7, 1, 4)
#define LABEL       RGB(4, 5, 6)

static u8 pos_ok;
static s16 head_x;
static u8 head_ok, cap_ok, line_ok, hint_key, part;
static u16 hint_w, cap1_w, cap2_w;
static enum { S_IDLE, S_FADE, S_BOX, S_BOX2, S_SNAP, S_SHOW } stk;
static u8 box_slot, snap_slot, load_slot;   /* tile slots in use; 0xFF = none shown */

static const Ramp on_label = {0, 10, 4, 5};

static void init(void) {
    flash_x = 136;                                /* letter-jump badge: above the list */
    flash_y = 88;
    u16 i, x, y;
    Canvas c = cv(5, 5);
    vdp_display(0);
    *(vu16 *) 0xC00004 = 0x8C81;                 /* H40, no shadow */
    *(vu16 *) 0xC00004 = 0x8700;
    for (i = 0; i < 64; i++) pal_now(i, 0);
    for (i = 0; i < 16; i++) pal_now(i, ui_pal[i]);
    pal_now(9, LABEL);
    pal_now(10, RGB(2, 2, 3));
    pal_now(11, HOT);
    pal_now(48 + 1, HOT);
    pal_commit();
    vdp_write_vram(T_HT * 32, sticker_bg_tiles, sticker_bg_ntiles * 32);
    plane_fill(VRAM_PLANE_A, 0, 0, 64, 32, 0);
    for (y = 0; y < 28; y++) {
        for (x = 0; x < 40; x++) {
            u16 m = sticker_bg_map[y * 40 + x];
            vdp_fill_plane(VRAM_PLANE_B, x, y, 1, 1, m ? (3 << 13) | (T_HT + m - 1) : 0);
        }
    }
    canvas_clear(&c, 0);
    star_fill(&c, 21, 21, 17, 5);
    star_fill(&c, 19, 19, 15, 6);
    canvas_upload(&c, T_STAR);
    head_ok = pos_ok = cap_ok = line_ok = 0;
    hint_key = 0xFF;
    stk = S_IDLE;
    box_slot = snap_slot = 0xFF;
    part = 0;
    fav_fx_init(T_FAVFX, 6);
    vdp_display(1);
}

static void refresh(u8 what) {
    if (what == R_FAV) { line_ok = 0; return; }
    if (what & R_DIR) head_ok = 0;
    pos_ok = 0;
    cap_ok = line_ok = 0;
    if (stk == S_FADE || stk == S_BOX || stk == S_BOX2 || stk == S_SNAP) {     /* the stickers on screen stay until the next are in */
        vma_close();
        stk = S_IDLE;
    }
}

static void rest(void) {
    cap_ok &= ~2;               /* details just arrived */
    line_ok = 0;
    stk = S_FADE;
}

/* ------------------------------------------------------------------ text */

static void num(u8 *out, u16 v) {
    u8 t[6];
    u16 n = 0, i;
    do { t[n++] = '0' + v % 10; v /= 10; } while (v);
    for (i = 0; i < n; i++) out[i] = t[n - 1 - i];
    out[n] = 0;
}

/* The head is two canvases: the folder name (only when the folder changes) and
 * the position, which is all a move redraws. */
static void draw_head(void) {
    Canvas c = cv(24, 2);
    u8 name[NAME_MAX + 1];
    canvas_clear(&c, 0);
    str_copy(name, folder_name(), sizeof (name));
    upper(name);
    head_x = text_draw_fit(&c, &f_heavyxs, 0, 3, name, NAME_MAX, white, 140);
    canvas_upload(&c, T_HEAD);
    head_ok = 1;
}

static void draw_pos(void) {
    Canvas c = cv(6, 2);
    u8 pos[16];
    canvas_clear(&c, 0);
    if (count) {
        num(pos, cursor + 1);
        str_append(pos, (const u8 *) "/", sizeof (pos));
        num(pos + str_len(pos), count);
        text_draw(&c, &f_small, 0, 2, pos, 12, dim, 48);
    }
    canvas_upload(&c, T_POS);
    pos_ok = 1;
}

/* A caption: white disc with an icon, then a coloured block with black type. */
static u16 caption(Canvas *c, u8 icon, u8 block, const Ramp ramp, const Font *f, const u8 *s, u16 maxw) {
    u16 w;
    canvas_clear(c, 0);
    disc(c, 7, 8, 7, 1);
    if (icon == '+') {
        canvas_rect(c, 4, 7, 7, 3, 5);
        canvas_rect(c, 6, 5, 3, 7, 5);
    } else {
        canvas_rect(c, 3, 7, 6, 3, 5);
        chevron(c, 7, 4, 5);
    }
    w = text_width(f, s, NAME_MAX) + 10;
    if (w > maxw) w = maxw;
    canvas_rect(c, 18, 0, w, c->ht * 8 - (c->ht > 2 ? 6 : 0), block);
    text_draw_fit(c, f, 22, f == &f_heavy ? 2 : 3, s, NAME_MAX, ramp, 18 + w - 4);
    return 18 + w;
}

/* Two captions, one per work call: the title (bit 1 of cap_ok) first, then the
 * developer / year line (bit 2), which only changes when the details arrive. */
static void draw_caps(void) {
    Canvas c;
    u8 s[NAME_MAX + 1];
    if (!(cap_ok & 1)) {
        c = cv(22, 3);
        if (count) clean_name(&cur, s, sizeof (s));
        else str_copy(s, (const u8 *) "EMPTY FOLDER", sizeof (s));
        upper(s);
        cap2_w = caption(&c, '>', 9, on_label, &f_heavy, s, 150);
        canvas_upload(&c, T_CAP2);
        cap_ok |= 1;
        return;
    }
    c = cv(22, 2);
    s[0] = 0;
    if (count && cur.is_dir) str_copy(s, (const u8 *) (cur.kind == LIST_JUKE ? "MUSIC PLAYER" : "FOLDER"), sizeof (s));
    else if (meta_ok) {
        str_copy(s, meta.dev, 40);
        if (meta.year) {
            str_append(s, (const u8 *) "  ", sizeof (s));
            num(s + str_len(s), meta.year);
        }
    }
    upper(s);
    if (s[0]) cap1_w = caption(&c, '+', 6, ink, &f_heavys, s, 150);
    else { canvas_clear(&c, 0); cap1_w = 0; }
    canvas_upload(&c, T_CAP1);
    cap_ok |= 2;
}

static void draw_line(void) {
    Canvas c = cv(20, 2);
    u8 s[64];
    u16 i;
    s16 x;
    canvas_clear(&c, 0);
    if (meta_ok && !cur.is_dir) {
        for (i = 0; meta.genre[i] && meta.genre[i] != ',' && i < 30; i++) s[i] = meta.genre[i];
        s[i] = 0;
        if (meta.players) {
            str_append(s, (const u8 *) (i ? "  /  " : ""), sizeof (s));
            num(s + str_len(s), 1);
            if (meta.players > 1) {
                str_append(s, (const u8 *) "-", sizeof (s));
                num(s + str_len(s), meta.players);
                str_append(s, (const u8 *) " players", sizeof (s));
            } else {
                str_append(s, (const u8 *) " player", sizeof (s));
            }
        }
        if (cur_fav) star(&c, 0, 4, 6);            /* in Favorites */
        x = text_draw_fit(&c, &f_demi, cur_fav ? 10 : 0, 2, s, 63, light, meta.rating ? 120 : 158);
        if (meta.rating) {
            u8 r[4] = {'0' + meta.rating / 10, '.', '0' + meta.rating % 10, 0};
            star(&c, x + 6, 4, 6);
            text_draw(&c, &f_demi, x + 15, 2, r, 4, light, 160);
        }
    }
    canvas_upload(&c, T_LINE);
    line_ok = 1;
}

static void draw_hints(u8 key) {
    Canvas c = cv(24, 2);
    s16 x = 0;
    canvas_clear(&c, 0);
    x = hint(&c, x, 'A', 6, key & 1 ? "OPEN" : "PLAY");
    if (key & 2) x = hint(&c, x + 6, 'B', 2, "BACK");
    x = hint_start(&c, x + 6, "OPTIONS");
    canvas_upload(&c, T_HINT);
    hint_w = x;
    hint_key = key;
}

/* ------------------------------------------------------------------ stickers */

/* Three tile slots for two stickers: the next sticker loads into the free one
 * while the old one stays up, then swaps in one blank (with the white slap),
 * and the slot it leaves is free for the next. */
static const u16 slot_tile[3] = {T_STKB, T_STKS, T_SPARE};

static u8 free_slot(void) {
    u8 i;
    for (i = 0; i < 3; i++) if (i != box_slot && i != snap_slot) return i;
    return 0;
}

static void box_swap(void) {
    u16 i;
    plane_fill(VRAM_PLANE_A, 0, 0, 20, 28, 0);
    if (load_slot != 0xFF) {
        plane_put(VRAM_PLANE_A, 1, 3, (1 << 13) + slot_tile[load_slot], 0, 0);
        for (i = 1; i < 16; i++) pal_now(16 + i, RGB(7, 7, 7));     /* slap: white, then settle */
        pal_block_to(16, vma.pal, 16);
    }
    box_slot = load_slot;
}

static void snap_swap(void) {
    u16 i;
    plane_fill(VRAM_PLANE_A, 20, 0, 20, 17, 0);
    if (load_slot != 0xFF) {
        plane_put(VRAM_PLANE_A, 20, 1, (2 << 13) + slot_tile[load_slot], 0, 0);
        for (i = 1; i < 16; i++) pal_now(32 + i, RGB(7, 7, 7));
        pal_block_to(32, vma.pal, 16);
        part |= 2;
    } else {
        part &= ~2;
    }
    snap_slot = load_slot;
}

static void stk_frame(void) {
    switch (stk) {
    case S_FADE:                            /* (no fade any more: start loading) */
        stk = S_IDLE;
        if (!count) {
            plane_fill(VRAM_PLANE_A, 0, 0, 40, 28, 0);
            box_slot = snap_slot = 0xFF;
            part = 0;
            return;
        }
        if (vma_open("STKB") || vma.w > 19 || vma.h > 25 || vma.ntiles > 376) {
            vma_close();
            load_slot = 0xFF;               /* no box: clear its side */
            box_swap();
            stk = S_BOX2;
            return;
        }
        load_slot = free_slot();
        stk = S_BOX;
        return;
    case S_BOX:
        if (!vma_step(slot_tile[load_slot], 376)) return;
        if (!vma_complete(376)) { stk = S_SHOW; return; }       /* closed mid-load: keep what is shown */
        vblank_once = box_swap;
        stk = S_BOX2;
        return;
    case S_BOX2:                            /* (a frame later: the swap has happened) */
        if (vblank_once) return;
        if (vma_open("STKS") || vma.w > 20 || vma.h > 16 || vma.ntiles > 376) {
            vma_close();
            load_slot = 0xFF;
            snap_swap();
            stk = S_SHOW;
            return;
        }
        load_slot = free_slot();
        stk = S_SNAP;
        return;
    case S_SNAP:
        if (!vma_step(slot_tile[load_slot], 376)) return;
        if (!vma_complete(376)) { stk = S_SHOW; return; }
        vblank_once = snap_swap;
        stk = S_SHOW;
        return;
    default:
        return;
    }
}

/* After the frame is out: one text render (title caption first), else the
 * stickers load in the rest of the frame. While a direction is held only the
 * position counter is drawn. */
static void work(void) {
    u8 key, held = (pad_held() & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT)) != 0;
    if (!pos_ok) { draw_pos(); return; }
    if (!head_ok) { draw_head(); return; }
    if (held) return;
    if (cap_ok != 3) { draw_caps(); return; }
    if (!line_ok) { draw_line(); return; }
    key = (count && cur.is_dir ? 1 : 0) | (path[1] ? 2 : 0);
    if (key != hint_key) { draw_hints(key); return; }
    stk_frame();
}

static void frame(void) {
    Canvas c;
    static u8 t;
    t++;
    toast_frame(T_TOAST, 0, ink, 6);
    c = cv(24, 2);
    if (head_ok) {
        spr_canvas_w(&c, 14, 4, T_HEAD, SPR_PRIO, head_x + 2);
        c = cv(6, 2);
        if (pos_ok) spr_canvas(&c, 14 + head_x + 8, 4, T_POS, SPR_PRIO);
    }
    if (part & 2) {
        c = cv(5, 5);
        spr_canvas(&c, 148, 90 + ((t >> 5) & 1), T_STAR, SPR_PRIO);
    }
    if (cap_ok & 2) {
        c = cv(22, 2);
        if (cap1_w) spr_canvas_w(&c, 150, 138, T_CAP1, SPR_PRIO, cap1_w);
    }
    if (cap_ok & 1) {
        c = cv(22, 3);
        spr_canvas_w(&c, 150, 158, T_CAP2, SPR_PRIO, cap2_w);
    }
    fav_fx_frame(173, 189, 0);
    if (line_ok) {
        c = cv(20, 2);
        spr_canvas(&c, 170, 182, T_LINE, SPR_PRIO);
    }
    if (hint_key != 0xFF) {
        c = cv(24, 2);
        spr_canvas_w(&c, 314 - hint_w, 204, T_HINT, SPR_PRIO, hint_w);
    }
    ui_ready = (pos_ok ? 1 : 0) | (cap_ok & 1 ? 2 : 0);
}

const Theme th_sticker = {"Sticker", 1, init, refresh, rest, frame, work};
