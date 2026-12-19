/* Attract mode / screensaver.
 *
 * After the pad has been idle a while the menu turns into a slideshow of the
 * library: a random game's full-screen art waves in on a raster ripple, a
 * lower-third caption slides in with its name, maker and year, and after a few
 * seconds the picture ripples away into the next one. Any button returns.
 *
 * The games come from /VMENU/SHOW.LST (tools/mkindex.py): 64-byte records,
 * "CRC32 hex" (the art name) + the name to show, only games with FULL art.
 * Records are read at random offsets, so the list can be any length. */
#include "ui.h"
#include "theme_common.h"
#include "vdp.h"
#include "pad.h"
#include "dbg.h"

#define SHOW_FILE   "/VMENU/SHOW.LST"
#define REC         64
#define T_ART       16          /* up to 1100 tiles */
#define T_CAP       1340        /* 30 x 4: the name */
#define T_SUB       1460        /* 30 x 2: maker and year */
#define T_BAR       1520        /* 1 x 4: lime accent */
#define T_PRESS     1300        /* (free: art ends by 1116, plane A starts at 1536) 12 x 2: "PRESS START", blinking like a store demo unit */

enum { S_LOAD, S_IN, S_HOLD, S_OUT };

static u32 hs[224];
static s16 amp, phase;          /* ripple: amplitude in pixels x16, phase */
static u32 seed;
static u16 cap_w, sub_w;        /* the caption slabs' widths */
static s16 press_w;

/* 64-step sine, -64..64 */
static const s8 sine[64] = {
    0, 6, 12, 19, 24, 30, 36, 41, 45, 49, 53, 56, 59, 61, 63, 64,
    64, 64, 63, 61, 59, 56, 53, 49, 45, 41, 36, 30, 24, 19, 12, 6,
    0, -6, -12, -19, -24, -30, -36, -41, -45, -49, -53, -56, -59, -61, -63, -64,
    -64, -64, -63, -61, -59, -56, -53, -49, -45, -41, -36, -30, -24, -19, -12, -6};

static void ripple(void) {
    u16 i;
    s16 a = amp >> 4;
    if (!a) {
        for (i = 0; i < 224; i++) hs[i] = 0;
    } else {
        for (i = 0; i < 224; i++) {
            /* two waves of different length: reads as a CRT losing sync, not a sine */
            s16 x = (sine[(i * 2 + phase) & 63] * a + sine[(i * 5 - phase * 2) & 63] * (a >> 1)) >> 6;
            hs[i] = (u16) x;                        /* plane B only */
        }
    }
    vdp_write_vram(VRAM_HSCROLL, hs, sizeof (hs));
}

static u16 rnd(void) {
    seed = seed * 1103515245UL + 12345;
    return (u16) (seed >> 16);
}

static void hex_path(u8 *out, const char *kind, const u8 *crc) {
    u8 sub[4] = {'/', crc[0], '/', 0}, h[9];
    memcpy(h, crc, 8);
    h[8] = 0;
    str_copy(out, (const u8 *) "/VMENU/", PATH_MAX);
    str_append(out, (const u8 *) kind, PATH_MAX);
    str_append(out, sub, PATH_MAX);
    str_append(out, h, PATH_MAX);
    str_append(out, (const u8 *) ".VMA", PATH_MAX);
}

static void draw_caption(const u8 *name) {
    Canvas c = cv(30, 4);
    u8 line[48], y[6];
    s16 x;
    canvas_clear(&c, 5);                            /* black slab */
    if (text_width(&f_title, name, 46) <= 224) x = text_draw(&c, &f_title, 8, 2, name, 46, white, 232);
    else x = text_draw_fit(&c, &f_listb, 8, 9, name, 46, white, 232);
    cap_w = x + 10 > 240 ? 240 : x + 10;
    canvas_upload(&c, T_CAP);

    c = cv(30, 2);
    canvas_clear(&c, 5);
    line[0] = 0;
    if (meta.dev[0]) str_copy(line, meta.dev, sizeof (line));
    if (meta.year) {
        u16 v = meta.year;
        y[0] = ' '; y[1] = '0' + v / 1000; y[2] = '0' + v / 100 % 10; y[3] = '0' + v / 10 % 10; y[4] = '0' + v % 10; y[5] = 0;
        str_append(line, line[0] ? y : y + 1, sizeof (line));
    }
    upper(line);
    x = text_draw(&c, &f_smallb, 8, 3, line, 47, lime, 232);
    sub_w = line[0] ? (x + 10 > 240 ? 240 : x + 10) : 0;
    canvas_upload(&c, T_SUB);
}

void attract(void) {
    u8 rec[REC], file[PATH_MAX];
    u32 size, n;
    u16 st = S_LOAD, t = 0, keys, last = 0xFFFF, i, tries;
    s16 cap_x = -260;
    Canvas c;

    if (fs_stream_open((const u8 *) SHOW_FILE, &size)) return;
    fs_stream_close();
    n = size / REC;
    if (!n) return;
    seed ^= size + *(vu16 *) 0xC00008;              /* H/V counter */

    /* the menu dips to black, then the VDP is ours */
    pal_black_to(0, 64);
    for (i = 0; i < 24; i++) {
        if (!(i & 1)) pal_step();
        frame_end();
        if (pad_poll() | usb_poll()) return;
    }
    vblank_hook = 0;
    vdp_display(0);
    spr_reset();
    spr_commit();
    plane_fill(VRAM_PLANE_A, 0, 0, 64, 32, 0);
    plane_fill(VRAM_PLANE_B, 0, 0, 64, 32, 0);
    *(vu16 *) 0xC00004 = 0x8C81;                    /* H40, no shadow */
    *(vu16 *) 0xC00004 = 0x8B03;                    /* scroll by line */
    for (i = 0; i < 64; i++) pal_now(i, 0);
    for (i = 1; i < 16; i++) pal_to(48 + i, ui_pal[i]);  /* captions: palette 3 */
    pal_commit();
    c = cv(1, 4);
    canvas_clear(&c, 6);
    canvas_upload(&c, T_BAR);
    c = cv(12, 2);
    canvas_clear(&c, 0);
    {
        s16 w = text_width(&f_smallb, (const u8 *) "PRESS START", 11);
        canvas_rect(&c, 0, 0, w + 12, 16, 5);
        text_draw(&c, &f_smallb, 6, 3, (const u8 *) "PRESS START", 11, white, 96);
        press_w = w + 12;
    }
    canvas_upload(&c, T_PRESS);
    amp = 0;
    ripple();
    vdp_display(1);

    for (;;) {
        spr_reset();
        switch (st) {
        case S_LOAD:
            /* pick a game (not the one just shown), its details and its picture */
            for (tries = 0; tries < 4; tries++) {
                u16 k = (u16) (((u32) rnd() * n) >> 16);
                if (k == last && n > 1) continue;
                if (fs_read_at((const u8 *) SHOW_FILE, (u32) k * REC, rec, REC)) continue;
                hex_path(file, "SAVE", rec);        /* the screensaver's own, up to 1100 tiles */
                if (vma_open_path(file)) {
                    hex_path(file, "FULL", rec);    /* games without one: the list's picture */
                    if (vma_open_path(file)) continue;
                }
                last = k;
                break;
            }
            if (tries == 4) goto done;
            hex_path(file, "META", rec);
            if (meta_read(file)) memset(&meta, 0, sizeof (meta));
            rec[REC - 1] = 0;
            draw_caption(rec + 8);
            while (!vma_step(T_ART, 1100)) ;        /* the screen is black: all at once */
            plane_fill(VRAM_PLANE_B, 0, 0, 64, 32, 0);
            plane_put(VRAM_PLANE_B, 0, 0, T_ART, 0, 0);
            amp = 64 << 4;
            pal_block_to(0, vma.pal, 32);
            st = S_IN;
            t = 0;
            cap_x = -260;
            break;
        case S_IN:
            if (amp > 0) amp -= amp / 12 + 4;       /* settles like a set locking on */
            if (amp < 0) amp = 0;
            if (!amp && !pal_busy()) { st = S_HOLD; t = 0; }
            break;
        case S_HOLD:
            /* caption eases in after a beat */
            if (t > 20) cap_x += (16 - cap_x) / 5 + (cap_x < 16);
            if (cap_x > 16) cap_x = 16;
            if (t > 400) { st = S_OUT; t = 0; pal_black_to(0, 32); }
            break;
        case S_OUT:
            cap_x -= 4 + t * 2;
            amp += 6 + (amp >> 3);
            if (t > 30 && !pal_busy()) {
                /* the screen stays on (black): with the display off the VDP
                 * reports vblank forever and frame_end() never returns; that
                 * froze the first CRT test on a dark screen */
                st = S_LOAD;
                t = 0;
            }
            break;
        }
        phase++;
        if (st == S_LOAD) {
            /* nothing on screen this frame */
        } else {
            if ((st == S_HOLD || st == S_IN) && (phase & 63) < 40) {
                c = cv(12, 2);
                spr_canvas_w(&c, 304 - press_w, 14, T_PRESS, SPR_PRIO | SPR_PAL(3), press_w);
            }
            if (cap_x > -250) {
                spr_add(cap_x - 6, 166, 1, 4, SPR_PRIO | SPR_PAL(3) | T_BAR);   /* lime edge */
                if (sub_w) spr_add(cap_x - 6, 198, 1, 2, SPR_PRIO | SPR_PAL(3) | T_BAR);
                c = cv(30, 4);
                spr_canvas_w(&c, cap_x, 166, T_CAP, SPR_PRIO | SPR_PAL(3), cap_w);
                c = cv(30, 2);
                if (sub_w) spr_canvas_w(&c, cap_x, 198, T_SUB, SPR_PRIO | SPR_PAL(3), sub_w);
            }
        }
        if (t & 1 || st != S_IN) pal_step();
        frame_end();
        ripple();
        t++;
        keys = pad_poll() | usb_poll();
        if (keys) break;
    }
done:
    vma_close();
    vdp_display(0);
    amp = 0;
    ripple();
    *(vu16 *) 0xC00004 = 0x8B00;
    for (i = 0; i < 64; i++) pal_now(i, 0);
    pal_commit();
}
