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
#define PAD_PATTERN 0x4000      /* not a button: USB "*w" asked for a calibration pattern */
#define PAD_HOLDC   0x8000      /* not a button: "C held long" (delete), for autopilot/USB tests */

void pad_init(void);

/* Call once per frame. Returns newly pressed buttons, with auto-repeat for
 * held directions. */
u16 pad_poll(void);
u16 pad_held(void);
extern u16 pad_force;               /* emulator autopilot: held directions */
void pad_sample(void);             /* call from wait loops: keeps quick taps */                 /* buttons down now */

#endif
