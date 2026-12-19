#include "pad.h"

#define JOY_DATA_1  (*(vu8 *) 0xA10003)
#define JOY_CTRL_1  (*(vu8 *) 0xA10009)

#define REPEAT_FIRST 14
#define REPEAT_NEXT  3

static u16 held;
u16 pad_force;
u8 pad_force_n;                    /* USB test presses (*p): polls left to hold pad_force */                      /* demo autopilot: directions held down */
static u16 hold_frames;
static u16 seen, latched;           /* presses caught between polls (pad_sample) */
/* trace for the USB "*t" command: changes seen by pad_poll, with frame numbers
 * and how many times pad_sample saw the buttons flip in between */
u16 pad_tr[64][4];
u8 pad_tr_n;
static u16 tr_frame, tr_flips;

void pad_init(void) {
    JOY_CTRL_1 = 0x40;
    JOY_DATA_1 = 0x40;
    held = 0xFFFF; /* ignore buttons already down at start */
    seen = 0xFFFF;
    latched = 0;
}

static u16 pad_read(void) {
    u8 hi, lo;
    JOY_DATA_1 = 0x40;
    asm volatile ("nop\n nop\n nop\n nop");
    hi = JOY_DATA_1 & 0x3F;              /* C B R L D U */
    JOY_DATA_1 = 0x00;
    asm volatile ("nop\n nop\n nop\n nop");
    lo = (JOY_DATA_1 & 0x30) << 2;       /* START A */
    JOY_DATA_1 = 0x40;
    return (~(hi | lo)) & 0xFF;
}

/* Cheap: call from any wait loop. A press that comes and goes while the menu is
 * busy (a card read, a long frame) is kept for the next pad_poll, so quick taps
 * are never lost (2026-12-17 playtest: 25 taps at 0.3 s gave 17 moves). */
/* The 8BitDo receiver is a 6-button pad: read again within ~1.5 ms of the last
 * TH toggle and it answers with the X/Y/Z/MODE page in place of the D-pad
 * (CRT trace 2026-12-17: a held DOWN flipped ~100 times a frame -> double
 * presses). So samples happen at most twice a frame, in scanline windows that
 * keep every read >= 2 ms from the next (pad_poll runs at the start of vblank). */
static u8 sample_win;

void pad_sample(void) {
    u8 v = *(vu8 *) 0xC00008;           /* V counter */
    u8 w = (v >= 64 && v < 96) ? 1 : (v >= 160 && v < 192) ? 2 : 0;
    u16 now;
    if (w == sample_win) return;
    sample_win = w;
    if (!w) return;
    now = pad_read();
    latched |= now & ~seen;
    if (now != seen) tr_flips++;
    seen = now;
}

u16 pad_poll(void) {
    u16 now = pad_read() | pad_force;
    if (pad_force_n && !--pad_force_n) pad_force = 0;
    u16 pressed = now & ~held;
    const u16 dirs = PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT;

    if (held == 0xFFFF) {
        held = seen = now;
        latched = 0;
        return 0;
    }
    /* taps that came AND went since the last poll. A button down now is caught
     * by the edge above; one down at the last poll was already reported. Without
     * this, a held button flickering in the fast wait-loop reads (8BitDo receiver,
     * CRT playtest 2026-12-17) counted as a second press. */
    pressed |= latched & ~now & ~held;
    latched = 0;
    seen = now;
    if ((now & dirs) && (now & dirs) == (held & dirs)) {
        hold_frames++;
        if (hold_frames >= REPEAT_FIRST && (hold_frames - REPEAT_FIRST) % REPEAT_NEXT == 0) {
            pressed |= now & dirs;
        }
    } else {
        hold_frames = 0;
    }
    tr_frame++;
    if (now != held || pressed || tr_flips) {
        u16 *t = pad_tr[pad_tr_n++ & 63];
        t[0] = tr_frame; t[1] = now; t[2] = pressed; t[3] = tr_flips;
        tr_flips = 0;
    }
    held = now;
    return pressed;
}

u16 pad_held(void) {
    return held == 0xFFFF ? 0 : held;
}
