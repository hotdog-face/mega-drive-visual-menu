/* Built-in fake SD card, so the menu can be tried in an emulator. */
#include "dbg.h"
#include "fs.h"
#include "demo_data.h"

static u16 dir_count;

u8 fs_init(void) {
    return 0;
}

const u8 *fs_backend_name(void) {
    return (const u8 *) "DEMO";
}

static u8 str_eq(const u8 *a, const u8 *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

/* byte order compare (demo_entries are sorted by parent, demo_files by path: tools/mkdemo.py).
 * A linear search over the 1800 files of the real-card copy cost ~80 ms per lookup and made
 * every cursor move and theme animation crawl (playtest 2026-12-17). */
static s16 str_cmp(const u8 *a, const u8 *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (s16) *a - (s16) *b;
}

static s16 file_find(const u8 *path) {
    s16 lo = 0, hi = (s16) demo_file_count - 1;
    while (lo <= hi) {
        s16 mid = (lo + hi) >> 1, c = str_cmp((const u8 *) demo_files[mid].path, path);
        if (!c) return mid;
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

/* ------------------------------------------------ the art blob (playtest build only)
 * tools/mkdemo.py --blob puts the theme art after the code, from ROM 4 MB on, compressed with
 * tools/lzw2.py. The header says "SEGA SSF" so the emulator gives us Sega's mapper: the top
 * 512 KB window (0x380000) shows any 512 KB bank of the ROM; the code stays below it. */
#define WIN 0x380000UL
static u8 cur_bank;         /* 0 = not set yet (no initialiser: .data is in ROM here) */
static const u8 *bp, *bend;

static void blob_seek(u32 off) {
    u8 bank = off >> 19;
    if (bank != cur_bank) {
        *(vu8 *) 0xA130FF = bank;
        cur_bank = bank;
    }
    bp = (const u8 *) (WIN + (off & 0x7FFFF));
    bend = (const u8 *) (WIN + 0x80000);
}

static u8 blob_byte(void) {
    if (bp == bend) blob_seek((u32) (cur_bank + 1) << 19);
    return *bp++;
}

static u16 ext_len(u16 n) {
    u8 b;
    if (n == 15) do { b = blob_byte(); n += b; } while (b == 255);
    return n;
}

static struct {
    u16 lit, mat, off, rp;
    u8 tok, have_tok;
    u8 ring[2048];          /* the last 2 KB written: tools/lzw2.py WINDOW */
} lz;

/* len bytes of the open blob stream into dst. Tokens are parsed inline (the old
 * per-token lz_next call cost ~390 cycles a byte: 6 frames per 2 KB slice, which
 * froze the pad for 6 frames on every picture load, speed pass 2026-12-17). */
static void lz_read(u8 *dst, u16 len) {
    u8 *const ring = lz.ring, *const rend = lz.ring + 2048;
    u8 *w = ring + (lz.rp & 2047);                   /* ring write pointer */
    const u8 *src = bp, *end = bend;
    u16 lit = lz.lit, mat = lz.mat, off = lz.off, n;
    u8 tok = lz.tok, have = lz.have_tok, b;
#define GB(v) do { if (src == end) { blob_seek((u32) (cur_bank + 1) << 19); src = bp; end = bend; } (v) = *src++; } while (0)
    while (len) {
        if (lit) {
            u32 left = end - src;                        /* bytes left in the bank window */
            if (!left) { blob_seek((u32) (cur_bank + 1) << 19); src = bp; end = bend; left = end - src; }
            n = lit < len ? lit : len;
            if (n > left) n = left;
            lit -= n;
            len -= n;
            do {
                u8 c = *src++;
                *dst++ = c;
                *w++ = c;
                if (w == rend) w = ring;
            } while (--n);
            continue;
        }
        if (mat) {
            const u8 *f = ring + ((u16) ((w - ring) - off) & 2047);
            n = mat < len ? mat : len;
            mat -= n;
            len -= n;
            do {
                u8 c = *f++;
                if (f == rend) f = ring;
                *dst++ = c;
                *w++ = c;
                if (w == rend) w = ring;
            } while (--n);
            continue;
        }
        if (have) {                                      /* this token's literals are done: its match */
            u16 m = tok & 15;
            if (m == 15) do { GB(b); m += b; } while (b == 255);
            mat = m + 3;
            GB(b);
            off = b << 8;
            GB(b);
            off = (off | b) + 1;
            have = 0;
            continue;
        }
        GB(tok);
        lit = tok >> 4;
        if (lit == 15) do { GB(b); lit += b; } while (b == 255);
        have = 1;
    }
#undef GB
    bp = src;
    bend = end;
    lz.rp = w - ring;
    lz.lit = lit;
    lz.mat = mat;
    lz.off = off;
    lz.tok = tok;
    lz.have_tok = have;
}

/* A whole blob file into dst (it is its own history), leaving an open stream where it was. */
static u8 blob_read(const DemoFile *f, u8 *dst, u16 max, u16 *len) {
    const u8 *keep_bp = bp, *keep_end = bend;
    u8 keep_bank = cur_bank;
    u16 n = 0, lit, mat, off;
    u8 tok;
    if (f->len > max) return 0x53;
    blob_seek(f->blob);
    while (n < f->len) {
        tok = blob_byte();
        lit = ext_len(tok >> 4);
        while (lit-- && n < f->len) dst[n++] = blob_byte();
        if (n >= f->len) break;
        mat = ext_len(tok & 15) + 3;
        off = blob_byte() << 8;
        off = (off | blob_byte()) + 1;
        while (mat-- && n < f->len) { dst[n] = dst[n - off]; n++; }
    }
    *len = n;
    if (keep_bank != cur_bank) {
        *(vu8 *) 0xA130FF = keep_bank;
        cur_bank = keep_bank;
    }
    bp = keep_bp;
    bend = keep_end;
    return 0;
}

static u16 shown[256];

u8 fs_open_dir(const u8 *path, u16 *count) {
    u16 i, j;
    u8 k, cue = 0, at_root = path[0] == '/' && path[1] == 0;
    s16 lo = 0, hi = (s16) demo_entry_count;
    dir_count = 0;
    while (lo < hi) {                       /* first entry whose parent >= path */
        s16 mid = (lo + hi) >> 1;
        if (str_cmp((const u8 *) demo_entries[mid].parent, path) < 0) lo = mid + 1; else hi = mid;
    }
    for (i = lo; i < demo_entry_count && str_eq((const u8 *) demo_entries[i].parent, path); i++) {
        {
            k = fs_shown((const u8 *) demo_entries[i].name, demo_entries[i].is_dir, at_root);
            if (k == 3) { cue = 1; k = 1; }
            if (k && dir_count < 256) shown[dir_count++] = i | (k == 2 ? 0x8000 : 0);
        }
    }
    for (i = j = 0; i < dir_count; i++) {
        if (!(shown[i] & 0x8000)) shown[j++] = shown[i];
        else if (!cue) shown[j++] = shown[i] & 0x7FFF;
    }
    *count = dir_count = j;
    return 0;
}

u8 fs_get_entry(u16 index, Entry *e) {
    const DemoEntry *d;
    if (index >= dir_count) return 0x50;
    d = &demo_entries[shown[index]];
    str_copy(e->name, (const u8 *) d->name, NAME_MAX + 1);
    e->is_dir = d->is_dir;
    return 0;
}

/* Written files live in RAM until reset (Favorites, Recently played, settings). */
#define RAMF 4
static u8 ramf_path[RAMF][40], ramf_data[RAMF][2600];
static u16 ramf_len[RAMF];

static s16 ramf_find(const u8 *path) {
    u16 i;
    for (i = 0; i < RAMF; i++) if (ramf_path[i][0] && str_eq(ramf_path[i], path)) return i;
    return -1;
}

u8 fs_write_file(const u8 *path, const u8 *src, u16 len) {
    s16 i = ramf_find(path);
    if (i < 0) for (i = 0; i < RAMF && ramf_path[i][0]; i++) ;
    if (i >= RAMF || len > sizeof (ramf_data[0]) || str_len(path) >= 40) return 0x52;
    str_copy(ramf_path[i], path, 40);
    memcpy(ramf_data[i], src, len);
    ramf_len[i] = len;
    return 0;
}

u8 fs_read_file(const u8 *path, u8 *dst, u16 max, u16 *len) {
    u16 i;
    s16 r = ramf_find(path);
    if (r >= 0) {
        *len = ramf_len[r] < max ? ramf_len[r] : max;
        memcpy(dst, ramf_data[r], *len);
        return 0;
    }
    if ((r = file_find(path)) >= 0) {
        i = r;
        if (!demo_files[i].data) return blob_read(&demo_files[i], dst, max, len);
        {
            u16 n = demo_files[i].len < max ? demo_files[i].len : max;
            memcpy(dst, demo_files[i].data, n);
            *len = n;
            return 0;
        }
    }
    return 0x51; /* not found */
}

u8 fs_read_at(const u8 *path, u32 off, void *dst, u16 len) {
    s16 i = file_find(path);
    if (i >= 0 && !demo_files[i].data) return 0x53;     /* art in the blob: streamed only */
    if (i >= 0) {
        {
            if (off >= demo_files[i].len) return 0x53;
            if (off + len > demo_files[i].len) {        /* past the end: the rest reads as zeros */
                memset(dst, 0, len);
                len = demo_files[i].len - off;
            }
            memcpy(dst, demo_files[i].data + off, len);
            return 0;
        }
    }
    return 0x51;
}

static const u8 *sdata;
static u32 slen, spos;

u8 fs_stream_open(const u8 *path, u32 *size) {
    s16 i = file_find(path);
    if (i >= 0) {
        {
            sdata = demo_files[i].data;
            slen = demo_files[i].len;
            spos = 0;
            if (!sdata) {                               /* compressed in the blob */
                lz.lit = lz.mat = 0;
                lz.have_tok = 0;
                lz.rp = 0;
                blob_seek(demo_files[i].blob);
            }
            *size = slen;
            return 0;
        }
    }
    return 0x51;
}

u8 fs_stream_read(void *dst, u16 len) {
    if (spos + len > slen) return 0x53;
    if (!sdata) {
        lz_read(dst, len);
        spos += len;
        return 0;
    }
    memcpy(dst, sdata + spos, len);
    spos += len;
    return 0;
}

void fs_stream_close(void) {
    sdata = 0;
}



u8 fs_write_at(const u8 *path, u32 off, const void *src, u16 len) {
    (void) path; (void) off; (void) src; (void) len;
    return 0;
}

u8 fs_append(const u8 *path, const void *src, u16 len) {
    (void) path; (void) src; (void) len;
    return 0;
}

/* The demo's files are in ROM: pretend, so the menu's side of a delete can be tried. */
u8 fs_delete(const u8 *path) {
    (void) path;
    return 0;
}

/* The emulator can't start another cartridge, so the playtest launcher (Playtest Menu.command) runs
 * BlastEm under its debugger with a breakpoint on host_launch that prints d0: the CRC32 of the card
 * path. The launcher finds the file with that path on the Mac, closes the menu, plays the game or
 * video in its own window, then opens the menu again. */
void __attribute__((noinline)) host_launch(void) {
    __asm__ volatile ("" ::: "memory");
}

extern u32 crc32(const u8 *p, u16 n);

u8 fs_launch(const u8 *path) {
    u32 c = crc32(path, str_len(path));
    __asm__ volatile ("move.l %0,%%d0\n\tjsr host_launch" :: "g" (c) : "d0", "d1", "a0", "a1", "memory");
    return 0x53;    /* nothing started here: "Preview: games only start on the cart" */
}

/* The emulator build has no USB link. */
void dbg(const char *s) { (void) s; }
void dbg_hex(const char *label, u32 v) { (void) label; (void) v; }
#include "pad.h"
/* Emulator autopilot: make demo AUTO="..." presses one button every 20 frames:
 * U D L R A B C S(tart), H = C held long; '.' waits 20 frames;
 * u d l r = hold that direction 60 frames; a digit n = n*2 frames between keys from then on. */
#ifndef DEMO_THEME
#define DEMO_THEME 0xFF
#endif
#ifndef AUTOPILOT
#define AUTOPILOT ""
#endif
static u16 ap_hold, ap_wait, ap_gap;
u8 ap_reset;                    /* 'Z': MEASURE stats start over here */
static u16 ap_pos;
static const char ap_script[] = AUTOPILOT;
/* 1 when the autopilot script has run out (MEASURE builds report then). */
u8 autopilot_done(void) { return ap_pos >= sizeof (ap_script) - 1 && !ap_hold; }
u16 usb_poll(void) {
    static u16 frame;          /* zeroed BSS: no initialised data needed */
    if (frame < 90) { frame++; return 0; }
    if (ap_hold) {             /* a direction held down (auto-repeat) */
        if (--ap_hold == 0) pad_force = 0;
        return 0;
    }
    if (ap_wait) { ap_wait--; return 0; }
    if (ap_pos >= sizeof (ap_script) - 1) return 0;
    ap_wait = (ap_gap ? ap_gap : 20) - 1;
    switch (ap_script[ap_pos++]) {
    case 'U': return PAD_UP;
    case 'D': return PAD_DOWN;
    case 'L': return PAD_LEFT;
    case 'R': return PAD_RIGHT;
    case 'A': return PAD_A;
    case 'B': return PAD_B;
    case 'C': return PAD_C;
    case 'S': return PAD_START;
    case 'H': return PAD_HOLDC;      /* C held: delete */
    case 'Z': ap_reset = 1; ap_wait = 0; return 0;
    case 'u': pad_force = PAD_UP; ap_hold = 60; return 0;      /* held ~1 s */
    case 'd': pad_force = PAD_DOWN; ap_hold = 60; return 0;
    case 'l': pad_force = PAD_LEFT; ap_hold = 60; return 0;
    case 'r': pad_force = PAD_RIGHT; ap_hold = 60; return 0;
    default:
        if (ap_script[ap_pos - 1] >= '1' && ap_script[ap_pos - 1] <= '9') {
            ap_gap = (ap_script[ap_pos - 1] - '0') * 2;           /* frames between keys */
            ap_wait = 0;
        }
        return 0;
    }
}

/* The demo build has no cart: stand-ins for launch.c. */
#include "launch.h"
const u8 *launch_note;
void fs_flush(void) {}
void vlog(const char *ev, const u8 *detail, const u8 *hx, u16 nhx) { (void) ev; (void) detail; (void) hx; (void) nhx; }
u8 launch_classic(void) { return 1; }
u8 launch_writeback(const u8 **game) { *game = 0; return 0; }

/* ---- save states: tools/demosaves.py appends real .SAV files at ROM 0x300000:
 * "VMSV", u16 count, then 128-byte records (path[112], u32 at, u32 size, u16 date, u16 time). */
#define SAVES ((const u8 *) 0x300000)
static s16 save_find(const u8 *path) {
    u16 n, i;
    if (SAVES[0] != 'V' || SAVES[1] != 'M' || SAVES[2] != 'S' || SAVES[3] != 'V') return -1;
    n = (SAVES[4] << 8) | SAVES[5];
    for (i = 0; i < n; i++) if (str_eq(SAVES + 8 + i * 128, path)) return (s16) i;
    return -1;
}
static u32 rd32(const u8 *p) { return ((u32) p[0] << 24) | ((u32) p[1] << 16) | ((u32) p[2] << 8) | p[3]; }

u8 fs_info(const u8 *path, u32 *size, u16 *date, u16 *time) {
    s16 k = save_find(path);
    const u8 *r;
    if (k < 0) return 1;
    r = SAVES + 8 + k * 128 + 112;
    *size = rd32(r + 4);
    *date = (r[8] << 8) | r[9];
    *time = (r[10] << 8) | r[11];
    return 0;
}

u8 fs_map(const u8 *path, const u8 **base) {
    s16 k = save_find(path);
    if (k < 0) return 1;
    *base = (const u8 *) rd32(SAVES + 8 + k * 128 + 112);
    return 0;
}

void fs_peek(const u8 *base, u32 off, void *dst, u16 len) { memcpy(dst, base + off, len); }

u8 fs_copy(const u8 *src, const u8 *dst) {
    (void) src; (void) dst;
    return 0;                       /* the demo card can't hold them */
}

u8 fs_theme_override(void) { return DEMO_THEME; }

u8 fs_clock(u32 *minutes) {
    *minutes = 0;
    return 1;                       /* no clock in emulators */
}
