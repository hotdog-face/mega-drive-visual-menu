/* Drawing bits the themes share: the UI palette (palette 0), colour ramps for
 * text_draw, and small vector-ish icons drawn into canvases. */
#ifndef THEME_COMMON_H
#define THEME_COMMON_H
#include "ui.h"

/* P0: 1 white, 2 light, 3 mid, 4 dark, 5 black, 6 lime, 7 lime mid, 8 lime dark */
extern const u16 ui_pal[16];
extern const Ramp white, light, dim, ink, lime;

Canvas cv(u8 wt, u8 ht);                                    /* canvas over scratch[] */
void chevron(Canvas *c, s16 x, s16 y, u8 col);              /* 6 x 9 ">" */
void star(Canvas *c, s16 x, s16 y, u8 col);                 /* 7 x 7 */
void disc(Canvas *c, s16 cx, s16 cy, s16 r, u8 col);        /* filled circle */
/* A controller hint: a round button with its letter, then a label. Returns the x after it. */
s16 hint(Canvas *c, s16 x, u8 letter, u8 col, const char *label);
s16 hint_start(Canvas *c, s16 x, const char *label);        /* pill-shaped START button */
void star_fill(Canvas *c, s16 cx, s16 cy, s16 r, u8 col);  /* filled 5-point star */
void canvas_drop_shadow(Canvas *c, u8 col);                  /* 1 px down-right */
/* The favorite star's pop (on) or drop (off) animation, 46 tiles at `tile`. */
void fav_fx_init(u16 tile, u8 col);
void fav_fx_start(u8 on);
void fav_fx_frame(s16 cx, s16 cy, u8 pal);  /* call in the theme's frame, at the star's centre */
#endif
