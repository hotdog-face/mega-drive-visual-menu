/* Resume: the save-state picker shown before a game with saves starts (resume.c). */
#ifndef RESUME_H
#define RESUME_H
#include "ui.h"

enum { RESUME_NONE, RESUME_BACK, RESUME_FRESH, RESUME_GO, RESUME_FAIL };

/* full: the game's path on the card. NONE: it has no saves (start it as usual).
 * BACK: B pressed. FRESH: start from the beginning. GO: the chosen save is in
 * slot 00 (START+B in the game loads it). FAIL: a copy failed. The caller
 * re-inits the theme afterwards. */
u8 resume_pick(const u8 *full, const LoadStyle *style);

#endif
