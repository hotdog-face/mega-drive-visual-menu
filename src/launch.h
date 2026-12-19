#ifndef LAUNCH_H
#define LAUNCH_H

#include "sys.h"

/* Hands the game to Krikzz's menu, which starts it with saves, cheats and
 * mappers handled as usual. Only returns on error. */
u8 launch_game(const u8 *path);

/* Starts Krikzz's own menu (autoboot off). Only returns on error. */
u8 launch_classic(void);

/* True when this menu is the cart's startup menu. */
u8 launch_is_os(void);

/* Starts a Mega Drive ROM directly. Only returns on error. */
u8 launch_native(const u8 *path);

/* At menu start: writes save RAM of the last native game back to the SD card
 * if it changed. Returns 1 if it saved; *game = its file name (or 0). */
u8 launch_writeback(const u8 **game);

/* What the last launch attempt did, for the on-screen message. */
extern const u8 *launch_note;
/* main.c: the loading screen for big ROMs (done of total bytes; 0 = just shown) */
void launch_tick(u32 done, u32 total);
extern const u8 *launch_name;      /* main.c shows it on the loading screen */

/* VMENU/LOG.TXT: one line "HH:MM:SS ev detail | hex bytes" (detail/hx may be 0) */
void vlog(const char *ev, const u8 *detail, const u8 *hx, u16 nhx);

#endif
