/* Shared state and helpers for the browser core (main.c) and the themes. */
#ifndef UI_H
#define UI_H

#include "sys.h"
#include "fs.h"
#include "text.h"
#include "spr.h"

#define ROWS_MAX    14
#define ART_DELAY   10      /* frames (~170 ms) the cursor must rest before details and pictures load */

/* ------------------------------------------------------------------ browser */
extern u8 path[PATH_MAX];
extern u16 count, cursor, top;
extern Entry rows[ROWS_MAX];        /* rows[i] = entry top + i */
extern Entry cur;                   /* entry under the cursor */
extern u16 view_rows;               /* rows the theme shows */

void clean_name(const Entry *e, u8 *out, u16 max);
void name_tags(const Entry *e, u8 *out, u16 max);
const u8 *folder_name(void);        /* last part of path, "Library" at the root */
void upper(u8 *s);

/* ------------------------------------------------------------------ details */
typedef struct {
    u16 year;
    u8 players, rating;             /* rating x10, 0 = unknown */
    u16 keys[3];                    /* key colours, Genesis format */
    u8 dev[32], genre[32];
} Meta;
extern Meta meta;
u8 meta_read(const u8 *file);
extern u8 meta_ok;                  /* meta is for `cur` */
extern u8 cur_fav;
u8 entry_is_fav(const Entry *e);    /* a game in Favorites */
extern void (*vblank_hook)(void);
extern void (*vblank_once)(void);   /* run once at the next blank, before the palette goes out */   /* a theme's VRAM writes for the blank (scroll tables) */                  /* `cur` is in Favorites */

/* ------------------------------------------------------------------ pictures
 * .vma files from /VMENU/<kind>/<h>/<CRC>.VMA, loaded a slice per frame so the
 * pad stays live: vma_open() reads header, palettes and map; vma_step() sends
 * the next slice of tiles to VRAM and returns 1 when the picture is in. */
typedef struct {
    u8 w, h, npal, sparse;
    u16 pal[48];
    u16 map[40 * 28];
    u16 ntiles, sent;
    u8 open;
} Vma;
extern Vma vma;
u8 vma_open(const char *kind);
u8 vma_open_path(const u8 *file);
u8 vma_step(u16 tile, u16 max_tiles);       /* pieces while the frame has time; 1 = done */
u8 vma_complete(u16 max_tiles);             /* after "done": 1 if every tile came in (not closed early) */
u8 vma_map_step(void);                      /* next piece of the map; 1 = map in */
u8 load_time(void);                         /* 1 while this frame has time for more loading */
void vma_close(void);
/* The next up to `max` (and 64) tiles into scratch[]; 0 at the end. For callers
 * that place tiles themselves (a ring of tiles, see plane_put_ring). */
u16 vma_read(u16 max);

/* Writes w x h map entries (from vma.map) to a plane, adding `add` (base tile
 * and palette) to each, ORing PRIO where prio(tx, ty) says so. Sparse maps keep
 * entry 0 as tile `blank`. */
void plane_put(u16 plane, s16 x, s16 y, u16 add, u16 blank, u8 (*prio)(s16 tx, s16 ty));
void plane_fill(u16 plane, u16 x, u16 y, u16 w, u16 h, u16 entry);
/* plane_put for a picture whose tile t is at first + (off + t) % size. */
void plane_put_ring(u16 plane, s16 x, s16 y, u16 pal, u16 first, u16 size, u16 off,
                    u8 (*prio)(s16 tx, s16 ty));
void ring_bake(s16 x, s16 y, u16 pal, u16 first, u16 size, u16 off, s16 pcol, s16 prow0, s16 prow1);
void plane_copy(u16 plane, s16 x, s16 y, const u16 *src, u16 w, u16 h);   /* entries from ring_bake, fast */

/* ------------------------------------------------------------------ palettes
 * 64 colours with a current and a target value; pal_step() moves every
 * channel one level toward its target (7 steps from black to full), which
 * gives fades and colour morphs for free. pal_commit() in vblank. */
void pal_now(u16 idx, u16 col);                 /* set current and target */
void pal_to(u16 idx, u16 col);                  /* set target only */
void pal_block_to(u16 first, const u16 *cols, u16 n);
void pal_black_to(u16 first, u16 n);
void pal_from_black(void);                       /* ease the whole screen up from black */
void pal_dip(void);
u8 pal_busy(void);
void pal_step(void);
void pal_commit(void);
#define RGB(r, g, b) (((b) << 9) | ((g) << 5) | ((r) << 1))

/* The chosen theme's colours for full-screen pages (loading, resume): main.c */
typedef struct {
    u16 bg, ink, fill, track;
    const Font *f;
} LoadStyle;
const LoadStyle *load_style(void);
u16 mix_rgb(u16 a, u16 b, u16 k);              /* k/4 of the way from a to b */

/* ------------------------------------------------------------------ toast
 * A short message at the top of the screen ("Saved: Landstalker"). */
void toast(const u8 *s);
void toast_frame(u16 tile, u8 pal, const u8 *ramp, u8 bg);
extern s16 flash_x, flash_y;                /* letter-jump badge position (set by each theme's init) */

/* ------------------------------------------------------------------ themes */
enum { R_DIR = 1, R_LIST = 2, R_SEL = 4, R_FAV = 8 };   /* R_FAV alone: only the favorite mark changed */
typedef struct {
    const char *name;
    u8 rows;
    void (*init)(void);             /* VDP set-up; screen may be blank */
    void (*refresh)(u8 what);       /* folder / rows / cursor changed */
    void (*rest)(void);             /* cursor rested: start loading pictures */
    void (*frame)(void);            /* every frame, after spr_reset(): add sprites (cheap: no drawing) */
    void (*work)(void);             /* after the frame is out: at most one text render, else load pictures */
    u8 (*loading)(void);            /* optional: 1 while the first picture is still coming in */
} Theme;
extern const Theme th_broadcast, th_shapes, th_sticker, th_blackbox;
extern const Theme *const themes[4];
extern u8 theme_idx;
extern u8 ui_ready;
#ifdef MEASURE
u32 m_t_start(void);
void m_t_end(u8 i, u32 t0);
#define M_T(i, x)   do { u32 _t = m_t_start(); x; m_t_end(i, _t); } while (0)
#else
#define M_T(i, x)   x
#endif                 /* set by themes: 1 highlight final, 2 title final (MEASURE) */

/* Scratch canvas memory shared by the themes (render, then upload at once). */
extern u8 scratch[8192];

/* ------------------------------------------------------------------ attract
 * Shown after the pad has been idle a while: the library's full-screen art,
 * one game after another. Returns on any button; the caller re-inits the theme. */
void attract(void);
void jukebox(void);
void pattern_screen(void);             /* pattern.c: calibration patterns (USB *w) */                  /* juke.c: the music player screen; caller re-inits the theme */
void frame_end(void);                /* wait for the blank, send sprites, palette, scroll */
extern u8 saver_idx;                 /* Settings: screensaver delay (0 = off) */
#endif
