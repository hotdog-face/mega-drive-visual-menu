/* FM songs for the Jukebox (.FMS, tools/mkfms.py): md-music's "Signal Bloom"
 * driver, ported. The 68000 runs the sequencer once a frame and queues YM2612
 * writes for the Z80 (src/z80fm.h), which also streams the DAC drum kit
 * (assets/fm/samples.bin, in ROM) and owns the YM2612; the PSG is written
 * directly. The song streams from the card through a 256-byte ring: one
 * file open, read front to back.
 *
 * All the RAM it needs is one FmWork, which juke.c shares with the PCM
 * player's buffers (only one plays at a time). */
#ifndef FMPLAY_H
#define FMPLAY_H

#include "sys.h"

#define FM_NCHAN    10          /* FM1-5, FM6/DAC, SQ1-3, NOISE */
#define FM_POOL     320         /* patches + envelopes of one song (tools/mkfms.py POOL_MAX) */
#define FM_Q        64          /* YM writes queued before a flush to the Z80 */

typedef struct {
    u16 offset, length;         /* in the kit */
    u8 decay;                   /* visualiser decay a frame */
    u8 vispos;                  /* 0..255 across the visualiser */
} FmSample;

typedef struct {
    u16 wait;
    u8 type, hw;                /* hw: FM channel 0-5 or PSG channel 0-3 */
    u8 ins, vol, pan, keyed, on, note;
    s16 pitch, target;          /* 1/64 semitone, C0 = 0 */
    s16 shown;                  /* the sounding pitch, for the visualiser */
    s16 slideacc;
    u8 porta;
    s8 slide, detune;
    u8 vdepth, vspeed, vdelay, vtimer, vphase;
    u8 arp, arpphase;
    u8 envpos, envout;
    const u8 *env;
    u16 lastfreq;
    u8 lastvol, noisemode;
    u8 level, dec_on, dec_off, hit;
} FmChan;

typedef struct {
    FmChan ch[FM_NCHAN];
    u8 ring[256] __attribute__((aligned(2)));
    u8 pool[FM_POOL] __attribute__((aligned(2)));
    u8 q_prt[FM_Q], q_reg[FM_Q], q_val[FM_Q];
    u16 env_off[16];
    u32 left;                   /* stream bytes still on the card */
    u32 frames, frame;          /* song length, frames played */
    u16 rows, row, avail;
    u8 rd, wr, q_len;
    u8 nfm, npsg;
    u8 speed[4], nspeed, dac, lo, hi;
    u8 row_timer, speed_idx;
    u8 fm_loaded[6];
    u8 paused;
} FmWork;

extern const FmSample fm_samples[];
extern const u8 fm_sample_count;
extern const u16 fm_kit_id;
extern const u16 fm_fnum[768];
extern const u16 fm_psgper[768];
extern const s8 fm_sine[64];

/* Opens an .FMS with fs_stream_open (the caller closes the stream), reads its
 * header and the first of the song into `w`. 0 = ok. */
u8 fm_open(FmWork *w, const u8 *path);
/* Loads the Z80 driver and starts the song (the Z80 bus must be the 68000's). */
void fm_begin(void);
void fm_frame(void);            /* once a frame */
void fm_pause(u8 on);
u8 fm_done(void);               /* the song has played to its end */
u32 fm_elapsed(void);           /* frames */
u32 fm_length(void);
/* Keys everything off and leaves the Z80 stopped (in reset), the bus the 68000's. */
void fm_quiet(void);
/* The visualiser: adds each channel's loudness at its pitch to level[0..bars-1] (0-127). */
void fm_levels(u8 *level, u8 bars);

#endif
