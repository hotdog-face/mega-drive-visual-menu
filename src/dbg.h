/* USB remote: debug lines, screenshots and button presses over the cart's USB port.
 *   mdlink.py listen S        print dbg() lines
 *   mdlink.py shot OUT.png    host sends "*v": we answer "VRAM" + 64 KB VRAM + 128 B CRAM + 80 B VSRAM
 *   mdlink.py key BUTTONS     host sends "*k" + 2-byte mask: pressed on the next frame */
#ifndef DBG_H
#define DBG_H
#include "sys.h"
void dbg(const char *s);
void dbg_hex(const char *label, u32 v);
u16 usb_poll(void);   /* call once a frame when idle; returns injected buttons */
#endif
