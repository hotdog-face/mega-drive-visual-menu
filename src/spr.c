#include "spr.h"
#include "vdp.h"

static u16 sat[SPR_MAX * 4];
static u16 n;

#define VDP_DATA16  (*(vu16 *) 0xC00000)
#define VDP_CTRL32  (*(vu32 *) 0xC00004)

void spr_reset(void) { n = 0; }
u16 spr_count(void) { return n; }

void spr_add(s16 x, s16 y, u8 wt, u8 ht, u16 attr) {
    u16 *e;
    if (n >= SPR_MAX || y <= -32 || y >= 224 || x <= -32 || x >= 320) return;
    e = sat + n * 4;
    e[0] = (y + 128) & 0x3FF;
    e[1] = (((wt - 1) << 2 | (ht - 1)) << 8);
    e[2] = attr;
    e[3] = (x + 128) & 0x1FF;
    n++;
}

void spr_canvas(const Canvas *c, s16 x, s16 y, u16 tile, u16 attr) {
    u16 pj, pi, t = tile;
    for (pj = 0; pj * 4 < c->ht; pj++) {
        u8 hj = c->ht - pj * 4 > 4 ? 4 : c->ht - pj * 4;
        for (pi = 0; pi * 4 < c->wt; pi++) {
            u8 wi = c->wt - pi * 4 > 4 ? 4 : c->wt - pi * 4;
            spr_add(x + pi * 32, y + pj * 32, wi, hj, attr + t);
            t += wi * hj;
        }
    }
}

void spr_canvas_w(const Canvas *c, s16 x, s16 y, u16 tile, u16 attr, u16 wpx) {
    u16 pj, pi, t = tile;
    for (pj = 0; pj * 4 < c->ht; pj++) {
        u8 hj = c->ht - pj * 4 > 4 ? 4 : c->ht - pj * 4;
        for (pi = 0; pi * 4 < c->wt; pi++) {
            u8 wi = c->wt - pi * 4 > 4 ? 4 : c->wt - pi * 4;
            if (pi * 32 < wpx) spr_add(x + pi * 32, y + pj * 32, wi, hj, attr + t);
            t += wi * hj;
        }
    }
}

void spr_commit(void) {
    u16 i;
    VDP_CTRL32 = (0x4000 | (VRAM_SPRITES & 0x3FFF)) << 16 | (VRAM_SPRITES >> 14);
    if (!n) {
        VDP_DATA16 = 0; VDP_DATA16 = 0; VDP_DATA16 = 0; VDP_DATA16 = 0;
        return;
    }
    for (i = 0; i < n; i++) {
        u16 *e = sat + i * 4;
        VDP_DATA16 = e[0];
        VDP_DATA16 = e[1] | (i + 1 < n ? i + 1 : 0);
        VDP_DATA16 = e[2];
        VDP_DATA16 = e[3];
    }
}
