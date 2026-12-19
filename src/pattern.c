/* Calibration patterns for the CRT tools (USB "*w"): a centred gray window on
 * black, or eight gray bars. Driven from the Mac (crt tools / tools/pattern.py)
 * while the TV's service menu is adjusted. Pad: B leaves, UP/DOWN level, A auto on/off,
 * LEFT/RIGHT window / bars / grid. Open from the menu with B pressed 5 times quickly. */
#include "ui.h"
#include "theme_common.h"
#include "vdp.h"
#include "pad.h"
#include "dbg.h"

#define VDP_CTRL16  (*(vu16 *) 0xC00004)
#define VDP_CTRL32  (*(vu32 *) 0xC00004)
#define VDP_DATA16  (*(vu16 *) 0xC00000)
#define VRAM_WR(a)  ((0x4000 | ((a) & 0x3FFF)) << 16 | ((a) >> 14))
#define T_SOLID     16          /* 8 solid tiles: colour 1..8 */
#define T_GRID      24          /* 16 line tiles (edges L=1 T=2 R=4 B=8), colour 9 */

u8 pat_mode, pat_level, pat_area;   /* set by usb_poll: mode 0 window, 1 bars, 2 leave,
                                     * 3 window stepping 0..7 by itself (8 s each),
                                     * 4 crosshatch grid (16 px squares) for geometry */
#define AUTO_FRAMES 480

static u8 auto_on;
static u16 gray(u8 l) { return l > 7 ? 0xEEE : (u16) (l * 2) * 0x111; }

static void draw(void) {
    u16 i;
    plane_fill(VRAM_PLANE_B, 0, 0, 64, 32, 0);
    if (pat_mode == 3) pat_mode = 0, auto_on = 1;
    if (pat_mode == 4) {                            /* crosshatch: lines every 16 px + frame */
        u16 x, y;
        auto_on = 0;
        pal_now(9, 0xEEE);
        for (y = 0; y < 28; y++)
            for (x = 0; x < 40; x++) {
                u8 e = (!(x & 1) ? 1 : 0) | (!(y & 1) ? 2 : 0) | (x == 39 ? 4 : 0) | (y == 27 ? 8 : 0);
                plane_fill(VRAM_PLANE_B, x, y, 1, 1, T_GRID + e);
            }
    } else if (pat_mode == 1) {
        for (i = 0; i < 8; i++) {
            pal_now(1 + i, gray(i));
            plane_fill(VRAM_PLANE_B, i * 5, 0, 5, 28, T_SOLID + i);
        }
    } else {
        u16 s = 0, w, h;
        u8 a = pat_area > 100 ? 100 : pat_area ? pat_area : 10;
        while ((s + 1) * (s + 1) <= (u16) a * 100) s++;   /* sqrt(area%) * 10 */
        w = 40 * s / 100;
        h = 28 * s / 100;
        if (!w) w = 1;
        if (!h) h = 1;
        pal_now(1, gray(pat_level));
        plane_fill(VRAM_PLANE_B, (40 - w) / 2, (28 - h) / 2, w, h, T_SOLID);
    }
    pal_commit();
}

void pattern_screen(void) {
    u16 i, t, k;
    u32 px[8];
    vblank_hook = 0;
    vblank_once = 0;
    spr_reset();
    spr_commit();
    plane_fill(VRAM_PLANE_A, 0, 0, 64, 32, 0);
    VDP_CTRL16 = 0x8C81;                            /* H40, no shadow */
    VDP_CTRL16 = 0x8B00;
    VDP_CTRL32 = VRAM_WR(VRAM_HSCROLL);
    VDP_DATA16 = 0;
    VDP_DATA16 = 0;
    VDP_CTRL32 = 0x40000010;
    VDP_DATA16 = 0;
    VDP_DATA16 = 0;
    for (t = 0; t < 8; t++) {
        u32 v = (u32) (t + 1) * 0x11111111UL;
        for (i = 0; i < 8; i++) px[i] = v;
        vdp_write_vram((T_SOLID + t) * 32, px, 32);
    }
    for (t = 0; t < 16; t++) {                      /* grid line tiles */
        u16 y;
        for (y = 0; y < 8; y++) {
            u32 r = 0;
            u8 x;
            for (x = 0; x < 8; x++) {
                u8 on = ((t & 1) && x == 0) || ((t & 2) && y == 0) || ((t & 4) && x == 7) || ((t & 8) && y == 7);
                r = (r << 4) | (on ? 9 : 0);
            }
            px[y] = r;
        }
        vdp_write_vram((T_GRID + t) * 32, px, 32);
    }
    for (i = 0; i < 64; i++) pal_now(i, 0);
    draw();
    vdp_display(1);
    {
        u16 f = 0;
        for (;;) {
            frame_end();
            k = pad_poll() | usb_poll();
            if (k & PAD_PATTERN) {
                if (pat_mode == 2) break;
                auto_on = 0;
                if (pat_mode == 3) pat_level = 0, f = 0;
                draw();
                dbg("pattern ok\n");
                continue;
            }
            if (k & PAD_B) break;
            if (k & (PAD_UP | PAD_DOWN)) {          /* pad: step the level by hand */
                auto_on = 0;
                pat_level = (pat_level + ((k & PAD_UP) ? 1 : 7)) & 7;
                draw();
            }
            if (k & PAD_A) { auto_on ^= 1; f = 0; }
            if (k & (PAD_LEFT | PAD_RIGHT)) {       /* pad: next pattern (window / bars / grid) */
                static const u8 order[3] = {0, 1, 4};
                u8 n = 0;
                while (n < 3 && order[n] != pat_mode) n++;
                n = (n + ((k & PAD_RIGHT) ? 1 : 2)) % 3;
                pat_mode = order[n];
                if (pat_mode == 0) { auto_on = 1; f = 0; if (!pat_area) pat_area = 15; }
                draw();
            }
            if (auto_on && ++f >= AUTO_FRAMES) {
                f = 0;
                pat_level = (pat_level + 1) & 7;
                draw();
            }
        }
    }
    if (pat_mode == 2) dbg("pattern off\n");   /* only when the host asked to leave */
}
