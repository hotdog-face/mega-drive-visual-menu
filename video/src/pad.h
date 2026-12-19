#ifndef PAD_H
#define PAD_H

#include "sys.h"

#define PAD_UP      0x0001
#define PAD_DOWN    0x0002
#define PAD_LEFT    0x0004
#define PAD_RIGHT   0x0008
#define PAD_B       0x0010
#define PAD_C       0x0020
#define PAD_A       0x0040
#define PAD_START   0x0080

void pad_init(void);

/* Call once per frame. Returns newly pressed buttons, with auto-repeat for
 * held directions. */
u16 pad_poll(void);

/* Buttons held at the last pad_poll(). */
u16 pad_held(void);

#endif
