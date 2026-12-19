/* The 16-bit console touches: the boot intro (the user's Mega Drive logo, an
 * original FM sting) and small menu sounds on the console's own sound chips. */
#ifndef RETRO_H
#define RETRO_H

#include "sys.h"

/* fx_mode (Settings "Intro & sounds"): 0 = intro + sounds, 1 = intro only, 2 = off */
extern u8 fx_mode;

enum { SFX_MOVE, SFX_OPEN, SFX_BACK, SFX_FAV, SFX_UNFAV, SFX_LAUNCH, SFX_DELETE, SFX_TOAST };

void ym_write(u8 port, u8 reg, u8 val);
void snd_init(void);            /* Z80 out of reset with its bus held, FM patches loaded */
void sfx(u8 id);                /* no-op when sounds are off */
void sfx_step(void);            /* once a frame */
void sfx_hold(u8 on);           /* 1: no menu sounds (the Jukebox's FM driver owns the YM2612) */
void intro(void);               /* boot intro; any button skips; returns on a black screen */

#endif
