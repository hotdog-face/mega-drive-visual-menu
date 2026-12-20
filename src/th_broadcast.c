/* Broadcast theme (default): the highlighted game's gameplay shot fills the
 * screen; the list sits on a dark glass rail on the left (shadow/highlight
 * mode plus a 1-pixel checker that a CRT blends into smooth dimming); the
 * selected row is a lime label that glides between rows; a poster title and
 * the game's details slide up in the bottom band once the cursor rests.
 *
 * Planes: B = hero picture (high priority right of the rail, so only the rail
 * and band are shadowed); A = checker over rail and band (low priority).
 * Sprites: all type, the lime label, hints, the toast.
 *
 * Sprite budget: at most 320 sprite pixels per scanline. The label (128 px)
 * carries its own text, and list rows only use sprites as wide as their text,
 * so a line never holds more than the label plus one row. */
#include "ui.h"
#include "vdp.h"
#include "theme_common.h"
#include "pad.h"

#define RAIL        18          /* tiles */
#define BAND        23          /* first band row */
#define TOP         2           /* glass strip at the top: crumb and hints */
#define ROW_Y0      24
#define ROW_H       15
#define NSLOT       12

#define T_CHECK     1
#define T_HERO      16
#define HERO_MAX    900
#define T_ROWS      916         /* NSLOT x 32 */
#define T_SEL       1300        /* 32: the lime label */
#define T_TITLE     1408        /* 26 x 4 */
#define T_TOAST     1664        /* 20 x 2 */
#define T_CRUMB     1704        /* 16 x 2 */
#define T_FAVFX     1340        /* 46: favorite star animation */
#define T_BAR       1388        /* 8: solid lime, the instant highlight (4 x 2 sprites) */
#define T_META      1736        /* 2 x (12 x 2) */
#define T_HINT      1920        /* 32 x 2 (all 64 free tiles at 1920): "A PLAY  B BACK  START OPTIONS" */

static u16 slot_key[NSLOT];     /* entry index + 1; 0 = empty */
static u8 slot_w[NSLOT];        /* pixels of sprite each row needs */
static u16 sel_key;             /* entry the label shows, + 1 */
static s16 bar_y, bar_to;
static u8 crumb_ok, title_ok, meta_lines, meta_pending;
static u8 hint_key;             /* what the hints were drawn for */
static u16 hint_w;
static enum { H_IDLE, H_FADE, H_LOAD, H_SHOW } hero;
static u16 shown_off, shown_n, new_off, new_n;
static u8 shown_box, hard;
static u8 hero_box;             /* fallback: box art instead of a full-screen shot */

/* the picture is high priority (no shadow) in the clear window: columns >= RAIL, rows TOP to BAND - 1 (hero_swap) */

static void init(void) {
    flash_x = 208;                                /* letter-jump badge: in the clear window, right of the list */
    flash_y = 80;
    u16 i;
#ifndef BC_NOSH
#define BC_NOSH 0
#endif
#ifndef BC_DIM
#define BC_DIM 3                                 /* 12-19: shadow only + text drop shadow; art bakes the panel darkness */
#endif
#if BC_DIM == 1 || BC_DIM == 3                   /* shadow only: no pattern (3: + text shadow) */
    static const u32 check[8] = {0, 0, 0, 0, 0, 0, 0, 0};
#elif BC_DIM == 2                                /* every other line: reads as scanlines */
    static const u32 check[8] = {0x55555555, 0, 0x55555555, 0, 0x55555555, 0, 0x55555555, 0};
#else                                            /* 1-pixel checker */
    static const u32 check[8] = {0x50505050, 0x05050505, 0x50505050, 0x05050505,
                                 0x50505050, 0x05050505, 0x50505050, 0x05050505};
#endif
    vdp_display(0);
    *(vu16 *) 0xC00004 = BC_NOSH ? 0x8C81 : 0x8C89;  /* H40 + shadow/highlight */
    *(vu16 *) 0xC00004 = 0x8700;                 /* backdrop: colour 0 (black) */
    for (i = 0; i < 64; i++) pal_now(i, 0);
    for (i = 0; i < 16; i++) pal_now(i, ui_pal[i]);
    pal_commit();
    vdp_write_vram(T_CHECK * 32, check, 32);
    plane_fill(VRAM_PLANE_B, 0, 0, 64, 32, 0);
    plane_fill(VRAM_PLANE_A, 0, 0, 64, 32, 0);
    plane_fill(VRAM_PLANE_A, 0, 0, RAIL, 28, T_CHECK);
    plane_fill(VRAM_PLANE_A, RAIL, BAND, 40 - RAIL, 28 - BAND, T_CHECK);
    plane_fill(VRAM_PLANE_A, RAIL, 0, 40 - RAIL, TOP, T_CHECK);
    for (i = 0; i < NSLOT; i++) slot_key[i] = 0;
    sel_key = 0;
    crumb_ok = title_ok = 0;
    meta_lines = 0;
    hint_key = 0xFF;
    hero = H_IDLE;
    shown_n = 0;
    bar_y = -1;
    fav_fx_init(T_FAVFX, 5);                     /* black, on the lime label */
    memset(scratch, 0x66, 8 * 32);
    vdp_write_vram(T_BAR * 32, scratch, 8 * 32);
    vdp_display(1);
}

static void refresh(u8 what) {
    u8 i;
    if (what == R_FAV) {            /* the label's star, and the row's when it is shown unselected */
        sel_key = 0;
        slot_key[cursor % NSLOT] = 0;
        return;
    }
    if (what & R_DIR) {
        crumb_ok = 0;
        for (i = 0; i < NSLOT; i++) slot_key[i] = 0;
        sel_key = 0;            /* same row number, different entry */
    }
    title_ok = 0;
    meta_lines = 0;
    meta_pending = 0;
    bar_y = bar_to = ROW_Y0 + (cursor - top) * ROW_H - 2;    /* the highlight jumps: no glide */
    if (hero == H_LOAD || hero == H_FADE) {      /* moved on: drop the load, the picture on screen stays */
        vma_close();
        hero = H_IDLE;
    }
    if (what & R_FAV) meta_pending = 1;          /* same game, its details still loaded */
}

static void rest(void) {
    meta_pending = 1;
    hero = H_FADE;                               /* (no fade: open the next picture) */
}

/* ------------------------------------------------------------------ drawing */

/* Returns the x after the text; a favorite gets a star after its name. */
static s16 row_text(Canvas *c, const Entry *e, const u8 *ramp, const Font *f, u8 chev, u8 fav, u8 star_col) {
    u8 name[NAME_MAX + 1];
    s16 x;
    clean_name(e, name, sizeof (name));
    x = text_draw_fit(c, f, 6, 2, name, NAME_MAX, ramp, e->is_dir ? 110 : fav ? 110 : 122);
    if (e->is_dir) chevron(c, x + 4, 4, chev);
    if (fav) star(c, x + 4, 4, star_col);
    return x;
}

static void draw_row(u16 idx) {
    Canvas c = cv(16, 2);
    const Entry *e = &rows[idx - top];
    u8 name[NAME_MAX + 1];
    u16 w;
    u8 fav = entry_is_fav(e);
    canvas_clear(&c, 0);
    row_text(&c, e, e->is_dir ? white : light, &f_list, 3, fav, 6);
#if BC_DIM == 3
    canvas_drop_shadow(&c, 5);                   /* black: holds the text up on the lighter rail */
#endif
    clean_name(e, name, sizeof (name));
    w = text_width(&f_list, name, NAME_MAX) + (e->is_dir || fav ? 20 : 8);
    canvas_upload(&c, T_ROWS + (idx % NSLOT) * 32);
    slot_key[idx % NSLOT] = idx + 1;
    slot_w[idx % NSLOT] = w > 128 ? 128 : w;
}

static s16 star_x;              /* the label's star centre, from the label's left */

static void draw_label(void) {
    Canvas c = cv(16, 2);
    canvas_clear(&c, 6);
    star_x = row_text(&c, &cur, ink, &f_listb, 5, cur_fav, 5) + 7;
    canvas_upload(&c, T_SEL);
    sel_key = cursor + 1;
}

static void draw_crumb(void) {
    Canvas c = cv(16, 2);
    u8 name[NAME_MAX + 1];
    s16 x;
    canvas_clear(&c, 0);
    x = text_draw(&c, &f_small, 0, 3, (const u8 *) "LIBRARY", 8, dim, 128);
    if (!(path[0] == '/' && path[1] == 0)) {
        str_copy(name, folder_name(), sizeof (name));
        upper(name);
        chevron(&c, x + 4, 4, 3);
        text_draw_fit(&c, &f_smallb, x + 14, 2, name, NAME_MAX, white, 126);
    }
    canvas_upload(&c, T_CRUMB);
    crumb_ok = 1;
}

static void draw_title(void) {
    Canvas c = cv(26, 4);
    u8 name[NAME_MAX + 1];
    canvas_clear(&c, 0);
    if (count) {
        clean_name(&cur, name, sizeof (name));
        upper(name);
        if (text_width(&f_title, name, NAME_MAX) <= 206) {
            text_draw(&c, &f_title, 0, 2, name, NAME_MAX, white, 208);
        } else {
            /* long names: the bold list face, on two lines if needed */
            u16 n = str_len(name), cut = n;
            while (cut > 0 && text_width(&f_listb, name, cut) > 206) cut--;
            if (cut < n) {
                u16 sp = cut;
                while (sp > 0 && name[sp] != ' ') sp--;
                if (sp) cut = sp;
            }
            text_draw(&c, &f_listb, 0, 2, name, cut, white, 208);
            if (cut < n) text_draw_fit(&c, &f_listb, 0, 16, name + cut + (name[cut] == ' '), NAME_MAX, white, 206);
        }
    } else {
        text_draw(&c, &f_title, 0, 2, (const u8 *) "EMPTY FOLDER", 20, dim, 208);
    }
    canvas_upload(&c, T_TITLE);
    title_ok = 1;
}

static void draw_meta(void) {
    Canvas c = cv(12, 2);
    u8 line[48];
    s16 x, fx;
    u16 i;
    /* line 1: DEVELOPER  YEAR (lime) */
    canvas_clear(&c, 0);
    line[0] = 0;
    if (cur.is_dir) {
        str_copy(line, (const u8 *) (cur.kind == LIST_JUKE ? "MUSIC FROM THE CARD" : "FOLDER"), sizeof (line));
    } else if (meta_ok) {
        str_copy(line, meta.dev, sizeof (line));
        upper(line);
    }
    fx = 0;
    x = text_draw_fit(&c, &f_smallb, fx, 2, line, 40, lime, meta_ok && meta.year ? 62 : 94);
    if (meta_ok && meta.year) {
        u8 y[6];
        y[0] = ' ';
        y[1] = '0' + meta.year / 1000;
        y[2] = '0' + meta.year / 100 % 10;
        y[3] = '0' + meta.year / 10 % 10;
        y[4] = '0' + meta.year % 10;
        y[5] = 0;
        text_draw(&c, &f_smallb, line[0] ? x + 2 : fx, 2, line[0] ? y : y + 1, 6, lime, 96);
    }
    canvas_upload(&c, T_META);
    /* line 2: players, rating, first genre (grey) */
    canvas_clear(&c, 0);
    if (meta_ok) {
        x = 0;
        if (meta.players) {
            u8 p[6] = {'1', 'P', 0};
            if (meta.players > 1) { p[1] = '-'; p[2] = '0' + (meta.players > 9 ? 9 : meta.players); p[3] = 'P'; p[4] = 0; }
            x = text_draw(&c, &f_small, x, 2, p, 6, light, 96) + 6;
        }
        if (meta.rating) {
            u8 r[4];
            star(&c, x, 4, 1);
            r[0] = '0' + meta.rating / 10;
            r[1] = '.';
            r[2] = '0' + meta.rating % 10;
            r[3] = 0;
            x = text_draw(&c, &f_small, x + 9, 2, r, 4, light, 96) + 6;
        }
        for (i = 0; meta.genre[i] && meta.genre[i] != ','; i++) ;
        if (i) text_draw_fit(&c, &f_small, x, 2, meta.genre, i, dim, 94);
    }
    canvas_upload(&c, T_META + 24);
    meta_lines = 2;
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

/* ------------------------------------------------------------------ hero */

/* The hero tiles are a ring of HERO_MAX. The next picture loads right after the
 * one on screen and wraps around, so it only reaches the old picture's tiles at
 * the end of its load: until then the old picture stays up untouched. If it has
 * to overwrite them, the screen goes black for just that last part (a frame or
 * two, loaded flat out). Then map and colours change in one blank. */

/* Colours first, while the blank lasts, then the map top to bottom: the map
 * takes longer than the blank, but it stays ahead of the beam, so no frame shows
 * the new picture in the old colours (it did for 2-3 frames when the map went first). */
static s16 hero_x, hero_y;                   /* where the baked map goes */
static void hero_swap(void) {
    u16 i;
    if (hero_box) for (i = 0; i < 48; i++) pal_now(16 + i, vma.pal[i]);
    else for (i = 0; i < 32; i++) pal_now(32 + i, vma.pal[i]);
    pal_commit();
    if (hero_box || shown_box) plane_fill(VRAM_PLANE_B, 0, 0, 40, 28, 0);
    plane_copy(VRAM_PLANE_B, hero_x, hero_y, vma.map, vma.w, vma.h);   /* baked in H_LOAD */
    shown_off = new_off;
    shown_n = new_n;
    shown_box = hero_box;
}

/* Loads pieces into the ring while the frame has time; 1 when the picture is all in. */
static u8 hero_slice(void) {
    u16 n, at, stop = new_n;
    /* never past the picture still on screen: H_LOAD blacks it out first (hard) */
    if (!hard && shown_n && stop > HERO_MAX - shown_n) stop = HERO_MAX - shown_n;
    do {
        if (!vma_map_step()) {
            if (!vma.open) return 1;
            continue;
        }
        if (vma.sent >= new_n) return 1;
        if (vma.sent >= stop) return 0;
        at = new_off + vma.sent;
        if (at >= HERO_MAX) at -= HERO_MAX;
        n = vma_read(stop - vma.sent);
        if (!n) return 1;
        if (at + n <= HERO_MAX) {
            vdp_write_vram((T_HERO + at) * 32, scratch, n * 32);
        } else {
            u16 a = HERO_MAX - at;
            vdp_write_vram((T_HERO + at) * 32, scratch, a * 32);
            vdp_write_vram(T_HERO * 32, scratch + a * 32, (n - a) * 32);
        }
        if (vma.sent >= new_n) return 1;
    } while (load_time());
    return 0;
}

static void hero_frame(void) {
    u16 i, next;
    switch (hero) {
    case H_FADE:
        hero = H_IDLE;
        hero_box = 0;
        if (!count || vma_open("FULL")) {
            hero_box = 1;
            if (!count || vma_open("BOX")) {
                if (!shown_n) plane_fill(VRAM_PLANE_B, 0, 0, 40, 28, 0);
                return;                     /* no picture: the one on screen stays up */
            }
        }
        new_n = vma.ntiles < HERO_MAX ? vma.ntiles : HERO_MAX;
        new_off = shown_off + shown_n;
        if (new_off >= HERO_MAX) new_off -= HERO_MAX;
        hard = 0;
        hero = H_LOAD;
        return;
    case H_LOAD:
        next = new_n - vma.sent;
        if (next > 16) next = 16;
        if (!hard && shown_n && vma.sent + next > HERO_MAX - shown_n) {
            /* the next slice reaches the picture on screen: black it, finish at once */
            hard = 1;
            for (i = 16; i < 64; i++) pal_now(i, 0);
            shown_n = 0;
            vblank_once = 0;
            return;                         /* let the black go out first */
        }
        if (hard) {
            while (!hero_slice()) ;
        } else if (!hero_slice()) {
            return;
        }
        if (vma.sent < new_n) {
            /* the reader was closed mid-load (cursor moved, Settings, screensaver):
             * keep what is on screen; after a hard start that is black, so load again */
            hero = hard ? H_FADE : H_IDLE;
            return;
        }
        if (hero_box) {
            hero_x = RAIL + (40 - RAIL - vma.w) / 2;
            hero_y = (BAND - vma.h) / 2;
        } else hero_x = hero_y = 0;
        ring_bake(hero_x, hero_y, (hero_box ? 1 : 2) << 13, T_HERO, HERO_MAX, new_off, RAIL, TOP, BAND);
        vblank_once = hero_swap;
        hero = H_SHOW;
        return;
    default:
        return;
    }
}

/* After the frame is out (main.c): one text render (each costs 1-4 frames of
 * 68000 time), or else picture loading in the rest of the frame. The highlight
 * never waits for a render: a plain lime bar jumps to the row at once, under
 * the row's own text, until the dark label is drawn. While a direction is
 * held only the list rows are drawn, so scrolling stays fast. */
static void work(void) {
    u16 i;
    u8 key, held = (pad_held() & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT)) != 0;
    if (count && !held && !title_ok) { draw_title(); return; }
    if (count && sel_key != cursor + 1) { draw_label(); return; }   /* also while held: no white-then-black flash */
    if (count) {
        for (i = top; i < top + view_rows && i < count; i++) {
            if (slot_key[i % NSLOT] != i + 1) { draw_row(i); return; }
        }
    }
    if (held) return;
    if (!crumb_ok) { draw_crumb(); return; }
    if (!title_ok) { draw_title(); return; }
    if (meta_pending) { draw_meta(); meta_pending = 0; return; }
    key = (count && cur.is_dir ? 1 : 0) | (path[1] ? 2 : 0);
    if (key != hint_key) { draw_hints(key); return; }
    hero_frame();
}

static void frame(void) {
    u16 i;
    Canvas c;

    toast_frame(T_TOAST, 0, ink, 6);
    c = cv(32, 2);
    if (hint_key != 0xFF) spr_canvas_w(&c, 314 - hint_w, 1, T_HINT, SPR_PRIO, hint_w);
    c = cv(16, 2);
    if (crumb_ok) spr_canvas(&c, 10, 1, T_CRUMB, SPR_PRIO);
    if (count) fav_fx_frame(8 + star_x, bar_y + 7, 0);  /* over the label */
    if (count && sel_key == cursor + 1) spr_canvas(&c, 8, bar_y, T_SEL, SPR_PRIO);
    for (i = top; i < top + view_rows && i < count; i++) {
        u16 s = i % NSLOT;
        if (slot_key[s] != i + 1 || (i == cursor && sel_key == cursor + 1)) continue;
        spr_canvas_w(&c, 8, ROW_Y0 + (i - top) * ROW_H - 2, T_ROWS + s * 32, SPR_PRIO, slot_w[s]);
    }
    if (count && sel_key != cursor + 1)          /* the instant highlight: 4 sprites of 32 x 16 */
        for (i = 0; i < 4; i++) spr_add(8 + i * 32, bar_y, 4, 2, SPR_PRIO | T_BAR);
    c = cv(26, 4);
    if (title_ok) spr_canvas(&c, 12, 184, T_TITLE, SPR_PRIO);
    if (meta_lines) {
        c = cv(12, 2);
        spr_canvas(&c, 222, 189, T_META, SPR_PRIO);
        spr_canvas(&c, 222, 204, T_META + 24, SPR_PRIO);
    }
    ui_ready = (count ? 1 : 0) | (title_ok ? 2 : 0);
}

static u8 loading(void) { return hero == H_FADE || hero == H_LOAD; }

const Theme th_broadcast = {"Broadcast", 10, init, refresh, rest, frame, work, loading};

