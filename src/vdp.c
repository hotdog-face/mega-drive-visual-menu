#include "pad.h"
#include "vdp.h"

#define VDP_DATA16  (*(vu16 *) 0xC00000)
#define VDP_DATA32  (*(vu32 *) 0xC00000)
#define VDP_CTRL16  (*(vu16 *) 0xC00004)
#define VDP_CTRL32  (*(vu32 *) 0xC00004)

#define VRAM_WRITE(a)   ((0x4000 | ((a) & 0x3FFF)) << 16 | ((a) >> 14))
#define CRAM_WRITE(a)   ((0xC000 | ((a) & 0x3FFF)) << 16 | ((a) >> 14))
#define VSRAM_WRITE(a)  ((0x4000 | ((a) & 0x3FFF)) << 16 | ((a) >> 14) | 0x10)

extern const u8 font_base[];
#define FONT_BYTES 3952

static void set_reg(u8 reg, u8 val) {
    VDP_CTRL16 = 0x8000 | (reg << 8) | val;
}

void vdp_reg(u8 reg, u8 val) { set_reg(reg, val); }

void vdp_display(u8 on) {
    set_reg(1, on ? 0x44 : 0x04); /* display, V28, mode 5; no DMA, no vblank irq */
}

void vdp_write_vram(u16 addr, const void *src, u16 len) {
    const u16 *s = src;
    len >>= 1;
    VDP_CTRL32 = VRAM_WRITE(addr);
    while (len--) VDP_DATA16 = *s++;
}

static void fill_vram(u16 addr, u16 val, u16 words) {
    VDP_CTRL32 = VRAM_WRITE(addr);
    while (words--) VDP_DATA16 = val;
}

void vdp_set_color(u16 index, u16 color) {
    VDP_CTRL32 = CRAM_WRITE(index << 1);
    VDP_DATA16 = color;
}

void vdp_set_palette(u16 pal, const u16 *colors) {
    u16 i;
    VDP_CTRL32 = CRAM_WRITE(pal << 5);
    for (i = 0; i < 16; i++) VDP_DATA16 = colors[i];
}

void vdp_vsync(void) {
    while (VDP_CTRL16 & 8) pad_sample();
    while (!(VDP_CTRL16 & 8)) pad_sample();
}

/* Copy the 4bpp font with its colour 15 replaced by `color`. */
static void load_font(u16 tile, u8 color) {
    u16 i;
    u8 hi = color << 4;
    VDP_CTRL32 = VRAM_WRITE(tile * 32);
    for (i = 0; i < FONT_BYTES; i += 2) {
        u8 b0 = font_base[i], b1 = font_base[i + 1];
        u8 o0 = ((b0 & 0xF0) ? hi : 0) | ((b0 & 0x0F) ? color : 0);
        u8 o1 = ((b1 & 0xF0) ? hi : 0) | ((b1 & 0x0F) ? color : 0);
        VDP_DATA16 = (o0 << 8) | o1;
    }
}

void vdp_init(void) {
    u16 i;

    vdp_display(0);
    set_reg(0, 0x04);
    set_reg(2, VRAM_PLANE_A >> 10);
    set_reg(3, 0xB000 >> 10);          /* window (unused) */
    set_reg(4, VRAM_PLANE_B >> 13);
    set_reg(5, VRAM_SPRITES >> 9);
    set_reg(7, 0x00);                  /* backdrop = palette 0 colour 0 */
    set_reg(10, 0xFF);
    set_reg(11, 0x00);                 /* full-screen scrolling */
    set_reg(12, 0x81);                 /* H40, no interlace */
    set_reg(13, VRAM_HSCROLL >> 10);
    set_reg(15, 2);                    /* auto increment */
    set_reg(16, 0x01);                 /* planes 64x32 */
    set_reg(17, 0x00);
    set_reg(18, 0x00);

    fill_vram(0, 0, 0x8000);           /* clear all VRAM */

    VDP_CTRL32 = CRAM_WRITE(0);
    for (i = 0; i < 64; i++) VDP_DATA16 = 0;
    VDP_CTRL32 = VSRAM_WRITE(0);
    VDP_DATA16 = 0;
    VDP_DATA16 = 0;

    /* Solid tiles for every colour index of palette 0, used for panels and bars. */
    for (i = 0; i < 16; i++) {
        u16 v = i | (i << 4) | (i << 8) | (i << 12);
        fill_vram((TILE_SOLID + i) * 32, v, 16);
    }

    /* Font copies: white (15), dim (14), accent (13). Char c is tile base + c - 32. */
    load_font(TILE_FONT, 15);
    load_font(TILE_FONT + FONT_SET, 14);
    load_font(TILE_FONT + FONT_SET * 2, 13);
}

void vdp_fill_plane(u16 plane, u16 x, u16 y, u16 w, u16 h, u16 entry) {
    u16 r, c;
    for (r = 0; r < h; r++) {
        VDP_CTRL32 = VRAM_WRITE(plane + ((y + r) * PLANE_W + x) * 2);
        for (c = 0; c < w; c++) VDP_DATA16 = entry;
    }
}

void vdp_put_map(u16 plane, u16 x, u16 y, u16 w, u16 h, const u16 *map, u16 add) {
    u16 r, c;
    for (r = 0; r < h; r++) {
        VDP_CTRL32 = VRAM_WRITE(plane + ((y + r) * PLANE_W + x) * 2);
        for (c = 0; c < w; c++) VDP_DATA16 = *map++ + add;
    }
}

/* Prints up to `max` characters and pads the rest of the field with spaces. */
void txt_print(u16 x, u16 y, u16 color, const u8 *s, u16 max) {
    u16 base = TILE_FONT - 32 + color * FONT_SET;
    VDP_CTRL32 = VRAM_WRITE(VRAM_PLANE_A + (y * PLANE_W + x) * 2);
    while (max--) {
        u8 ch = *s;
        if (ch) s++;
        if (ch < 32 || ch > 0x9A) ch = ch ? '?' : ' ';
        VDP_DATA16 = PRIO | (base + ch);
    }
}

void txt_clear(u16 x, u16 y, u16 w) {
    txt_print(x, y, TXT_WHITE, (const u8 *) "", w);
}
