#include "pad.h"

#define JOY_DATA_1  (*(vu8 *) 0xA10003)
#define JOY_CTRL_1  (*(vu8 *) 0xA10009)

#define REPEAT_FIRST 14
#define REPEAT_NEXT  3

static u16 held;
static u16 hold_frames;

void pad_init(void) {
    JOY_CTRL_1 = 0x40;
    JOY_DATA_1 = 0x40;
    held = 0xFFFF; /* ignore buttons already down at start */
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

/* Buttons held at the last pad_poll() (no repeat). */
u16 pad_held(void) { return held == 0xFFFF ? 0 : held; }

u16 pad_poll(void) {
    u16 now = pad_read();
    u16 pressed = now & ~held;
    const u16 dirs = PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT;

    if (held == 0xFFFF) {
        held = now;
        return 0;
    }
    if ((now & dirs) && (now & dirs) == (held & dirs)) {
        hold_frames++;
        if (hold_frames >= REPEAT_FIRST && (hold_frames - REPEAT_FIRST) % REPEAT_NEXT == 0) {
            pressed |= now & dirs;
        }
    } else {
        hold_frames = 0;
    }
    held = now;
    return pressed;
}
