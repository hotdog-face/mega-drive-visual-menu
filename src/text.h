/* Proportional antialiased text drawn into tile buffers (see tools/mkfonts.py).
 *
 * A Canvas is a block of wt x ht tiles laid out for sprites: it is cut into
 * pieces of up to 4x4 tiles (row-major), and inside a piece tiles run
 * column-major, as the VDP expects for a multi-tile sprite. spr_canvas() puts
 * a canvas on screen. */
#ifndef TEXT_H
#define TEXT_H

#include "sys.h"

typedef struct {
    u8 h, asc, first, last;
    const u8 *w;
    const s8 *x;
    const u8 *adv;
    const u16 *offs;
    const u8 *bits;
} Font;

extern const Font f_list, f_listb, f_small, f_smallb, f_title, f_hero, f_heavy, f_heavys, f_heavyxs,
        f_demi, f_med, f_medxs;

typedef struct {
    u8 *buf;            /* linear 4bpp, wt*4 bytes per line, ht*8 lines (= wt*ht*32 bytes) */
    u8 wt, ht;
} Canvas;

/* Colours for coverage levels 1..3 (index 0 unused). */
typedef u8 Ramp[4];

u16 text_width(const Font *f, const u8 *s, u16 n);
void canvas_clear(Canvas *c, u8 colour);
void canvas_rect(Canvas *c, s16 x, s16 y, s16 w, s16 h, u8 colour);
/* Draws up to n chars with the top of the font at y; returns the x after the
 * last char. Chars past max_x are not drawn (the text is cut there). */
s16 text_draw(Canvas *c, const Font *f, s16 x, s16 y, const u8 *s, u16 n, const u8 *ramp, s16 max_x);

/* Like text_draw, but ends with ... when the text would pass max_x. */
s16 text_draw_fit(Canvas *c, const Font *f, s16 x, s16 y, const u8 *s, u16 n, const u8 *ramp, s16 max_x);

/* Streams the canvas to VRAM at `tile`, in the order spr_canvas() expects. */
void canvas_upload(const Canvas *c, u16 tile);

#endif
