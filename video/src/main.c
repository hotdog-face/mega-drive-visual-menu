/* md-video player: streams a clip made by tools/encode.py.
 *
 * Every video frame is a packet in ROM: a header, a list of DMA operations
 * (new 8x8 tiles into free VRAM slots, changed name-table rows into the hidden
 * name table), an optional palette and its slice of PCM audio. The 68000 only
 * kicks off DMA from ROM during blanking (vertical blank plus the letterbox
 * lines, which the horizontal interrupt blanks), then flips the name table
 * and palette on the frame's tick. The Z80 plays the audio (src/z80drv.asm).
 *
 * Large clips use the Sega/SSF mapper: 512 KB bank 0 is fixed (this code,
 * clip header, title card), banks 1..7 hold a sliding window of the stream.
 */
#include "sys.h"
#include "pad.h"
#include "z80syms.h"

#define VDP_DATA16  (*(vu16 *) 0xC00000)
#define VDP_DATA32  (*(vu32 *) 0xC00000)
#define VDP_CTRL16  (*(vu16 *) 0xC00004)
#define VDP_CTRL32  (*(vu32 *) 0xC00004)
#define VDP_HV      (*(vu16 *) 0xC00008)
#define Z80_RAM     ((vu8 *) 0xA00000)
#define Z80_BUSREQ  (*(vu16 *) 0xA11100)
#define Z80_RESET   (*(vu16 *) 0xA11200)
#define SSF_BANK(s) (*(vu8 *) (0xA130F1 + (s) * 2))

#define VRAM_W(a)   ((((u32) 0x4000 | ((a) & 0x3FFF)) << 16) | ((a) >> 14))
#define VRAM_R(a)   ((((u32) ((a) & 0x3FFF)) << 16) | ((a) >> 14))
#define CRAM_W(a)   ((((u32) 0xC000 | ((a) & 0x3FFF)) << 16))
#define VSRAM_W(a)  ((((u32) 0x4000 | ((a) & 0x3FFF)) << 16) | 0x10)

#define NT_A        0xC000
#define NT_B        0xE000
#define SAT         0xF000
#define HSCROLL     0xF400

#define IRQ_OFF()   asm volatile ("move.w #0x2700,%%sr" ::: "cc")
#define IRQ_ON()    asm volatile ("move.w #0x2300,%%sr" ::: "cc")

/* ---------------------------------------------------------------- formats */
#define F_H40       0x0001
#define F_SSF       0x0002
#define F_LETTERBOX 0x0004
#define F_END_TITLE 0x0008
#define F_DEBUG     0x0010
#define F_STREAM    0x0020      /* banks 8+ stream from a file on the SD card */

typedef struct {
    u32 magic;          /* 'MDV2' */
    u16 flags;
    u16 nbanks;         /* ROM size in 512 KB banks */
    u32 nframes;
    u32 first;          /* phys. address of the first frame packet */
    u16 hint_on, hint_off;  /* HINT numbers that switch the display on/off */
    u16 vscroll;
    u16 on_line, off_line;  /* V counter where the picture starts / ends */
    u16 bpl;            /* DMA bytes per blank line (guard) */
    u16 ta_hi, ta_lo;   /* YM2612 timer A */
    u16 title_wait;     /* ticks before the title card starts the clip, 0 = wait */
    u32 title;          /* phys. address of the title card, 0 = none */
    u32 ui;             /* phys. address of the pause overlay */
    u32 total_ticks;
    u16 rate;           /* audio sample rate in Hz (information) */
    u16 spt_num, spt_den;   /* audio samples per tick = num / den */
    u16 img_top, img_h; /* picture position in lines */
    u32 autopilot;      /* test builds: {u16 tick, u16 buttons}..., 0xFFFF;
                         * buttons bit 15: set the held buttons to the low byte */
    u32 seek;           /* phys. address of the seek table (bank 0), 0 = none */
    u16 nseek;
    u32 spath;          /* phys. address of the stream file path (bank 0) */
    u32 chap;           /* phys. address of the chapter table (u32 ticks), 0 = none */
    u16 nchap;
} ClipHdr;

/* Seek point: a frame packet that needs nothing from earlier frames (all its
 * tiles, both name tables and the palette are in it or the next packet). */
typedef struct {
    u32 phys;
    u32 tick;           /* clip time at which the frame is shown */
} SeekEnt;

typedef struct {
    u32 next;           /* next packet, 0 = last frame */
    u16 nops;
    u16 flags;          /* bit 0: palette, bit 1: show name table B */
    u16 ticks;          /* how long this frame stays on screen */
    u16 naud;
    u32 pal;
    u32 aud[2];
    u16 audlen[2];
} FrameHdr;

typedef struct {
    u32 src;
    u16 dst;
    u16 words;
} Op;

#define CLIP ((const ClipHdr *) 0x10000)

/* ---------------------------------------------------------------- globals
 * (all in BSS: .data is not copied to RAM by the start-up code) */
volatile u32 ticks;
volatile u8 vbl_flag, blank_flag;
volatile u16 hint_on, hint_off, reg1_on, reg1_off;
static vu16 dma_cmd;

static u16 flags, reg12;
static u16 map_hi;

static const FrameHdr *fh;      /* frame being uploaded (next to show) */
static u32 fh_phys;
static u16 op_i, op_done;
static u8 upload_done, have_frame, aud_resync, first_swap;
static u32 due;                 /* tick at which the next frame is shown */
static u32 frame_no, shown_no;
static u16 shown_ticks;         /* display length of the frame on screen */
static u8 at_end;
static u16 bright;              /* 0..8 */
static u16 cur_pal[64];
static u32 pos_ticks;           /* playback position (for the pause overlay) */

static u16 stat_late, stat_maxlate;

/* ---------------------------------------------------------------- pad */
static u16 auto_i, auto_held;
static u16 pad_now;             /* buttons held now (with scripted ones) */

/* Newly pressed buttons, plus scripted presses in test builds. Also sets
 * pad_now (a scripted tap counts as held for this one poll). */
static u16 pad_get(void) {
    u16 b = pad_poll(), tap = 0;
    if (CLIP->autopilot) {
        const u16 *a = (const u16 *) CLIP->autopilot + auto_i * 2;
        if (a[0] != 0xFFFF && ticks >= a[0]) {
            if (a[1] & 0x8000) {
                auto_held = a[1] & 0xFF;
            } else {
                b |= a[1];
                tap = a[1];
            }
            auto_i++;
        }
    }
    pad_now = pad_held() | auto_held | tap;
    return b;
}

/* ---------------------------------------------------------------- VDP */
static void set_reg(u16 r, u16 v) { VDP_CTRL16 = 0x8000 | (r << 8) | (v & 0xFF); }

static void wait_vbl(void) {
    vbl_flag = 0;
    while (!vbl_flag);
}

static void vram_fill(u16 addr, u16 val, u16 words) {
    IRQ_OFF();
    VDP_CTRL32 = VRAM_W(addr);
    while (words--) VDP_DATA16 = val;
    IRQ_ON();
}

/* DMA ROM -> VRAM. The source must not cross a 128 KB boundary. */
static void dma_vram(u32 src, u16 dst, u16 words) {
    IRQ_OFF();
    VDP_CTRL16 = 0x9300 | (words & 0xFF);
    VDP_CTRL16 = 0x9400 | (words >> 8);
    src >>= 1;
    VDP_CTRL16 = 0x9500 | (src & 0xFF);
    VDP_CTRL16 = 0x9600 | ((src >> 8) & 0xFF);
    VDP_CTRL16 = 0x9700 | ((src >> 16) & 0x7F);
    VDP_CTRL16 = 0x4000 | (dst & 0x3FFF);
    dma_cmd = 0x80 | (dst >> 14);
    VDP_CTRL16 = dma_cmd;       /* the DMA-starting write comes from RAM */
    IRQ_ON();
}

/* ---------------------------------------------------------------- mapper */
/* Bank b >= 1 always lives in slot (b-1) % 7 + 1 (banks rotate through slots 1..7). */
static u16 slot_for(u16 b) {
    u32 x = b - 1;
    asm ("divu.w #7,%0" : "+d" (x));
    return (x >> 16) + 1;
}

static void map_reset(void) {
    u16 b;
    map_hi = 7;
    if (flags & F_SSF) for (b = 1; b < 8; b++) SSF_BANK(b) = b;
}

/* Keep banks b-1 .. b+5 mapped. */
static void map_ensure(u16 b) {
    while (map_hi < b + 5 && map_hi + 1 < CLIP->nbanks) {
        u16 nb = ++map_hi;
        if (flags & F_SSF) SSF_BANK(slot_for(nb)) = nb;
    }
}

/* After a seek: map banks b-1 .. b+5 from scratch. */
static void map_seek(u16 b) {
    u16 lo = b > 1 ? b - 1 : 1, k;
    map_hi = lo + 6;
    if (map_hi > CLIP->nbanks - 1) map_hi = CLIP->nbanks - 1;
    if (flags & F_SSF) for (k = lo; k <= map_hi; k++) SSF_BANK(slot_for(k)) = k;
}

/* Streamed clips: 128 KB pages; pages 0-3 (bank 0) are fixed, page p >= 4 lives
 * in one of 12 slots at 0x080000-0x1FFFFF (only the first 2 MB: on the PRO the
 * save RAM covers 0x200000+). */
#define PG_FIRST    4
#define PG_SLOTS    12
static u32 pg_addr(u16 p) {
    u32 x = p - PG_FIRST;
    asm ("divu.w #12,%0" : "+d" (x));
    return 0x80000 + ((x >> 16) << 17);
}

static u32 map(u32 phys) {
    if (flags & F_STREAM) {
        u16 p = phys >> 17;
        if (p < PG_FIRST) return phys;
        return pg_addr(p) | (phys & 0x1FFFF);
    }
    {
        u16 b = phys >> 19;
        if (b == 0 || !(flags & F_SSF)) return phys;
        return ((u32) slot_for(b) << 19) | (phys & 0x7FFFF);
    }
}

/* ---------------------------------------------------------------- streaming
 * Mega EverDrive PRO: the clip is a plain 4 MB ROM (bank 0 + banks 1..7) and the
 * whole stream is a file on the SD card. The cart's MCU copies the next banks
 * from the file into the slot of a bank already played, 8 KB at a time, while
 * the picture is being drawn. During a copy the 68000 waits in RAM with
 * interrupts off and the Z80 keeps off the bus (it plays from its ring). */
typedef struct {
    vu8 r0;
    vu8 FIFODATA;
    vu16 FIFOSTAT;
    vu16 SYSSTAT;
    vu16 TIMER;
} Edio;
#define EDIO ((Edio *) 0xA130D0)

static u8 st_on;                /* stream file open */
static u16 ld_hi;               /* pages up to ld_hi are loaded (the last 12 of them valid) */
static u32 ld_off;              /* bytes of page ld_hi+1 loaded so far */
static u16 pg_max;              /* last page of the stream */
static u32 st_fpos;             /* the MCU's file pointer */
static u16 st_cur;              /* bank of the frame being uploaded */
static u16 halt_ram[48];
static u8 st_err, st_dbg, st_stage, st_open, st_why;
static u32 st_rep;

static void ed_wr(const void *d, u16 n) {
    const u8 *p = d;
    while (n--) EDIO->FIFODATA = *p++;
}

static u8 ed_rd(void *d, u16 n) {
    u8 *p = d;
    u32 to = 600000;
    while (n) {
        if (EDIO->FIFOSTAT & 0x7FF) {
            *p++ = EDIO->FIFODATA;
            n--;
        } else if (!--to) {
            return 1;
        }
    }
    return 0;
}

static void ed_cmd(u8 c) {
    u8 b[4];
    b[0] = '+';
    b[1] = '+' ^ 0xFF;
    b[2] = c;
    b[3] = c ^ 0xFF;
    ed_wr(b, 4);
}

static u8 ed_status(void) {
    u16 s = 0;
    ed_cmd(0x10);
    if (ed_rd(&s, 2) || (s & 0xFF00) != 0xA500) return 0xEE;
    return s & 0xFF;
}

/* Copied to RAM: hands the cart bus to the MCU and waits until it is done. */
static void halt_app(void) {
    vu16 s;
    EDIO->SYSSTAT = 2;
    EDIO->FIFODATA = 0;
    for (;;) {
        s = EDIO->SYSSTAT;
        if ((s & 0xFFF8) != (0x55A0 | 8)) continue;
        s = EDIO->SYSSTAT;
        if ((s & 0xFFF8) != 0x55A0) continue;
        if (s & 2) continue;
        break;
    }
}
static void halt_app_end(void) {}

/* File bytes [off, off+len) -> cart memory at addr. Call with IRQs off. */
static u8 st_read(u32 off, u32 addr, u32 len) {
    void (*halt)(void) = (void *) halt_ram;
    if (st_fpos != off) {
        ed_cmd(0xCF);                       /* CMD_F_FPTR */
        ed_wr(&off, 4);
        if (ed_status()) return 1;
    }
    ed_cmd(0xCB);                           /* CMD_F_FRD_MEM */
    ed_wr(&addr, 4);
    ed_wr(&len, 4);
    halt();
    st_fpos = off + len;
    return ed_status() ? 1 : 0;
}

/* Load up to len bytes of the next page to load. */
static void st_load(u32 len) {
    u16 b = ld_hi + 1;
    if (len > 0x20000 - ld_off) len = 0x20000 - ld_off;
    if (st_read(((u32) b << 17) + ld_off, pg_addr(b) + ld_off, len)) {
        st_err++;
        return;
    }
    ld_off += len;
    if (ld_off >= 0x20000) {
        ld_off = 0;
        ld_hi = b;
    }
}

static void z80_dmaflag(u8 on);

/* Blocking: make sure banks up to hi are loaded (seek, start, or a slow card). */
static void st_ensure(u16 hi) {
    u16 tries = 0;
    if (!st_on) return;
    if (hi > pg_max) hi = pg_max;
    if (ld_hi >= hi) return;
    z80_dmaflag(1);
    while (ld_hi < hi && tries < 400) {
        u16 e = st_err;
        IRQ_OFF();
        st_load(0x20000);
        IRQ_ON();
        if (st_err != e) tries++;
    }
    z80_dmaflag(0);
}

/* Page b becomes the one being played: pages b-1.. must still be valid. */
static void st_seek(u16 b) {
    u16 lo_valid = ld_hi >= PG_FIRST + PG_SLOTS ? ld_hi - PG_SLOTS + 1 + (ld_off ? 1 : 0) : PG_FIRST;
    if (!st_on || b < PG_FIRST) return;
    if (b - 1 < lo_valid || b > ld_hi) {
        ld_hi = b - 1;                      /* restart the ring at bank b */
        ld_off = 0;
    }
    st_cur = b;
    st_ensure(b + 1);
}

/* Background: one 16 KB piece while the picture is drawn, up to 9 pages ahead. */
static void st_step(void) {
    u16 want, v, top, bot;
    if (!st_on) return;
    want = (st_cur < PG_FIRST ? PG_FIRST : st_cur) + 9;
    if (want > pg_max) want = pg_max;
    if (ld_hi >= want) return;
    v = VDP_HV >> 8;
    if (hint_off == 0xFFFF) {
        top = 0;
        bot = 0xE0;
    } else {
        top = CLIP->on_line;
        bot = CLIP->off_line;
    }
    st_dbg++;
    if (v < top || v > 0xE0) {          /* still in the blank: wait for the picture */
        u16 n = 0;
        while ((v < top || v > 0xE0) && ++n < 3000) v = VDP_HV >> 8;
    }
    if (v < top || v + 80 > bot) return;
    st_dbg += 0x10;
    z80_dmaflag(1);
    IRQ_OFF();
    st_load(0x4000);
    IRQ_ON();
    z80_dmaflag(0);
}

/* At start: give the game the whole 4 MB as ROM (the save RAM normally covers
 * 0x200000+) and open the stream file. */
static void st_init(void) {
    u8 m = 1;
    const char *path;
    u16 l, i;
    st_stage = 1;
    if (!(flags & F_STREAM) || !CLIP->spath) return;
    st_stage = 2;
    if ((EDIO->SYSSTAT & 0xFFF0) != 0x55A0) return;       /* not an EverDrive PRO */
    st_stage = 3;
    {
        u16 len = (u16) ((u32) halt_app_end - (u32) halt_app);
        const u8 *s = (const u8 *) halt_app;
        u8 *d = (u8 *) halt_ram;
        if (len > sizeof(halt_ram)) return;
        st_stage = 4;
        for (i = 0; i < len; i++) d[i] = s[i];
    }
    IRQ_OFF();
    EDIO->FIFODATA = 0;
    EDIO->FIFODATA = 0;
    while (EDIO->FIFOSTAT & 0x7FF) (void) EDIO->FIFODATA;
    st_stage = 5;
    path = (const char *) CLIP->spath;
    for (l = 0; path[l]; l++);
    ed_cmd(0xC9);                           /* CMD_F_FOPN */
    ed_wr(&m, 1);
    ed_wr(&l, 2);
    ed_wr(path, l);
    st_open = ed_status();
    if (st_open == 0) {
        st_stage = 6;
        st_on = 1;
        st_fpos = 0;
        pg_max = CLIP->nbanks * 4 - 1;
        ld_hi = pg_max < 15 ? pg_max : 15;      /* the 2 MB launcher holds pages 0-15 */
        ld_off = 0;
    }
    IRQ_ON();
}

/* DMA from a physical ROM address, split at 128 KB boundaries. */
static void dma_rom(u32 phys, u16 dst, u16 words) {
    while (words) {
        u32 room = (0x20000 - (phys & 0x1FFFF)) >> 1;
        u16 n = words;
        if (n > room) n = room;
        dma_vram(map(phys), dst, n);
        phys += n * 2;
        dst += n * 2;
        words -= n;
    }
}

/* ---------------------------------------------------------------- Z80 */
static void z80_req(void) {
    Z80_BUSREQ = 0x100;
    while (Z80_BUSREQ & 0x100);
}

static void z80_rel(void) { Z80_BUSREQ = 0; }

extern const u8 z80drv[], z80drv_end[];

static void z80_init(void) {
    const u8 *s = z80drv;
    u16 i, n = z80drv_end - z80drv;
    Z80_RESET = 0x100;
    z80_req();
    for (i = 0; i < 0x2000; i++) Z80_RAM[i] = 0;
    for (i = 0; i < n; i++) Z80_RAM[i] = s[i];
    Z80_RAM[Z80_TAHI] = CLIP->ta_hi;
    Z80_RAM[Z80_TALO] = CLIP->ta_lo;
    Z80_RESET = 0;
    for (i = 0; i < 64; i++) asm volatile ("nop");
    Z80_RESET = 0x100;
    z80_rel();
}

static void z80_dmaflag(u8 on) {
    u16 i;
    z80_req();
    Z80_RAM[Z80_DMAFLAG] = on;
    z80_rel();
    /* Let the Z80 finish a ROM read it may have started just before. */
    if (on) for (i = 0; i < 24; i++) asm volatile ("nop");
}

static void z80_flush(void) {
    u16 n = 0;
    z80_req();
    Z80_RAM[Z80_CMD] = 1;
    z80_rel();
    for (;;) {
        u8 c;
        for (c = 0; c < 50; c++) asm volatile ("nop");
        z80_req();
        c = Z80_RAM[Z80_CMD];
        z80_rel();
        if (!c || ++n > 2000) break;
    }
}

static void aud_push(u32 phys, u16 len) {
    u32 a = map(phys);
    u16 bank = a >> 15, off = 0x8000 | (a & 0x7FFF);
    vu8 *e;
    u8 w;
    if (!len) return;
    z80_req();
    w = Z80_RAM[Z80_QWR];
    e = Z80_RAM + Z80_QUEUE + w * 8;
    e[0] = bank;
    e[1] = bank >> 8;
    e[2] = len;
    e[3] = len >> 8;
    e[4] = off;
    e[5] = off >> 8;
    Z80_RAM[Z80_QWR] = (w + 1) & 15;
    z80_rel();
}

static void aud_push_frame(const FrameHdr *h) {
    u16 i;
    for (i = 0; i < h->naud && i < 2; i++) aud_push(h->aud[i], h->audlen[i]);
}

/* ---------------------------------------------------------------- palette */
static u16 scale_col(u16 c, u16 b) {
    u16 r = (c >> 1) & 7, g = (c >> 5) & 7, bl = (c >> 9) & 7;
    r = (r * b + 4) >> 3;
    g = (g * b + 4) >> 3;
    bl = (bl * b + 4) >> 3;
    return (bl << 9) | (g << 5) | (r << 1);
}

static u16 cram_buf[64];
static u8 cram_dirty;

/* Scale the palette into cram_buf (slow part; do it outside the DMA window). */
static void cram_prepare(void) {
    u16 i;
    if (bright >= 8) for (i = 0; i < 64; i++) cram_buf[i] = cur_pal[i];
    else for (i = 0; i < 64; i++) cram_buf[i] = scale_col(cur_pal[i], bright);
    cram_dirty = 1;
}

static void cram_flush(void) {
    u16 i;
    if (!cram_dirty) return;
    IRQ_OFF();
    VDP_CTRL32 = CRAM_W(0);
    for (i = 0; i < 64; i++) VDP_DATA16 = cram_buf[i];
    IRQ_ON();
    cram_dirty = 0;
}

static void cram_upload(void) {
    cram_prepare();
    cram_flush();
}

static void pal_load(u32 phys) {
    const u16 *p = (const u16 *) map(phys);
    u16 i;
    for (i = 0; i < 64; i++) cur_pal[i] = p[i];
}

/* ---------------------------------------------------------------- display modes */
static void show_nt(u16 nt) {
    IRQ_OFF();
    set_reg(2, nt >> 10);
    set_reg(4, nt >> 13);
    IRQ_ON();
}

/* Letterbox blanking on/off. When off the display stays on all frame. */
static void blanking(u8 on) {
    IRQ_OFF();
    if (on && (flags & F_LETTERBOX)) {
        hint_on = CLIP->hint_on * 8 + 7;    /* V counter of those HINT lines */
        hint_off = CLIP->hint_off * 8 + 7;
        set_reg(10, 7);
        set_reg(0, 0x14);
    } else {
        hint_on = hint_off = 0xFFFF;
        set_reg(0, 0x04);
        VDP_CTRL16 = reg1_on;
    }
    IRQ_ON();
}

static void display(u8 on) {
    IRQ_OFF();
    VDP_CTRL16 = on ? reg1_on : reg1_off;
    IRQ_ON();
}

/* Wait for the start of the next blank period (DMA window). */
static void wait_blank(void) {
    if (hint_off != 0xFFFF) {
        blank_flag = 0;
        while (!blank_flag);
    } else {
        wait_vbl();
    }
}

/* Lines left before the picture starts again (0 = inside the picture).
 * NTSC V28 V counter runs 00-EA then E5-FF, so count the wraps we see. */
static u16 last_v, v_wraps;

static void blank_begin(void) {
    last_v = VDP_HV >> 8;
    v_wraps = 0;
}

static u16 lines_left(void) {
    u16 v = VDP_HV >> 8, on = CLIP->on_line, off = CLIP->off_line;
    if (hint_off == 0xFFFF) {               /* full-height picture: vblank only */
        on = 0;
        off = 0xE0;
    }
    if (v < last_v) v_wraps++;
    last_v = v;
    if (v_wraps == 0) {
        /* 0xE5..0xEA occur twice (before and after the jump): assume after */
        if (v >= 0xE5) return 0x100 - v + on;
        /* the HINT that ends the picture fires on line off-1 */
        return v + 1 >= off ? 262 - v + on : 0;
    }
    if (v_wraps == 1 && v >= 0xE5) return 0x100 - v + on;
    return v < on ? on - v : 0;
}

static void vdp_setup(void) {
    u16 i;
    flags = CLIP->flags;
    reg12 = (flags & F_H40) ? 0x81 : 0x00;
    reg1_on = 0x8174;           /* display, vblank irq, DMA, V28, mode 5 */
    reg1_off = 0x8134;
    hint_on = hint_off = 0xFFFF;
    IRQ_OFF();
    VDP_CTRL16 = reg1_off;
    set_reg(0, 0x04);
    set_reg(2, NT_A >> 10);
    set_reg(3, 0x00);
    set_reg(4, NT_A >> 13);
    set_reg(5, SAT >> 9);
    set_reg(7, 0x00);
    set_reg(10, 0xFF);
    set_reg(11, 0x00);
    set_reg(12, reg12);
    set_reg(13, HSCROLL >> 10);
    set_reg(15, 2);
    set_reg(16, (flags & F_H40) ? 0x01 : 0x00);  /* 64x32 or 32x32 cells */
    set_reg(17, 0);
    set_reg(18, 0);
    IRQ_ON();
    vram_fill(0, 0, 0x8000);
    IRQ_OFF();
    VDP_CTRL32 = CRAM_W(0);
    for (i = 0; i < 64; i++) VDP_DATA16 = 0;
    VDP_CTRL32 = VSRAM_W(0);
    VDP_DATA16 = 0;
    VDP_DATA16 = 0;
    IRQ_ON();
}

static void set_vscroll(u16 v) {
    IRQ_OFF();
    VDP_CTRL32 = VSRAM_W(0);
    VDP_DATA16 = v;
    VDP_DATA16 = v;
    IRQ_ON();
}

/* ---------------------------------------------------------------- playback */
static void frame_open(u32 phys) {
    fh_phys = phys;
    if ((flags & F_STREAM) && !st_on && (phys >> 17) >= 16) {  /* no file: play the 2 MB we have */
        st_why |= 2;
        have_frame = 0;
        upload_done = 0;
        return;
    }
    if (flags & F_SSF) map_ensure(phys >> 19);
    if (st_on) {
        u16 b = phys >> 17;
        if (b < PG_FIRST) st_cur = 0;
        else if (b != st_cur) {
            if (st_cur && b == st_cur + 1) st_cur = b; else st_seek(b);
            st_ensure(st_cur + 1);
        }
    }
    fh = (const FrameHdr *) map(phys);
    op_i = op_done = 0;
    upload_done = fh->nops == 0;
    have_frame = 1;
}

/* 16-bit unsigned divide with the 68000's divu (gcc would call the very slow
 * libgcc __divsi3, which cost ~9 lines per DMA op). */
static inline u16 divu16(u16 a, u16 b) {
    u32 x = a;
    asm ("divu.w %1,%0" : "+d" (x) : "dmi" (b));
    return (u16) x;
}

static void dma_ops(u8 unlimited) {
    const Op *ops = (const Op *) (fh + 1);
    u16 bpl = CLIP->bpl;
    while (op_i < fh->nops) {
        const Op *op = &ops[op_i];
        u16 n = op->words - op_done;
        if (!op->words) {
            op_i++;
            continue;
        }
        if (n > 512) n = 512;
        if (!unlimited) {
            u16 need = divu16(n * 2, bpl) + 3;
            if (lines_left() < need) return;
        }
        dma_vram(map(op->src) + op_done * 2, op->dst + op_done * 2, n);
        op_done += n;
        if (op_done == op->words) {
            op_i++;
            op_done = 0;
        }
    }
    upload_done = 1;
}

static void play_reset(void) {
    blanking(0);
    display(0);
    z80_flush();
    vram_fill(NT_A, 0, (flags & F_H40) ? 2048 : 1024);
    vram_fill(NT_B, 0, (flags & F_H40) ? 2048 : 1024);
    vram_fill(0, 0, 16);                    /* tile 0 = backdrop */
    vram_fill(SAT, 0, 4);
    set_vscroll(CLIP->vscroll);
    IRQ_OFF();
    set_reg(12, reg12);
    IRQ_ON();
    if (flags & F_SSF) map_reset();
    frame_open(CLIP->first);
    dma_ops(1);                             /* first frame: display is off */
    frame_no = 0;
    at_end = 0;
    aud_resync = 1;
    first_swap = 1;
    pos_ticks = 0;
    stat_late = stat_maxlate = 0;
    due = ticks + 1;
}

/* Put the uploaded frame on screen and open the next packet. */
static void dbg_backdrop(u16 c) {
    IRQ_OFF();
    VDP_CTRL32 = CRAM_W(0);
    VDP_DATA16 = c;
    IRQ_ON();
}

static void swap_frame(void) {
    const FrameHdr *h = fh;
    if (h->flags & 1) {
        pal_load(h->pal);
        cram_upload();
    }
    show_nt((h->flags & 2) ? NT_B : NT_A);
    if (first_swap) {
        first_swap = 0;
        display(1);
        blanking(1);
    }
    if (aud_resync) {
        aud_resync = 0;
        aud_push_frame(h);
    }
    if ((s32) (ticks - due) > 0) {
        u32 l = ticks - due;
        stat_late++;
        if (l > stat_maxlate) stat_maxlate = l;
        if (flags & F_DEBUG) dbg_backdrop(0x000E);     /* red border = late swap */
    } else if (flags & F_DEBUG) {
        dbg_backdrop(0);
    }
    shown_no = frame_no;
    shown_ticks = h->ticks;
    due += h->ticks;
    if (h->next) {
        frame_open(h->next);
        if (have_frame) {
            frame_no++;
            aud_push_frame(fh);
        }
    } else {
        st_why |= 1;
        have_frame = 0;
        upload_done = 0;
    }
}

/* ---------------------------------------------------------------- fades */
static void fade_to(u16 target, u16 step_ticks) {
    while (bright != target) {
        u16 t;
        bright += bright < target ? 1 : -1;
        wait_vbl();
        cram_upload();
        for (t = 1; t < step_ticks; t++) wait_vbl();
    }
}

/* ---------------------------------------------------------------- title card */
typedef struct {
    u16 ntiles, w, h, pulse;
    u16 pal[64];
    /* u16 map[w*h]; tiles follow */
} TitleHdr;

static void title_load(void) {
    const TitleHdr *t = (const TitleHdr *) map(CLIP->title);
    const u16 *m = (const u16 *) (t + 1);
    u16 pw = (flags & F_H40) ? 64 : 32;
    u16 r, c, i;
    u32 tiles = CLIP->title + sizeof(TitleHdr) + t->w * t->h * 2;
    display(0);
    blanking(0);
    set_vscroll(0);
    vram_fill(NT_A, 0, (flags & F_H40) ? 2048 : 1024);
    vram_fill(SAT, 0, 4);
    dma_rom(tiles, 32, t->ntiles * 16);
    for (r = 0; r < t->h; r++) {
        IRQ_OFF();
        VDP_CTRL32 = VRAM_W(NT_A + r * pw * 2);
        for (c = 0; c < t->w; c++) VDP_DATA16 = *m++;
        IRQ_ON();
    }
    for (i = 0; i < 64; i++) cur_pal[i] = t->pal[i];
    show_nt(NT_A);
    bright = 0;
    cram_upload();
    wait_vbl();
    display(1);
}

static const u8 pulse_tab[32] = {
    8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 7, 7, 6, 6, 5, 5,
    4, 4, 4, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 8, 8, 8
};

/* Show the title card; returns when the clip should start. */
static void title_run(void) {
    const TitleHdr *t;
    u32 start;
    u16 phase = 0;
    if (!CLIP->title) return;
    title_load();
    t = (const TitleHdr *) map(CLIP->title);
    fade_to(8, 2);
    start = ticks;
    pad_poll();
    for (;;) {
        u16 p, i;
        wait_vbl();
        if (pad_get() & (PAD_START | PAD_A | PAD_B | PAD_C)) break;
        if (CLIP->title_wait && ticks - start >= CLIP->title_wait) break;
        if (t->pulse < 4) {
            p = pulse_tab[(phase >> 2) & 31];
            phase++;
            IRQ_OFF();
            VDP_CTRL32 = CRAM_W(t->pulse * 32);
            for (i = 0; i < 16; i++) VDP_DATA16 = scale_col(cur_pal[t->pulse * 16 + i], p);
            IRQ_ON();
        }
    }
    fade_to(0, 2);
}

/* ---------------------------------------------------------------- pause overlay
 * The clip's palette 0 always holds black at index 1 and white at index 15, so
 * the overlay sprites can use them. Sprite tiles borrow VRAM slots the frame on
 * screen does not use; their old contents (cached video tiles) are restored. */
typedef struct {
    s16 x, y;
    u16 size;           /* VDP sprite size bits: (w-1)<<2 | (h-1) */
    u16 tile;           /* first tile within the overlay tile data */
} UiSprite;

typedef struct {
    u16 nspr, ntiles;
    s16 time_x, time_y; /* dynamic "0:00 / 0:00" text, 12 glyph cells */
    s16 bar_x, bar_y;
    u16 bar_tiles;      /* progress bar width in tiles (multiple of 4) */
    u16 glyph_ofs;      /* tile index of glyph ' ' then '0'..'9', ':', '/', '-', 'L','U','D' */
    u16 big_ofs;        /* 8x16 seek glyphs "0123456789+-s<> ", 2 tiles each */
    s16 osd_bar_x, osd_bar_y;   /* seek overlay: progress bar (inside the picture) */
    u16 osd_bar_tiles;  /* multiple of 4, at most 32 */
    s16 osd_time_x, osd_time_y; /* "0:09 / 0:24", left aligned */
    s16 osd_ind_y, osd_ind_xl, osd_ind_xr;  /* "<< -10s" / ">> +10s", centred */
    /* UiSprite spr[nspr]; tiles[ntiles] */
} UiHdr;

#define UI_MAX_ALLOC 32
#define UI_MAX_TILES 192
static u16 ui_at[UI_MAX_ALLOC], ui_n[UI_MAX_ALLOC];   /* borrowed VRAM tile runs */
static u16 ui_nalloc, ui_ntiles;
static u8 ui_saved[UI_MAX_TILES * 32];
static u8 used_map[256];            /* 2048-bit map of tiles on screen */
static u16 cur_nt;                  /* name table on screen */

static void ui_mark_used(void) {
    u16 pw = (flags & F_H40) ? 64 : 32;
    u16 cols = (flags & F_H40) ? 40 : 32;
    u16 r, c, t;
    memset(used_map, 0, sizeof(used_map));
    used_map[0] |= 1;
    for (r = 0; r < 28; r++) {
        IRQ_OFF();
        VDP_CTRL32 = VRAM_R(cur_nt + r * pw * 2);
        for (c = 0; c < cols; c++) {
            t = VDP_DATA16 & 0x7FF;
            used_map[t >> 3] |= 1 << (t & 7);
        }
        IRQ_ON();
    }
    /* name tables, sprite table and scroll table are never free */
    for (t = 0; t < 2048; t++) {
        u16 a = t * 32;
        if ((a >= NT_A && a < NT_A + ((flags & F_H40) ? 0x1000 : 0x800)) ||
            (a >= NT_B && a < NT_B + ((flags & F_H40) ? 0x1000 : 0x800)) ||
            (a >= SAT && a < SAT + 0x280) || (a >= HSCROLL && a < HSCROLL + 0x20))
            used_map[t >> 3] |= 1 << (t & 7);
    }
}

static u8 tile_used(u16 t) { return (used_map[t >> 3] >> (t & 7)) & 1; }

/* Borrow n consecutive free tiles; returns the first tile or 0. Its current
 * contents (cached video tiles) are saved for ui_hide(). */
static void vram_read(u16 addr, u8 *dst, u16 bytes);
static u16 ui_alloc(u16 n) {
    u16 t, run = 0;
    if (ui_nalloc >= UI_MAX_ALLOC || ui_ntiles + n > UI_MAX_TILES) return 0;
    for (t = 1; t < 2048; t++) {
        if (tile_used(t)) {
            run = 0;
            continue;
        }
        if (++run == n) {
            u16 first = t - n + 1, k;
            for (k = first; k <= t; k++) used_map[k >> 3] |= 1 << (k & 7);
            vram_read(first * 32, ui_saved + ui_ntiles * 32, n * 32);
            ui_at[ui_nalloc] = first;
            ui_n[ui_nalloc++] = n;
            ui_ntiles += n;
            return first;
        }
    }
    return 0;
}

static void vram_read(u16 addr, u8 *dst, u16 bytes) {
    u16 *d = (u16 *) dst;
    IRQ_OFF();
    VDP_CTRL32 = VRAM_R(addr);
    for (bytes >>= 1; bytes; bytes--) *d++ = VDP_DATA16;
    IRQ_ON();
}

static void vram_write(u16 addr, const void *src, u16 bytes) {
    const u16 *s = src;
    IRQ_OFF();
    VDP_CTRL32 = VRAM_W(addr);
    for (bytes >>= 1; bytes; bytes--) VDP_DATA16 = *s++;
    IRQ_ON();
}

static const char glyph_chars[] = " 0123456789:/-LUD";

static u16 glyph_of(char ch) {
    u16 i;
    for (i = 0; glyph_chars[i]; i++) if (glyph_chars[i] == ch) return i;
    return 0;
}

static char *put_num(char *p, u32 v, u16 minw) {
    char tmp[10];
    u16 n = 0;
    do { tmp[n++] = '0' + v % 10; v /= 10; } while (v);
    while (n < minw) tmp[n++] = '0';
    while (n) *p++ = tmp[--n];
    return p;
}

static char *put_time_r(char *p, u32 t, u16 round) {
    u32 s = (t * 1001 + round) / 60000; /* ticks -> seconds (59.94 Hz approx.) */
    p = put_num(p, s / 60, 1);
    *p++ = ':';
    return put_num(p, s % 60, 2);
}

static char *put_time(char *p, u32 t) { return put_time_r(p, t, 0); }

/* The clip length is rounded (a 59.98 s clip says 1:00, like its title card). */
static char *put_total(char *p) { return put_time_r(p, CLIP->total_ticks, 30000); }

static u16 spr_count;

static void spr_add(s16 x, s16 y, u16 size, u16 tile) {
    u16 e[4];
    e[0] = y + 128;
    e[1] = (size << 8) | (spr_count + 1);
    e[2] = 0x8000 | tile;               /* high priority, palette 0 */
    e[3] = x + 128;
    vram_write(SAT + spr_count * 8, e, 8);
    spr_count++;
}

static void ui_show(void) {
    const UiHdr *u;
    const UiSprite *sp;
    u32 tiles_phys;
    u16 i, ntext;
    char text[24], *p;
    if (!CLIP->ui) return;
    u = (const UiHdr *) map(CLIP->ui);
    sp = (const UiSprite *) (u + 1);
    tiles_phys = CLIP->ui + sizeof(UiHdr) + u->nspr * sizeof(UiSprite);

    ui_mark_used();
    ui_nalloc = ui_ntiles = 0;
    spr_count = 0;

    /* static sprites */
    for (i = 0; i < u->nspr; i++) {
        u16 n = (((sp[i].size >> 2) & 3) + 1) * ((sp[i].size & 3) + 1);
        u16 at = ui_alloc(n);
        if (!at) break;
        dma_rom(tiles_phys + sp[i].tile * 32, at * 32, n * 16);
        spr_add(sp[i].x, sp[i].y, sp[i].size, at);
    }

    /* time / debug text, 4 glyphs per sprite */
    p = text;
    if (flags & F_DEBUG) {
        *p++ = 'L';
        p = put_num(p, stat_late, 1);
        *p++ = ' ';
        *p++ = 'D';
        p = put_num(p, stat_maxlate, 1);
    } else {
        p = put_time(p, pos_ticks);
        *p++ = ' ';
        *p++ = '/';
        *p++ = ' ';
        p = put_total(p);
    }
    while ((p - text) & 3) *p++ = ' ';
    ntext = p - text;
    for (i = 0; i < ntext; i += 4) {
        u16 k, at = ui_alloc(4);
        if (!at) break;
        for (k = 0; k < 4; k++) {
            u16 gi = glyph_of(text[i + k]);
            dma_rom(tiles_phys + (u->glyph_ofs + gi) * 32, (at + k) * 32, 16);
        }
        spr_add(u->time_x - ntext * 4 + i * 8, u->time_y, 3 << 2, at);
    }

    /* progress bar */
    if (u->bar_tiles) {
        u32 fill = CLIP->total_ticks ? (pos_ticks * u->bar_tiles * 8) / CLIP->total_ticks : 0;
        u16 t;
        for (t = 0; t < u->bar_tiles; t += 4) {
            u16 k;
            u32 tile[8 * 4];
            u16 at = ui_alloc(4);
            if (!at) break;
            for (k = 0; k < 4; k++) {
                u16 x0 = (t + k) * 8, row;
                u32 line = 0, px;
                for (px = 0; px < 8; px++) {
                    u16 x = x0 + px;
                    u16 c = x < fill ? 15 : 1;
                    line = (line << 4) | c;
                }
                for (row = 0; row < 8; row++) tile[k * 8 + row] = (row >= 3 && row <= 4) ? line : 0;
            }
            vram_write(at * 32, tile, 128);
            spr_add(u->bar_x + t * 8, u->bar_y, 3 << 2, at);
        }
    }
    if (spr_count) {
        /* terminate the sprite list */
        u16 e = (spr_count - 1) * 8 + 2;
        u16 v;
        IRQ_OFF();
        VDP_CTRL32 = VRAM_R(SAT + e);
        v = VDP_DATA16;
        IRQ_ON();
        v &= 0xFF00;
        vram_write(SAT + e, &v, 2);
    }
}

static void ui_hide(void) {
    u16 i;
    vram_fill(SAT, 0, 4);
    u16 n = 0;
    for (i = 0; i < ui_nalloc; i++) {
        vram_write(ui_at[i] * 32, ui_saved + n * 32, ui_n[i] * 32);
        n += ui_n[i];
    }
    ui_nalloc = ui_ntiles = 0;
}


/* ---------------------------------------------------------------- seek overlay
 * While playing, LEFT/RIGHT show a progress bar, the time and a "+10s" style
 * indicator as sprites inside the bottom of the picture. The encoder keeps
 * OSD_TILES VRAM tiles free of video for them, so they can be drawn while the
 * stream keeps uploading. Colours: palette 0 index 1 (black) and 15 (white). */
#define OSD_TILES   64
#define OSD_BASE    (NT_A / 32 - OSD_TILES)
#define OSD_BAR     OSD_BASE            /* up to 32 tiles */
#define OSD_TIME    (OSD_BASE + 32)     /* 16 small glyph cells */
#define OSD_IND     (OSD_BASE + 48)     /* 8 big glyphs, 2 tiles each */

#define SEEK_STEP   599                 /* 10 s in ticks */
#define TAP_WAIT    24                  /* jump 0.4 s after the last tap */
#define HOLD_SCRUB  20                  /* held this long (ticks): scrub */
#define OSD_KEEP    90                  /* overlay stays 1.5 s after a jump */

static u8 osd_on, osd_ind_n;
static u32 osd_until;
static u16 osd_bar_px;                  /* knob position drawn, 0xFFFF = none */
static char osd_time_s[16], osd_ind_s[8];
static u32 bar_full[8], bar_track[8];

static u8 sk_active, sk_scrub;
static s8 sk_dir;
static s32 sk_acc;
static u32 sk_base, sk_target, sk_deadline;
static u16 sk_hold;

static const UiHdr *ui_hdr(void) { return (const UiHdr *) map(CLIP->ui); }

static u32 ui_tiles(const UiHdr *u) {
    return CLIP->ui + sizeof(UiHdr) + u->nspr * sizeof(UiSprite);
}

/* VRAM writes in 32-byte pieces, so the letterbox HINT is never held off
 * for more than about a line. */
static void vram_write_ch(u16 addr, const void *src, u16 bytes) {
    const u8 *s = src;
    while (bytes) {
        u16 n = bytes > 32 ? 32 : bytes;
        vram_write(addr, s, n);
        addr += n;
        s += n;
        bytes -= n;
    }
}

/* One progress bar tile: grey (dithered) track, white filled part with a
 * black outline, and a 5 px knob at pixel 'fill'. */
static void bar_tile(s16 x0, s16 fill, u32 *out) {
    u16 row, px;
    for (row = 0; row < 8; row++) {
        u32 line = 0;
        for (px = 0; px < 8; px++) {
            s16 x = x0 + px, d = x - fill;
            u16 c = 0;
            if (d < 0) d = -d;
            if (d <= 2) c = (row >= 1 && row <= 6) ? 15 : 1;
            else if (d == 3) c = 1;
            else if (x < fill) c = (row == 3 || row == 4) ? 15 : (row == 2 || row == 5) ? 1 : 0;
            else if (row == 3 || row == 4) c = ((x + row) & 1) ? 15 : 1;
            line = (line << 4) | c;
        }
        out[row] = line;
    }
}

static void osd_bar(u32 pos) {
    const UiHdr *u = ui_hdr();
    u16 n = u->osd_bar_tiles, w = n * 8, k, k0 = 0, k1 = n;
    u16 fill = CLIP->total_ticks ? (pos * w) / CLIP->total_ticks : 0;
    u32 t[8];
    if (fill > w) fill = w;
    if (osd_bar_px != 0xFFFF) {
        u16 a = osd_bar_px < fill ? osd_bar_px : fill;
        u16 b = osd_bar_px < fill ? fill : osd_bar_px;
        if (a == b) return;
        k0 = a >= 4 ? (a - 4) >> 3 : 0;
        k1 = ((b + 4) >> 3) + 1;
        if (k1 > n) k1 = n;
    }
    for (k = k0; k < k1; k++) {
        s16 x0 = k * 8;
        const u32 *src;
        if (x0 + 11 <= (s16) fill) src = bar_full;
        else if (x0 >= (s16) fill + 4) src = bar_track;
        else {
            bar_tile(x0, fill, t);
            src = t;
        }
        vram_write((OSD_BAR + k) * 32, src, 32);
    }
    osd_bar_px = fill;
}

/* "m:ss / m:ss" in small glyphs; only changed cells are rewritten. */
static void osd_time(u32 pos) {
    const UiHdr *u = ui_hdr();
    u32 tiles = ui_tiles(u);
    char text[16], *p = text;
    u16 i;
    p = put_time(p, pos);
    *p++ = ' ';
    *p++ = '/';
    *p++ = ' ';
    p = put_total(p);
    while (p < text + 16) *p++ = ' ';
    for (i = 0; i < 16; i++) {
        if (text[i] == osd_time_s[i]) continue;
        osd_time_s[i] = text[i];
        vram_write((OSD_TIME + i) * 32, (const void *) map(tiles + (u->glyph_ofs + glyph_of(text[i])) * 32), 32);
    }
}

static const char big_chars[] = "0123456789+-s<> ";

static u16 big_of(char ch) {
    u16 i;
    for (i = 0; big_chars[i]; i++) if (big_chars[i] == ch) return i;
    return 15;
}

static void osd_sat(void);

/* Indicator: ">> +20s", "<< -10s", or just ">>" / "<<" while scrubbing. */
static void osd_ind(s8 dir, s32 acc, u8 scrub) {
    const UiHdr *u = ui_hdr();
    u32 tiles = ui_tiles(u);
    char text[8], *p = text;
    u16 i, n;
    if (dir) {
        *p++ = dir > 0 ? '>' : '<';
        *p++ = dir > 0 ? '>' : '<';
        if (!scrub) {
            u32 s = (u32) (acc < 0 ? -acc : acc);
            s = (s * 1001 + 30000) / 60000;
            if (s < 1000) *p++ = ' ';
            *p++ = acc < 0 ? '-' : '+';
            p = put_num(p, s > 9999 ? 9999 : s, 1);
            *p++ = 's';
        }
    }
    n = p - text;
    while (p < text + 8) *p++ = ' ';
    for (i = 0; i < 8; i++) {
        if (text[i] == osd_ind_s[i]) continue;
        osd_ind_s[i] = text[i];
        vram_write((OSD_IND + i * 2) * 32, (const void *) map(tiles + (u->big_ofs + big_of(text[i]) * 2) * 32), 64);
    }
    if (n != osd_ind_n) {
        osd_ind_n = n;
        osd_sat();
    }
}

static s8 osd_ind_dir;

static void osd_sat(void) {
    const UiHdr *u = ui_hdr();
    u16 e[4 * 16], n = 0, k;
    for (k = 0; k < u->osd_bar_tiles; k += 4, n++) {
        e[n * 4] = u->osd_bar_y + 128;
        e[n * 4 + 1] = 3 << 10;
        e[n * 4 + 2] = 0x8000 | (OSD_BAR + k);
        e[n * 4 + 3] = u->osd_bar_x + k * 8 + 128;
    }
    for (k = 0; k < 16; k += 4, n++) {
        e[n * 4] = u->osd_time_y + 128;
        e[n * 4 + 1] = 3 << 10;
        e[n * 4 + 2] = 0x8000 | (OSD_TIME + k);
        e[n * 4 + 3] = u->osd_time_x + k * 8 + 128;
    }
    if (osd_ind_n) {
        s16 xc = osd_ind_dir < 0 ? u->osd_ind_xl : u->osd_ind_xr;
        s16 x = xc - osd_ind_n * 4;
        for (k = 0; k < osd_ind_n; k += 4, n++) {
            e[n * 4] = u->osd_ind_y + 128;
            e[n * 4 + 1] = ((3 << 2) | 1) << 8;
            e[n * 4 + 2] = 0x8000 | (OSD_IND + k * 2);
            e[n * 4 + 3] = x + k * 8 + 128;
        }
    }
    for (k = 0; k + 1 < n; k++) e[k * 4 + 1] |= k + 1;
    vram_write_ch(SAT, e, n * 8);
}

static void osd_show(u32 pos) {
    u16 i;
    if (osd_on || !CLIP->ui) return;
    osd_on = 1;
    osd_bar_px = 0xFFFF;
    for (i = 0; i < 16; i++) osd_time_s[i] = 0;
    for (i = 0; i < 8; i++) osd_ind_s[i] = 0;
    osd_ind_n = 0;
    osd_ind_dir = 0;
    osd_bar(pos);
    osd_time(pos);
    osd_ind(0, 0, 0);
    osd_sat();
}

static void osd_hide(void) {
    if (!osd_on) return;
    osd_on = 0;
    vram_fill(SAT, 0, 4);
}

static void osd_update(u32 pos, s8 dir, s32 acc, u8 scrub) {
    if (!osd_on) osd_show(pos);
    if (!osd_on) return;
    osd_bar(pos);
    osd_time(pos);
    if (dir != osd_ind_dir) {
        osd_ind_dir = dir;
        osd_ind_n = 0xFF;               /* force a sprite table rewrite */
    }
    osd_ind(dir, acc, scrub);
}

/* Clip time of the picture on screen now. */
static u32 pos_now(void) {
    u32 p = pos_ticks - shown_ticks;
    if (shown_ticks) {
        s32 el = (s32) (ticks - (due - shown_ticks));
        if (el > 0) p += el > shown_ticks ? shown_ticks : el;
    }
    return p;
}

/* Jump to clip time 'target': start at the last seek point at or before it,
 * then decode (upload, don't show) the frames up to the one on screen at
 * 'target'. The display is off meanwhile, so DMA runs at full speed; 5 s of
 * stream takes about a quarter of a second. */
static void seek_to(u32 target) {
    const SeekEnt *st = (const SeekEnt *) map(CLIP->seek);
    u16 i = 0, n = CLIP->nseek;
    u32 pos;
    if (!n) return;
    while (i + 1 < n && st[i + 1].tick <= target) i++;
    blanking(0);                        /* (this turns the display on...) */
    display(0);                         /* ...so switch it off after */
    z80_flush();
    if (flags & F_SSF) map_seek(st[i].phys >> 19);
    frame_open(st[i].phys);
    pos = st[i].tick;
    for (;;) {
        display(0);
        dma_ops(1);
        if (fh->flags & 1) pal_load(fh->pal);
        if (!fh->next || pos + fh->ticks > target) break;
        pos += fh->ticks;
        frame_open(fh->next);
        if (!have_frame) break;
    }
    upload_done = 1;
    bright = 8;
    cram_upload();
    frame_no = 0;
    at_end = 0;
    aud_resync = 1;
    first_swap = 1;
    pos_ticks = pos;
    shown_ticks = 0;
    due = ticks + 1;
}

/* LEFT/RIGHT handling while playing: taps add +-10 s and jump 0.4 s after
 * the last one; holding scrubs (picture frozen, audio off) and jumps on
 * release. */
static void seek_step(u16 press) {
    u32 total = CLIP->total_ticks;
    s32 t;
    if (!CLIP->nseek || !CLIP->ui) return;
    if ((press & (PAD_LEFT | PAD_RIGHT)) && !sk_scrub) {
        s8 d = (press & PAD_RIGHT) ? 1 : -1;
        if (!sk_active || (d > 0) != (sk_acc > 0)) {
            sk_base = pos_now();
            sk_acc = 0;
        }
        sk_active = 1;
        sk_acc += d * SEEK_STEP;
        sk_dir = d;
        sk_hold = 0;
        sk_deadline = ticks + TAP_WAIT;
    }
    if (!sk_active) {
        if (osd_on) {
            if ((s32) (ticks - osd_until) >= 0) osd_hide();
            else osd_update(pos_now(), 0, 0, 0);
        }
        return;
    }
    if (pad_now & (sk_dir > 0 ? PAD_RIGHT : PAD_LEFT)) {
        sk_hold++;
        if (sk_hold >= HOLD_SCRUB) {
            u16 speed = 6 + (sk_hold - HOLD_SCRUB) / 3;
            u16 cap = total / 150;
            if (cap < 10) cap = 10;
            if (speed > cap) speed = cap;
            if (!sk_scrub) {
                sk_scrub = 1;
                z80_flush();
                sk_base = sk_target;
                sk_acc = 0;
            }
            sk_acc += sk_dir * speed;
        }
        sk_deadline = ticks + (sk_scrub ? 4 : TAP_WAIT);
    }
    t = (s32) sk_base + sk_acc;
    if (t < 0) t = 0;
    if (t > (s32) total - 1) t = total - 1;
    sk_target = t;
    if ((s32) (ticks - sk_deadline) >= 0) {
        sk_active = sk_scrub = 0;
        osd_update(sk_target, 0, 0, 0);
        seek_to(sk_target);
        osd_until = ticks + OSD_KEEP;
        return;
    }
    osd_update(sk_target, sk_dir, sk_acc, sk_scrub);
}

/* Playlists: C = next chapter, B = start of this one (or the one before it
 * when under 3 s in). */
static void chapter_jump(s8 d) {
    const u32 *ct = (const u32 *) map(CLIP->chap);
    u16 i, n = CLIP->nchap;
    u32 now = pos_now(), target;
    if (!CLIP->chap || n < 2 || !CLIP->nseek) return;
    if (d > 0) {
        for (i = 0; i < n && ct[i] <= now + 30; i++);
        if (i >= n) return;
        target = ct[i];
    } else {
        u32 back = now > 3 * 60 ? now - 3 * 60 : 0;
        for (i = n; i > 0 && ct[i - 1] > back; i--);
        target = i ? ct[i - 1] : 0;
    }
    sk_active = sk_scrub = 0;
    if (CLIP->ui) osd_update(target, 0, 0, 0);
    seek_to(target);
    if (CLIP->ui) osd_until = ticks + OSD_KEEP;
}

static void seek_cancel(void) {
    sk_active = sk_scrub = 0;
    osd_hide();
}

/* ---------------------------------------------------------------- main */
enum { ST_PLAY, ST_PAUSE };

static u32 pause_since;
static u8 pause_dark;

static void pause_on(void) {
    pause_since = ticks;
    pause_dark = 0;
    seek_cancel();
    z80_flush();
    blanking(0);
    IRQ_OFF();
    set_reg(12, reg12 | 0x08);  /* shadow: dims the picture */
    IRQ_ON();
    ui_show();
}

static void pause_off(void) {
    if (pause_dark) {
        pause_dark = 0;
        display(1);
    }
    ui_hide();
    IRQ_OFF();
    set_reg(12, reg12);
    IRQ_ON();
    blanking(1);
    aud_resync = 1;
    /* the frame on screen keeps its remaining time */
    due = ticks + 1;
}

void main(void) {
    u8 state = ST_PLAY;
    u16 dirs_prev = 0;

    if (CLIP->magic != 0x4D445632) {      /* 'MDV2' */
        for (;;);
    }
    vdp_setup();
    pad_init();
    st_init();
    z80_init();
    IRQ_ON();
    bright = 8;
    bar_tile(0, 1000, bar_full);
    bar_tile(0, -100, bar_track);

restart_title:
    seek_cancel();
    title_run();
restart:
    seek_cancel();
    bright = 0;
    play_reset();
    cur_nt = NT_A;
    state = ST_PLAY;

    for (;;) {
        u16 pad, press;
        wait_blank();
        if (state == ST_PLAY) {
            blank_begin();
            cram_flush();
            if (!sk_scrub) {            /* scrubbing freezes the picture */
                z80_dmaflag(1);
                if (have_frame && upload_done && (s32) (ticks - due) >= 0) {
                    cur_nt = (fh->flags & 2) ? NT_B : NT_A;
                    swap_frame();
                    pos_ticks += shown_ticks;
                } else if (!have_frame && !at_end && (s32) (ticks - due) >= 0) {
                    at_end = 1;
                }
                if (have_frame && !upload_done) dma_ops(0);
                z80_dmaflag(0);
            }
            /* fade in over the first frames (palette applied next blank) */
            if (bright < 8 && !first_swap) {
                bright++;
                cram_prepare();
            }
            if (at_end) {
                st_why |= 8;
                seek_cancel();
                fade_to(0, 2);
                if (flags & F_END_TITLE) goto restart_title;
                goto restart;
            }
        }
        st_step();
        if ((flags & F_DEBUG) && st_stage > 1 && ticks - st_rep > 60) {   /* USB status report, once a second */
            u8 r[20];
            u16 l = 20;
            st_rep = ticks;
            r[0] = 'S'; r[1] = 'T'; r[2] = 'R'; r[3] = st_open;
            r[4] = ld_hi >> 8; r[5] = ld_hi; r[6] = st_cur >> 8; r[7] = st_cur;
            r[8] = ld_off >> 16; r[9] = ld_off >> 8;
            r[10] = frame_no >> 8; r[11] = frame_no; r[12] = fh_phys >> 24; r[13] = fh_phys >> 16; r[14] = fh_phys >> 8; r[15] = fh_phys;
r[16] = st_err; r[17] = st_dbg;
            r[18] = st_why; r[19] = st_err;
            IRQ_OFF();
            ed_cmd(0x22);
            ed_wr(&l, 2);
            ed_wr(r, 20);
            IRQ_ON();
        }
        pad = pad_get();
        if (state == ST_PAUSE) {
            /* a paused picture goes dark after 2 minutes (the CRT); any button wakes it */
            if (!pause_dark && ticks - pause_since > 120 * 60) {
                pause_dark = 1;
                display(0);
            } else if (pause_dark && (pad || pad_now)) {
                pause_dark = 0;
                pause_since = ticks;
                display(1);
                pad = 0;
                dirs_prev = pad_now & (PAD_LEFT | PAD_RIGHT);
                continue;
            }
        }
        press = pad_now & (PAD_LEFT | PAD_RIGHT);
        {
            u16 p = press & ~dirs_prev;
            dirs_prev = press;
            press = p;
        }
        if (pad & PAD_A) {
            st_why |= 4;
            if (state == ST_PAUSE) ui_hide();
            seek_cancel();
            fade_to(0, 1);
            goto restart;
        }
        if ((pad & (PAD_B | PAD_C)) && state == ST_PLAY && CLIP->nchap > 1) {
            chapter_jump((pad & PAD_C) ? 1 : -1);
            continue;
        }
        if (pad & PAD_START) {
            if (state == ST_PLAY) {
                state = ST_PAUSE;
                pause_on();
            } else {
                pause_off();
                state = ST_PLAY;
            }
        } else if (state == ST_PAUSE && press) {
            pause_off();                /* LEFT/RIGHT on the pause card: resume and seek */
            state = ST_PLAY;
        }
        if (state == ST_PLAY) seek_step(press);
    }
}
