/* FM songs for the Jukebox: see fmplay.h and tools/mkfms.py (format).
 * The sequencer is md-music's src/sound.c with the song read from a stream
 * instead of ROM pointers: same voices, envelopes, vibrato, arpeggio,
 * portamento and slides, so a song sounds as on its music disk.
 *
 * No initialised globals (.data is in ROM): everything is in the FmWork. */
#include "fmplay.h"
#include "fs.h"
#include "z80fm.h"

#define Z80_RAM     ((vu8 *) 0xA00000)
#define Z80_BUSREQ  (*(vu16 *) 0xA11100)
#define Z80_RESET   (*(vu16 *) 0xA11200)
#ifdef HOST
void host_ym(u8 part, u8 reg, u8 val);
void host_psg(u8 v);
#define PSG_W(v)    host_psg(v)
#else
#define PSG_W(v)    (*(vu8 *) 0xC00011 = (v))
void ym_write(u8 port, u8 reg, u8 val);         /* retro.c: straight to the chip (bus held) */
#endif

extern const u8 fm_kit[];       /* src/fm_kit.s */

enum { CH_FM, CH_DAC, CH_PSG, CH_NOISE };

#define OP_REST     0x80
#define OP_TIE      0x81
#define OP_INS      0x82
#define OP_VOL      0x83
#define OP_PAN      0x84
#define OP_JUMP     0x85
#define OP_VIB      0x86
#define OP_ARP      0x87
#define OP_PORTA    0x88
#define OP_DETUNE   0x89
#define OP_LFO      0x8A
#define OP_SLIDE    0x8B
#define OP_LEGATO   0x8C
#define OP_END      0xFF

static FmWork *W;

/* ------------------------------------------------------------------ the stream */

static void refill(void) {
    u16 n;
    if (!W->left || W->avail > 128) return;
    n = W->left > 128 ? 128 : (u16) W->left;
    if (fs_stream_read(W->ring + W->wr, n)) { W->left = 0; return; }
    W->wr += n;                 /* u8: 0 or 128 (only the last read is short) */
    W->avail += n;
    W->left -= n;
}

static u8 rd(void) {
    if (!W->avail) {
        refill();
        if (!W->avail) return OP_END;
    }
    W->avail--;
    return W->ring[W->rd++];
}

static u16 be16(const u8 *p) { return (p[0] << 8) | p[1]; }

u8 fm_open(FmWork *w, const u8 *path) {
    u8 h[32];
    u32 size;
    u16 hl, pl, i, at;
    W = w;
    memset(w, 0, sizeof (*w));
    if (fs_stream_open(path, &size) || size < 32) return 1;
    if (fs_stream_read(h, 32) || h[0] != 'F' || h[1] != 'M' || h[2] != 'S' || h[3] != '1') return 2;
    hl = be16(h + 4);
    pl = be16(h + 22);
    if (pl > FM_POOL || hl != 32 + pl || h[20] > 12 || h[21] > 16 || be16(h + 28) != fm_kit_id) return 3;
    if (pl && fs_stream_read(w->pool, pl)) return 4;
    w->rows = be16(h + 6);
    w->frames = ((u32) be16(h + 8) << 16) | be16(h + 10);
    for (i = 0; i < 4; i++) w->speed[i] = h[12 + i];
    w->nspeed = h[16] ? h[16] : 1;
    w->dac = h[17];
    w->lo = h[18];
    w->hi = h[19] > h[18] ? h[19] : h[18] + 1;
    w->nfm = h[20];
    w->npsg = h[21];
    w->left = ((u32) be16(h + 24) << 16) | be16(h + 26);
    if (w->left > size - hl) w->left = size - hl;
    at = w->nfm * 32;
    for (i = 0; i < w->npsg && at < pl; i++) {
        w->env_off[i] = at;
        at += 3 + w->pool[at];
    }
    refill();
    refill();
    return 0;
}

/* ------------------------------------------------------------------ YM2612 queue */

static void z80_get(void) {
#ifndef HOST
    u16 t = 0;
    Z80_BUSREQ = 0x100;
    while ((Z80_BUSREQ & 0x100) && ++t < 10000) ;
#endif
}

static void z80_put(void) {
#ifndef HOST
    Z80_BUSREQ = 0;
#endif
}

static void q_flush(void) {
    u16 i, n, room;
    u8 w, r;
    if (!W->q_len) return;
#ifdef HOST
    for (i = 0; i < W->q_len; i++) host_ym(W->q_prt[i], W->q_reg[i], W->q_val[i]);
    W->q_len = 0;
    (void) n; (void) room; (void) w; (void) r;
#else
    z80_get();
    w = Z80_RAM[Z80_QW];
    r = Z80_RAM[Z80_QR];
    room = 255 - (u8) (w - r);
    n = W->q_len < room ? W->q_len : room;
    {
        /* pointers + barrier: GCC turns indexed copies to Z80 RAM into
         * move.b (a0)+,(0,a0,d0.l), which writes one byte too high on a 68000 */
        const u8 *pp = W->q_prt, *pr = W->q_reg, *pv = W->q_val;
        for (i = 0; i < n; i++) {
            vu8 *d = Z80_RAM + Z80_QPRT + w;
            d[0] = *pp++;
            d[0x100] = *pr++;
            d[0x200] = *pv++;
            __asm__ volatile ("" : "+a" (pp), "+a" (pr), "+a" (pv));
            w++;
        }
    }
    Z80_RAM[Z80_QW] = w;
    z80_put();
    for (i = n; i < W->q_len; i++) {        /* what did not fit waits for the next flush */
        W->q_prt[i - n] = W->q_prt[i];
        W->q_reg[i - n] = W->q_reg[i];
        W->q_val[i - n] = W->q_val[i];
    }
    W->q_len -= n;
#endif
}

static void ym(u8 part, u8 reg, u8 val) {
    u16 t = 0;
    while (W->q_len >= FM_Q && ++t < 2000) q_flush();     /* the Z80 takes ~200 a frame */
    if (W->q_len < FM_Q) {
        W->q_prt[W->q_len] = part;
        W->q_reg[W->q_len] = reg;
        W->q_val[W->q_len] = val;
        W->q_len++;
    }
}

static void ym_ch(u8 chn, u8 reg, u8 val) {
    if (chn < 3) ym(0, reg + chn, val);
    else ym(2, reg + chn - 3, val);
}

static void psg_silence(void) {
    PSG_W(0x9F);
    PSG_W(0xBF);
    PSG_W(0xDF);
    PSG_W(0xFF);
}

static const u8 keycode[6] = {0, 1, 2, 4, 5, 6};

void fm_quiet(void) {
#ifndef HOST
    u8 i;
    u16 k;
    z80_get();                              /* stops the Z80 where it is; the chip is ours */
    for (i = 0; i < 6; i++) {
        u8 port = i < 3 ? 0 : 1, c = i < 3 ? i : i - 3;
        ym_write(port, 0x80 + c, 0x0F);     /* fast release, then key off */
        ym_write(port, 0x84 + c, 0x0F);
        ym_write(port, 0x88 + c, 0x0F);
        ym_write(port, 0x8C + c, 0x0F);
        ym_write(0, 0x28, keycode[i]);
    }
    ym_write(0, 0x2B, 0x00);                /* DAC off */
    ym_write(0, 0x22, 0x00);                /* LFO off */
    Z80_RESET = 0;
    for (k = 0; k < 64; k++) __asm__ volatile ("nop");
#endif
    psg_silence();
}

void fm_begin(void) {
    u16 i;
    FmWork *w = W;
#ifndef HOST
    fm_quiet();
    {
        vu8 *d = Z80_RAM;
        const u8 *s = z80_drv;
        for (i = 0; i < 0x2000; i++) {
            *d++ = 0;
            __asm__ volatile ("" : "+a" (d));
        }
        d = Z80_RAM;
        for (i = 0; i < Z80_DRV_LEN; i++) {
            *d++ = *s++;
            __asm__ volatile ("" : "+a" (s), "+a" (d));
        }
    }
    for (i = 0; i < fm_sample_count && i < 16; i++) {
        u32 a = (u32) fm_kit + fm_samples[i].offset;
        u16 p = 0x8000 | (a & 0x7FFF);
        u16 len = fm_samples[i].length;
        vu8 *t = Z80_RAM + Z80_TABLE + i * 8;
        t[0] = p & 0xFF;
        t[1] = p >> 8;
        t[2] = len & 0xFF;
        t[3] = len >> 8;
        t[4] = a >> 15;
    }
    Z80_RESET = 0;
    for (i = 0; i < 64; i++) __asm__ volatile ("nop");
    z80_put();
    Z80_RESET = 0x100;
#endif
    ym(0, 0x22, 0x00);          /* LFO off */
    ym(0, 0x27, 0x00);          /* channel 3 normal, timers off */
    ym(0, 0x2B, w->dac ? 0x80 : 0x00);
    for (i = 0; i < 6; i++) ym(0, 0x28, keycode[i]);
    if (w->dac) ym(2, 0xB6, 0xC0);
    for (i = 0; i < FM_NCHAN; i++) {
        FmChan *c = &w->ch[i];
        memset(c, 0, sizeof (*c));
        c->wait = 1;
        c->vol = 15;
        c->pan = 0xC0;
        c->lastfreq = 0xFFFF;
        c->lastvol = 0xFF;
        c->noisemode = 0xFF;
        c->envpos = 0xFF;
        if (i < 5) { c->type = CH_FM; c->hw = i; }
        else if (i == 5) { c->type = w->dac ? CH_DAC : CH_FM; c->hw = 5; }
        else if (i < 9) { c->type = CH_PSG; c->hw = i - 6; }
        else { c->type = CH_NOISE; c->hw = 3; }
    }
    for (i = 0; i < 6; i++) w->fm_loaded[i] = 0;
    w->frame = 0;
    w->row = 0;
    w->speed_idx = 0;
    w->row_timer = 0;
    w->paused = 0;
    q_flush();
}

/* ------------------------------------------------------------------ FM voice */

static const u8 carrier_mask[8] = {8, 8, 8, 8, 12, 14, 14, 15};

static const u8 *patch(u8 i) {
    return W->pool + (i < W->nfm ? i : 0) * 32;     /* dec_on, dec_off, B0, B4, 7 regs x 4 */
}

static u8 vol_att(u8 vol) {
    return vol ? (15 - vol) * 3 : 127;
}

static void fm_tl(FmChan *c) {
    const u8 *p = patch(c->ins);
    u8 m = carrier_mask[p[2] & 7];
    u8 s, att = vol_att(c->vol);
    for (s = 0; s < 4; s++) {
        if (m & (1 << s)) {
            u16 tl = p[2 + 2 + 4 + s] + att;
            ym_ch(c->hw, 0x40 + s * 4, tl > 127 ? 127 : tl);
        }
    }
}

static void fm_load(FmChan *c) {
    const u8 *p = patch(c->ins), *r = p + 2;
    u8 k, s;
    if (W->fm_loaded[c->hw] == c->ins + 1) return;
    W->fm_loaded[c->hw] = c->ins + 1;
    ym(0, 0x28, keycode[c->hw]);
    for (k = 0; k < 7; k++) {
        if (k == 1) continue;               /* TL: fm_tl, with the volume */
        for (s = 0; s < 4; s++) ym_ch(c->hw, 0x30 + k * 0x10 + s * 4, r[2 + k * 4 + s]);
    }
    {
        u8 m = carrier_mask[r[0] & 7];
        for (s = 0; s < 4; s++)
            if (!(m & (1 << s))) ym_ch(c->hw, 0x40 + s * 4, r[2 + 4 + s]);
    }
    ym_ch(c->hw, 0xB0, r[0]);
    ym_ch(c->hw, 0xB4, c->pan | r[1]);
    fm_tl(c);
    c->dec_on = p[0];
    c->dec_off = p[1];
}

/* ------------------------------------------------------------------ pitch */

static s16 cur_pitch(FmChan *c) {
    s16 p = c->pitch + c->detune + c->slideacc;
    if (c->arp) {
        u8 ph = c->arpphase;
        if (ph == 1) p += (c->arp >> 4) * 64;
        else if (ph == 2) p += (c->arp & 15) * 64;
    }
    if (c->vdepth && c->vtimer >= c->vdelay) p += (fm_sine[c->vphase & 63] * c->vdepth) >> 7;
    return p;
}

static void apply_pitch(FmChan *c) {
    s16 p = cur_pitch(c);
    u16 oct, idx;
    if (p < 0) p = 0;
    oct = (u16) p / 768;
    idx = (u16) p - oct * 768;
    if (c->type == CH_FM) {
        u16 f;
        if (oct > 7) oct = 7;
        f = (oct << 11) | fm_fnum[idx];
        if (f != c->lastfreq) {
            ym_ch(c->hw, 0xA4, f >> 8);
            ym_ch(c->hw, 0xA0, f & 0xFF);
            c->lastfreq = f;
        }
    } else if (c->type == CH_PSG) {
        u16 per = fm_psgper[idx] >> oct;
        if (per > 1023) per = 1023;
        if (per < 1) per = 1;
        if (per != c->lastfreq) {
            PSG_W(0x80 | (c->hw << 5) | (per & 15));
            PSG_W(per >> 4);
            c->lastfreq = per;
        }
    }
    c->shown = p;
}

/* ------------------------------------------------------------------ PSG envelope */

static void psg_env_step(FmChan *c) {
    const u8 *e = c->env;
    u8 len;
    if (!e) return;
    len = e[0];
    if (c->on) {
        if (c->envpos + 1 < len && c->envpos != e[1]) c->envpos++;
    } else if (c->envpos != 0xFF) {
        if (e[2] == 0xFF) c->envpos = 0xFF;
        else if (c->envpos < e[2]) c->envpos = e[2];
        else if (c->envpos + 1 < len) c->envpos++;
        else c->envpos = 0xFF;
    }
}

static void psg_out(FmChan *c) {
    u8 v = 0, att;
    if (c->env && c->envpos != 0xFF) v = c->env[3 + c->envpos];
    v = (v * (c->vol + 1)) >> 4;
    c->envout = v;
    att = 15 - v;
    if (att != c->lastvol) {
        PSG_W(0x90 | (c->hw << 5) | att);
        c->lastvol = att;
    }
}

/* ------------------------------------------------------------------ events */

static void note_on(FmChan *c, u8 n, u8 legato) {
    c->hit = 15;
    c->note = n;
    if (c->type == CH_DAC) {
        ym(0x80, n, 0);
        c->level = 255;
        c->dec_off = n < fm_sample_count ? fm_samples[n].decay : 8;
        c->on = 1;
        return;
    }
    if (c->type == CH_NOISE) {
        PSG_W(0xE0 | (n & 7));
        c->noisemode = n;
        c->envpos = 0;
        c->on = 1;
        c->level = 255;
        return;
    }
    if (c->porta && c->on) {
        c->target = n * 64;
        legato = 1;
    } else {
        c->pitch = n * 64;
        c->target = c->pitch;
    }
    c->slideacc = 0;
    if (!legato) {
        c->arpphase = 0;
        c->vtimer = 0;
        c->vphase = 0;
    }
    if (c->type == CH_FM) {
        if (c->keyed && !legato) {
            ym(0, 0x28, keycode[c->hw]);
            c->keyed = 0;
        }
        apply_pitch(c);
        if (!c->keyed) {
            ym(0, 0x28, 0xF0 | keycode[c->hw]);
            c->keyed = 1;
            c->level = (c->vol + 1) * 16 - 1;
        }
    } else {
        if (!legato || !c->on) c->envpos = 0;
        apply_pitch(c);
        c->level = 255;
    }
    c->on = 1;
}

static void note_off(FmChan *c) {
    c->on = 0;
    if (c->type == CH_FM && c->keyed) {
        ym(0, 0x28, keycode[c->hw]);
        c->keyed = 0;
    }
}

static void set_ins(FmChan *c, u8 i) {
    c->ins = i;
    if (c->type == CH_FM) fm_load(c);
    else if (c->type == CH_PSG || c->type == CH_NOISE)
        c->env = i < W->npsg ? W->pool + W->env_off[i] : 0;
}

static void chan_row(FmChan *c) {
    if (c->wait == 0xFFFF) return;          /* ended */
    if (c->wait > 1) {
        c->wait--;
        return;
    }
    for (;;) {
        u8 b = rd();
        if (b < 0x80) {
            note_on(c, b, 0);
            c->wait = rd();
            return;
        }
        switch (b) {
        case OP_REST: note_off(c); c->wait = rd(); return;
        case OP_TIE: c->wait = rd(); return;
        case OP_LEGATO: { u8 n = rd(); note_on(c, n, 1); c->wait = rd(); return; }
        case OP_INS: set_ins(c, rd()); break;
        case OP_VOL:
            c->vol = rd();
            if (c->type == CH_FM) fm_tl(c);
            break;
        case OP_PAN:
            c->pan = rd();
            if (c->type == CH_DAC) ym(2, 0xB6, c->pan);
            else if (c->type == CH_FM) ym_ch(c->hw, 0xB4, c->pan | patch(c->ins)[3]);
            break;
        case OP_VIB: c->vdepth = rd(); c->vspeed = rd(); c->vdelay = rd(); break;
        case OP_ARP: c->arp = rd(); break;
        case OP_PORTA: c->porta = rd(); break;
        case OP_DETUNE: c->detune = (s8) rd(); break;
        case OP_LFO: ym(0, 0x22, rd()); break;
        case OP_SLIDE: c->slide = (s8) rd(); break;
        default:                            /* OP_END, OP_JUMP (never in a stream) */
            note_off(c);
            c->wait = 0xFFFF;
            return;
        }
    }
}

static void chan_frame(FmChan *c) {
    if (c->type == CH_FM || c->type == CH_PSG) {
        if (c->porta && c->pitch != c->target) {
            s16 d = c->target - c->pitch, s = c->porta * 4;
            if (d > s) d = s;
            else if (d < -s) d = -s;
            c->pitch += d;
        }
        if (c->slide) c->slideacc += c->slide * 4;
        if (c->arp) c->arpphase = c->arpphase >= 2 ? 0 : c->arpphase + 1;
        if (c->vdepth) {
            if (c->vtimer < c->vdelay) c->vtimer++;
            else c->vphase += c->vspeed;
        }
        apply_pitch(c);
    }
    if (c->type == CH_PSG || c->type == CH_NOISE) {
        psg_env_step(c);
        psg_out(c);
        c->level = c->envout * 17;
    } else {
        u8 d = c->keyed ? c->dec_on : c->dec_off;
        if (c->type == CH_DAC) d = c->dec_off;
        c->level = c->level > d ? c->level - d : 0;
    }
    if (c->hit) c->hit--;
}

void fm_frame(void) {
    u8 i;
    FmWork *w = W;
    if (!w) return;
    refill();
    if (!w->paused && w->frame < w->frames) {
        if (w->row_timer == 0 && w->row < w->rows) {
            for (i = 0; i < FM_NCHAN; i++) chan_row(&w->ch[i]);
            w->row_timer = w->speed[w->speed_idx];
            if (++w->speed_idx >= w->nspeed) w->speed_idx = 0;
            w->row++;
        }
        if (w->row_timer) w->row_timer--;
        w->frame++;
        for (i = 0; i < FM_NCHAN; i++) chan_frame(&w->ch[i]);
        if (w->frame >= w->frames) {        /* the end: let the last notes go */
            for (i = 0; i < FM_NCHAN; i++) note_off(&w->ch[i]);
        }
    } else {
        if (!w->paused && w->frame < w->frames + 60) w->frame++;   /* the release tail counts too, so fm_done() comes true */
        for (i = 0; i < FM_NCHAN; i++) {
            FmChan *c = &w->ch[i];
            c->level = c->level > 12 ? c->level - 12 : 0;
            if (c->type == CH_PSG || c->type == CH_NOISE) {
                if (w->paused) continue;
                psg_env_step(c);            /* release tails after the end */
                psg_out(c);
            }
        }
    }
    q_flush();
}

void fm_pause(u8 on) {
    u8 i;
    if (!W) return;
    W->paused = on;
    for (i = 0; i < FM_NCHAN; i++) {
        FmChan *c = &W->ch[i];
        if (on) {
            if (c->type == CH_FM && c->keyed) {
                ym(0, 0x28, keycode[c->hw]);
                c->keyed = 0;
            }
        } else c->lastvol = 0xFF;           /* PSG volumes are written again */
    }
    if (on) {
        if (W->dac) ym(0x80, 0, 0);         /* sample 0: silence */
        psg_silence();
    }
    q_flush();
}

u8 fm_done(void) { return W && W->frame >= W->frames + 45; }   /* + 3/4 s of release */
u32 fm_elapsed(void) { return W ? (W->frame < W->frames ? W->frame : W->frames) : 0; }
u32 fm_length(void) { return W ? W->frames : 0; }

void fm_levels(u8 *level, u8 bars) {
    u8 i;
    s16 span;
    if (!W) return;
    span = (W->hi - W->lo) * 64;
    if (span < 64) span = 64;
    for (i = 0; i < FM_NCHAN; i++) {
        FmChan *c = &W->ch[i];
        s16 x;
        u8 v = c->level >> 1, k;
        if (!v || W->paused) continue;
        if (c->type == CH_DAC) x = (s16) fm_samples[c->note < fm_sample_count ? c->note : 0].vispos * (bars - 1) / 255;
        else if (c->type == CH_NOISE) x = bars - 1 - (c->noisemode & 3) * 2;
        else x = (s16) ((s32) (c->shown - W->lo * 64) * (bars - 1) / span);
        if (x < 0) x = 0;
        if (x >= bars) x = bars - 1;
        if (c->hit > 10 && v < 120) v += 8;     /* attacks jump */
        for (k = 0; k < 3; k++) {               /* a peak with shoulders */
            u8 vv = k == 0 ? v : k == 1 ? v * 3 / 4 : v / 2;
            if (x - k >= 0 && level[x - k] < vv) level[x - k] = vv;
            if (x + k < bars && level[x + k] < vv) level[x + k] = vv;
        }
    }
}
