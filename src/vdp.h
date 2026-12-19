#ifndef VDP_H
#define VDP_H

#include "sys.h"

/* VRAM layout */
#define VRAM_PLANE_A    0xC000  /* text, 64x32 cells */
#define VRAM_PLANE_B    0xE000  /* art and panels, 64x32 cells */
#define VRAM_SPRITES    0xF800
#define VRAM_HSCROLL    0xFC00

/* Tile numbers */
#define TILE_SOLID      1       /* plain colour tiles: TILE_SOLID + colour index */
#define TILE_FONT       32      /* white text, tile = TILE_FONT - 32 + char */
#define FONT_SET        128     /* the font is stored 3 times, 128 tiles apart */
#define TILE_ART0       448     /* two art slots so the new picture loads off-screen */
#define TILE_ART1       800
#define ART_MAX_TILES   340

#define PLANE_W         64
#define SCREEN_W        40
#define SCREEN_H        28

#define PAL(n)          ((n) << 13)
#define PRIO            0x8000

/* Text colours (font copies) */
#define TXT_WHITE       0
#define TXT_DIM         1
#define TXT_ACCENT      2

void vdp_init(void);
void vdp_vsync(void);
void vdp_set_color(u16 index, u16 color);
void vdp_set_palette(u16 pal, const u16 *colors);
void vdp_write_vram(u16 addr, const void *src, u16 len);
void vdp_fill_plane(u16 plane, u16 x, u16 y, u16 w, u16 h, u16 entry);
void vdp_put_map(u16 plane, u16 x, u16 y, u16 w, u16 h, const u16 *map, u16 add);
void vdp_display(u8 on);
void vdp_reg(u8 reg, u8 val);          /* raw register write (the intro's shadow/highlight) */

void txt_print(u16 x, u16 y, u16 color, const u8 *s, u16 max);
void txt_clear(u16 x, u16 y, u16 w);

#endif
