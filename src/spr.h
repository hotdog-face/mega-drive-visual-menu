/* Sprite table kept in RAM and written to VRAM once per frame (spr_commit). */
#ifndef SPR_H
#define SPR_H

#include "sys.h"
#include "text.h"

#define SPR_MAX 80
#define SPR_PAL(n)  ((n) << 13)
#define SPR_PRIO    0x8000

void spr_reset(void);                       /* drop all sprites (call before re-adding a frame's set) */
void spr_add(s16 x, s16 y, u8 wt, u8 ht, u16 attr);   /* attr = prio|pal|tile */
/* Puts a whole canvas (uploaded at tile `tile`) at x, y. */
void spr_canvas(const Canvas *c, s16 x, s16 y, u16 tile, u16 attr);
/* Same, but only the 32-pixel columns that cover the first wpx pixels (saves
 * the 320-pixels-per-line sprite budget). */
void spr_canvas_w(const Canvas *c, s16 x, s16 y, u16 tile, u16 attr, u16 wpx);
u16 spr_count(void);
void spr_commit(void);                      /* in vblank */

#endif
