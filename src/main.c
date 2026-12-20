/* Visual Menu for the Mega EverDrive Pro: the browser core.
 *
 * The core owns the folder, the cursor, details and picture loading, saves,
 * launching and the Settings screen. What the screen looks like is up to the
 * current theme (th_*.c): Broadcast (default), Shapes or Sticker.
 */
#include "ui.h"
#include "theme_common.h"
#include "vdp.h"
#include "pad.h"
#include "retro.h"
#include "dbg.h"
#include "launch.h"
#include "resume.h"

u8 path[PATH_MAX] __attribute__((aligned(4)));
u16 count, cursor, top, view_rows;  /* no initialisers: .data sits in ROM */
Entry rows[ROWS_MAX];
Entry cur;
u8 cur_fav;
u8 saver_idx;
static const u16 saver_frames[4] = {0, 30 * 60, 120 * 60, 300 * 60};
static const char *const saver_names[4] = {"Off", "30 seconds", "2 minutes", "5 minutes"};
void (*vblank_hook)(void);
void (*vblank_once)(void);
Meta meta;
u8 meta_ok;
Vma vma;
u8 scratch[8192] __attribute__((aligned(4)));
u8 theme_idx;
const Theme *const themes[4] = {&th_broadcast, &th_shapes, &th_sticker, &th_blackbox};

static const Theme *T;
static u16 cursor_stack[16];
static u8 depth;
static u8 root_extra;               /* Recently/Favorites rows when we left the root */
static u16 rest_wait;
static u16 frame_no, bseq_t;           /* B x5 opens the calibration patterns */
static u8 bseq_n;
extern u8 pat_mode, pat_level, pat_area;
static u8 tmp_path[PATH_MAX] __attribute__((aligned(4)));
static u8 name_path[PATH_MAX] __attribute__((aligned(4)));

/* ---- response measurement (EXTRA=-DMEASURE demo builds; see HANDOFF.md 2026-12-17 speed)
 * The line interrupt counts real frames (m_ticks, sega.s HBL). For every input
 * that changes the selection: frames from the pad read until the highlight
 * (ui_ready bit 0) and the title (bit 1) are on screen, and how many menu loop
 * passes took longer than one frame. Shown as a toast when the autopilot ends. */
volatile u16 m_ticks;
u8 ui_ready;                        /* themes: 1 highlight final, 2 title final */
#ifdef MEASURE
u8 autopilot_done(void);
extern u8 ap_reset;
static u16 m_prof[8];
static u16 m_poll, m_t0, m_last, m_n, m_cn, m_tn, m_cmax, m_tmax, m_omax, m_on, m_iter, m_lost, m_end;
static u32 m_csum, m_tsum;
static u8 m_wait;
static void m_init(void) {
    *(vu16 *) 0xC00004 = 0x8AC8;                /* line interrupt every 201 lines: once a frame */
    *(vu16 *) 0xC00004 = 0x8014;                /* line interrupt on */
}
static void m_sel(void) {
    if (m_wait) m_lost++;
    m_t0 = m_poll;
    m_wait = 3;
    m_n++;
}
static void m_frame(void) {
    u16 now = m_ticks, dt = now - m_last;
    m_last = now;
    if (ap_reset) {
        ap_reset = 0;
        m_n = m_cn = m_tn = m_cmax = m_tmax = m_omax = m_on = m_lost = m_wait = 0;
        m_csum = m_tsum = 0;
        memset(m_prof, 0, sizeof (m_prof));
        m_iter = 5;
        return;
    }
    if (m_iter++ > 4) { if (dt > 1) m_on++; if (dt > m_omax) m_omax = dt; }
    if ((m_wait & 1) && (ui_ready & 1)) { dt = now - m_t0; m_csum += dt; m_cn++; if (dt > m_cmax) m_cmax = dt; m_wait &= ~1; }
    if ((m_wait & 2) && (ui_ready & 2)) { dt = now - m_t0; m_tsum += dt; m_tn++; if (dt > m_tmax) m_tmax = dt; m_wait &= ~2; }
}
static u8 *m_num(u8 *o, u32 v) {
    u8 t[10], n = 0;
    do { t[n++] = '0' + v % 10; v /= 10; } while (v);
    while (n) *o++ = t[--n];
    return o;
}
static void m_report(void) {
    u8 b[48], *o = b;
    if (!autopilot_done() || ++m_end < 30) return;
    if (m_end > 30 && (m_end & 63)) return;
    *o++ = 'C'; o = m_num(o, m_cn ? m_csum * 10 / m_cn : 0); *o++ = '/'; o = m_num(o, m_cmax);
    *o++ = ' '; *o++ = 'T'; o = m_num(o, m_tn ? m_tsum * 10 / m_tn : 0); *o++ = '/'; o = m_num(o, m_tmax);
    *o++ = ' '; *o++ = 'O'; o = m_num(o, m_on); *o++ = '/'; o = m_num(o, m_omax);
    *o++ = ' '; *o++ = 'n'; o = m_num(o, m_n); *o++ = 'L'; o = m_num(o, m_lost);
    if (m_end & 64) {                       /* every other report: the slowest slots, frames x10 */
        u8 i;
        o = b;
        *o++ = 'P';
        for (i = 0; i < 8; i++) { *o++ = ' '; o = m_num(o, m_prof[i] * 10 / 262); }
    }
    *o = 0;
    toast(b);
}
/* time in scanlines (262 a frame), for finding what is slow: m_prof[i] = most lines spent in slot i */
static u32 m_lines(void) {
    u16 t, v;
    do {                                    /* not near the line interrupt: which side of it is unclear */
        t = m_ticks;
        v = *(vu8 *) 0xC00008;
        v = v <= 0xEA ? v : v - 0xE5 + 235;
    } while (t != m_ticks || (v >= 197 && v <= 205));
    return (u32) t * 262 + (v >= 201 ? v - 201 : v + 61);
}
u32 m_t_start(void) { return m_lines(); }
void m_t_end(u8 i, u32 t0) { u32 d = m_lines() - t0; if (d > 65535) d = 65535; if (d > m_prof[i]) m_prof[i] = d; }
#define M_POLL()    (m_poll = m_ticks)
#define M_SEL()     m_sel()
#define M_FRAME()   m_frame()
#define M_REPORT()  m_report()
#define M_INIT()    m_init()
#else
#define M_POLL()
#define M_SEL()
#define M_FRAME()
#define M_REPORT()
#define M_INIT()
#endif

#define SETTINGS_FILE "/VMENU/SETTINGS.BIN"

/* ================================================================== names */

static u16 ext_pos(const u8 *name) {
    u16 n = str_len(name), i = n;
    while (i > 0) {
        i--;
        if (name[i] == '.') return i;
        if (name[i] == '/') break;
    }
    return n;
}

static void clean_name2(const Entry *e, u8 *out, u16 max);

void clean_name(const Entry *e, u8 *out, u16 max) {
    if (e->kind == LIST_CONT && max > 12) {             /* "Continue: Sonic the Hedgehog" */
        memcpy(out, "Continue: ", 10);
        clean_name2(e, out + 10, max - 10);
        return;
    }
    clean_name2(e, out, max);
}

static void clean_name2(const Entry *e, u8 *out, u16 max) {
    u16 n = e->is_dir ? str_len(e->name) : ext_pos(e->name), i;
    for (i = 0; i + 1 < n; i++) {
        if (e->name[i] == ' ' && (e->name[i + 1] == '(' || e->name[i + 1] == '[')) {
            n = i;
            break;
        }
    }
    /* "Legend of Zelda, The" -> "The Legend of Zelda" */
    if (n > 5 && e->name[n - 5] == ',' && e->name[n - 4] == ' ' && e->name[n - 3] == 'T'
            && e->name[n - 2] == 'h' && e->name[n - 1] == 'e' && max > n) {
        memcpy(out, "The ", 4);
        memcpy(out + 4, e->name, n - 5);
        out[n - 1] = 0;
        return;
    }
    /* "001 Sonic" list numbering in curated folders */
    i = 0;
    while (i < 3 && e->name[i] >= '0' && e->name[i] <= '9') i++;
    if (i && i < n && e->name[i] == ' ' && !e->is_dir) {
        n -= i + 1;
        if (n >= max) n = max - 1;
        memcpy(out, e->name + i + 1, n);
        out[n] = 0;
        return;
    }
    if (n >= max) n = max - 1;
    memcpy(out, e->name, n);
    out[n] = 0;
}

void name_tags(const Entry *e, u8 *out, u16 max) {
    u16 n = e->is_dir ? str_len(e->name) : ext_pos(e->name), i, start = n;
    for (i = 0; i + 1 < n; i++) {
        if (e->name[i] == ' ' && (e->name[i + 1] == '(' || e->name[i + 1] == '[')) {
            start = i + 1;
            break;
        }
    }
    n -= start;
    if (n >= max) n = max - 1;
    memcpy(out, e->name + start, n);
    out[n] = 0;
}

const u8 *folder_name(void) {
    const u8 *name = path;
    u16 i;
    if (path[0] == LIST_PATH) return path + 2;          /* Recently played / Favorites */
    for (i = 0; path[i]; i++) {
        if (path[i] == '/') name = path + i + 1;
    }
    return *name ? name : (const u8 *) "Library";
}

void upper(u8 *s) {
    for (; *s; s++) {
        if (*s >= 'a' && *s <= 'z') *s -= 32;
    }
}

static void join_path(u8 *out, const u8 *dir, const u8 *name) {
    str_copy(out, dir, PATH_MAX);
    if (!(dir[0] == '/' && dir[1] == 0)) str_append(out, (const u8 *) "/", PATH_MAX);
    str_append(out, name, PATH_MAX);
}

/* The full card path of a game entry (its own folder may differ from `path`). */
static void entry_full(const Entry *e, u8 *out) {
    if (e->link[0] == '/') {
        join_path(out, e->link, e->name);
    } else if (e->link[0]) {
        join_path(name_path, path, e->link);
        join_path(out, name_path, e->name);
    } else {
        join_path(out, path, e->name);
    }
}

u8 entry_is_fav(const Entry *e) {
    static u8 full[PATH_MAX];
    if (e->is_dir || !e->name[0]) return 0;
    entry_full(e, full);
    return list_is_fav(full);
}

u32 crc32(const u8 *p, u16 n) {
    u32 c = 0xFFFFFFFF;
    u8 k;
    while (n--) {
        c ^= *p++;
        for (k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320 & -(c & 1));
    }
    return ~c;
}

/* /VMENU/<kind>/<h>/<CRC32 of the name without extension>.VMA */
static void art_path(const char *kind, u8 *out) {
    static const char hex[] = "0123456789ABCDEF";
    u8 name[NAME_MAX + 1], h[12], sub[4];
    u32 crc;
    s16 i;
    str_copy(name, cur.name, sizeof (name));
    if (cur.kind && list_first_name(cur.kind, name, sizeof (name)))
        name[ext_pos(name)] = 0;        /* Recently played / Favorites: their first game's art */
    else if (!cur.is_dir) name[ext_pos(name)] = 0;
    crc = crc32(name, str_len(name));
    for (i = 7; i >= 0; i--) {
        h[i] = hex[crc & 15];
        crc >>= 4;
    }
    h[8] = 0;
    str_copy(out, (const u8 *) "/VMENU/", PATH_MAX);
    str_append(out, (const u8 *) kind, PATH_MAX);
    sub[0] = '/';
    sub[1] = h[0];
    sub[2] = '/';
    sub[3] = 0;
    str_append(out, sub, PATH_MAX);
    str_append(out, h, PATH_MAX);
    str_append(out, (const u8 *) ".VMA", PATH_MAX);
}

/* ================================================================== details */

static void meta_load(void) {
    meta_ok = 0;
    memset(&meta, 0, sizeof (meta));
    if (!count || cur.is_dir) return;
    art_path("META", tmp_path);
    meta_ok = !meta_read(tmp_path);
}

u8 meta_read(const u8 *file) {
    u8 buf[80];
    u16 len, p;
    memset(&meta, 0, sizeof (meta));
    if (fs_read_file(file, buf, sizeof (buf), &len) || len < 16 || !str_starts(buf, (const u8 *) "VMM1"))
        return 1;
    meta.year = (buf[4] << 8) | buf[5];
    meta.players = buf[6];
    meta.rating = buf[7];
    meta.keys[0] = (buf[8] << 8) | buf[9];
    meta.keys[1] = (buf[10] << 8) | buf[11];
    meta.keys[2] = (buf[12] << 8) | buf[13];
    p = 14;
    if (buf[p] < 32 && p + 1 + buf[p] <= len) {
        memcpy(meta.dev, buf + p + 1, buf[p]);
        meta.dev[buf[p]] = 0;
        p += 1 + buf[p];
    }
    if (p < len && buf[p] < 32 && p + 1 + buf[p] <= len) {
        memcpy(meta.genre, buf + p + 1, buf[p]);
        meta.genre[buf[p]] = 0;
    }
    return 0;
}

/* ================================================================== pictures */

u8 vma_open(const char *kind) {
    vma_close();
    if (!count) return 1;
    art_path(kind, tmp_path);
    return vma_open_path(tmp_path);
}

/* ---- time left in this frame, for loading in pieces without freezing the pad.
 * The main loop starts at the blank (frame_end returns at line 224). */
#define LOAD_LINES  196             /* stop starting new pieces after this many lines */
static u16 frame_mark;

static u16 frame_used(void) {
    u8 v = *(vu8 *) 0xC00008;
    u16 l = v <= 0xEA ? v : v - 0xE5 + 235;     /* 0..261 */
    return l >= 224 ? l - 224 : l + 38;
}

/* 1 while this frame has time for another piece of loading (false once the
 * frame has run over, so a late frame never loads more). */
u8 load_time(void) {
    u16 u = frame_used();
    if (u < frame_mark || u >= LOAD_LINES) { frame_mark = 0xFFFF; return 0; }
    frame_mark = u;
    return 1;
}

static u16 vma_map_at, vma_map_len;   /* map bytes read so far / in all */

/* Opens a picture: header and colours now, the map and tiles in pieces
 * (vma_map_step, vma_step / vma_read). */
u8 vma_open_path(const u8 *file) {
    u8 hdr[8];
    u32 size;
    u16 maplen;
    vma_close();
    if (fs_stream_open(file, &size)) return 1;
    if (fs_stream_read(hdr, 8) || !str_starts(hdr, (const u8 *) "VMA1")) goto fail;
    vma.w = hdr[4];
    vma.h = hdr[5];
    vma.npal = hdr[6];
    vma.sparse = hdr[7];
    maplen = vma.w * vma.h * 2;
    if (vma.w > 40 || vma.h > 28 || size < 104 + maplen) goto fail;
    if (fs_stream_read(vma.pal, 96)) goto fail;
    vma_map_at = 0;
    vma_map_len = maplen;
    vma.ntiles = (size - 104 - maplen) / 32;
    vma.sent = 0;
    vma.open = 1;
    return 0;
fail:
    fs_stream_close();
    return 1;
}

/* Reads the next piece of the map; 1 when the map is all in. */
u8 vma_map_step(void) {
    u16 n;
    if (vma_map_at >= vma_map_len) return 1;
    if (!vma.open) return 0;
    n = vma_map_len - vma_map_at;
    if (n > 512) n = 512;
    if (fs_stream_read((u8 *) vma.map + vma_map_at, n)) { vma_close(); return 0; }
    vma_map_at += n;
    return vma_map_at >= vma_map_len;
}

/* Loads pieces (map, then 16 tiles at a time) while the frame has time, at
 * least one piece a call; 1 when the picture is in (or failed). */
u8 vma_step(u16 tile, u16 max_tiles) {
    u16 n;
    do {
        if (!vma.open) return 1;
        if (vma_map_at < vma_map_len) {
            vma_map_step();
            continue;
        }
        n = vma.ntiles - vma.sent;
        if (n > 16) n = 16;
        if (vma.sent + n > max_tiles) n = vma.sent < max_tiles ? max_tiles - vma.sent : 0;
        if (n) {
            if (fs_stream_read(scratch, n * 32)) {
                dbg_hex("read fail at", vma.sent);
                vma_close();
                return 1;
            }
            vdp_write_vram((tile + vma.sent) * 32, scratch, n * 32);
            vma.sent += n;
        }
        if (!n || vma.sent >= vma.ntiles) {
            vma_close();
            return 1;
        }
    } while (load_time());
    return 0;
}

/* After vma_step says done: 1 if the picture really is all in. The reader is
 * shared: moving the cursor, Settings or the screensaver close it mid-load, and
 * a half-loaded picture shows tiles of older ones (scrambled art). */
u8 vma_complete(u16 max_tiles) {
    u16 n = vma.ntiles < max_tiles ? vma.ntiles : max_tiles;
    return vma.w && n && vma.sent >= n;
}

/* The next up to `max` (and 16) tiles into scratch[]; 0 at the end. The map
 * must be in first (vma_map_step). */
u16 vma_read(u16 max) {
    u16 n;
    if (!vma.open || vma_map_at < vma_map_len) return 0;
    n = vma.ntiles - vma.sent;
    if (n > 16) n = 16;
    if (n > max) n = max;
    if (!n || fs_stream_read(scratch, n * 32)) {
        vma_close();
        return 0;
    }
    vma.sent += n;
    if (vma.sent >= vma.ntiles) vma_close();
    return n;
}

void vma_close(void) {
    if (vma.open) fs_stream_close();
    vma.open = 0;
}

#define VDP_DATA16  (*(vu16 *) 0xC00000)
#define VDP_CTRL32  (*(vu32 *) 0xC00004)
#define VRAM_WR(a)  ((0x4000 | ((a) & 0x3FFF)) << 16 | ((a) >> 14))

void plane_put(u16 plane, s16 x, s16 y, u16 add, u16 blank, u8 (*prio)(s16 tx, s16 ty)) {
    u16 tx, ty;
    for (ty = 0; ty < vma.h; ty++) {
        if (y + ty < 0 || y + ty >= 32) continue;
        VDP_CTRL32 = VRAM_WR(plane + ((y + ty) * 64 + x) * 2);
        for (tx = 0; tx < vma.w; tx++) {
            u16 m = vma.map[ty * vma.w + tx], e;
            if (vma.sparse && !m) e = blank;
            else e = m + add;
            if (prio && prio(x + tx, y + ty)) e |= 0x8000;
            VDP_DATA16 = e;
        }
    }
}

void plane_put_ring(u16 plane, s16 x, s16 y, u16 pal, u16 first, u16 size, u16 off,
                    u8 (*prio)(s16 tx, s16 ty)) {
    u16 tx, ty;
    for (ty = 0; ty < vma.h; ty++) {
        if (y + ty < 0 || y + ty >= 32) continue;
        VDP_CTRL32 = VRAM_WR(plane + ((y + ty) * 64 + x) * 2);
        for (tx = 0; tx < vma.w; tx++) {
            u16 m = vma.map[ty * vma.w + tx], e = 0, t;
            if (!(vma.sparse && !m)) {
                t = (m & 0x7FF) + off;
                if (t >= size) t -= size;
                e = (m & 0xF800) + pal + first + t;
            }
            if (prio && prio(x + tx, y + ty)) e |= 0x8000;
            VDP_DATA16 = e;
        }
    }
}

/* Turns vma.map into finished plane entries in place (ring tiles, colours,
 * priority for columns >= pcol and rows prow0 to prow1 - 1 of the plane, the
 * picture at x, y), so plane_copy can send them in the blank. */
void ring_bake(s16 x, s16 y, u16 pal, u16 first, u16 size, u16 off, s16 pcol, s16 prow0, s16 prow1) {
    u16 tx, ty, w = vma.w, base = pal + first, sp = vma.sparse;
    u16 *p = vma.map;
    for (ty = 0; ty < vma.h; ty++) {
        u16 hi = (y + ty >= prow0 && y + ty < prow1) ? 0x8000 : 0;
        for (tx = 0; tx < w; tx++, p++) {
            u16 m = *p, e = 0, t;
            if (!(sp && !m)) {
                t = (m & 0x7FF) + off;
                if (t >= size) t -= size;
                e = (m & 0xF800) + base + t;
            }
            if (hi && x + (s16) tx >= pcol) e |= 0x8000;
            *p = e;
        }
    }
}

#define MV4 "move.l (%0)+,(%1)\n\t" "move.l (%0)+,(%1)\n\t" "move.l (%0)+,(%1)\n\t" "move.l (%0)+,(%1)\n\t"
/* Sends w x h finished entries to a plane at x, y: 40 wide goes 20 longs a row
 * unrolled (a full screen in about 12k cycles, inside the blank). */
void plane_copy(u16 plane, s16 x, s16 y, const u16 *src, u16 w, u16 h) {
    u16 ty, tx;
    for (ty = 0; ty < h; ty++) {
        if (y + ty < 0 || y + ty >= 32) { src += w; continue; }
        VDP_CTRL32 = VRAM_WR(plane + ((y + ty) * 64 + x) * 2);
        if (w == 40) {
            __asm__ volatile (MV4 MV4 MV4 MV4 MV4 : "+a" (src) : "a" ((vu32 *) 0xC00000) : "memory");
        } else {
            for (tx = 0; tx < w; tx++) VDP_DATA16 = *src++;
        }
    }
}

void plane_fill(u16 plane, u16 x, u16 y, u16 w, u16 h, u16 entry) {
    vdp_fill_plane(plane, x, y, w, h, entry);
}

/* ================================================================== palettes */

static u16 pal_cur[64], pal_tgt[64], pal_keep[64];
static u8 pal_dirty, pal_moving;

void pal_now(u16 i, u16 c) { pal_cur[i] = pal_tgt[i] = c; pal_dirty = 1; }
void pal_to(u16 i, u16 c) { pal_tgt[i] = c; pal_moving = 1; }
void pal_block_to(u16 first, const u16 *c, u16 n) { while (n--) pal_to(first++, *c++); }
void pal_black_to(u16 first, u16 n) { while (n--) pal_to(first++, 0); }
u8 pal_busy(void) { return pal_moving; }

/* Start the whole screen from black and ease up to its colours (boot, back
 * from a game or the screensaver): about 7 frames. */
void pal_from_black(void) {
    u16 i;
    for (i = 0; i < 64; i++) pal_cur[i] = 0;
    pal_dirty = pal_moving = 1;
}

/* A quick dip to half brightness that eases back: "something changed here". */
void pal_dip(void) {
    u16 i;
    for (i = 0; i < 64; i++) pal_cur[i] = (pal_cur[i] >> 1) & 0x0666;
    pal_dirty = pal_moving = 1;
}

void pal_step(void) {
    u16 i;
    if (!pal_moving) return;
    pal_moving = 0;
    for (i = 0; i < 64; i++) {
        u16 c = pal_cur[i], t = pal_tgt[i], o = 0, sh;
        if (c == t) continue;
        for (sh = 1; sh < 12; sh += 4) {
            u16 a = (c >> sh) & 7, b = (t >> sh) & 7;
            if (a < b) a++;
            else if (a > b) a--;
            o |= a << sh;
        }
        pal_cur[i] = o;
        if (o != t) pal_moving = 1;
        pal_dirty = 1;
    }
}

void pal_commit(void) {
    u16 i;
    if (!pal_dirty) return;
    VDP_CTRL32 = 0xC0000000;
    for (i = 0; i < 64; i++) VDP_DATA16 = pal_cur[i];
    pal_dirty = 0;
}

/* ================================================================== toast */

static u8 toast_text[48];
static u16 toast_timer;
static u8 toast_dirty;
static u8 toast_bar;            /* 0 = none; 1-255: a bar under the text fills this far */

/* The toast's fill bar (hold C to delete): 0 hides it. */
static void toast_progress(u8 v) {
    if (v != toast_bar) { toast_bar = v; toast_dirty = 1; }
}

void toast(const u8 *s) {
    str_copy(toast_text, s, sizeof (toast_text));
    toast_bar = 0;
    toast_timer = 180;
    toast_dirty = 1;
}

#define TOAST_Y 26

#define FLASH_T 1664                    /* 36 tiles, free in every theme */
static u8 flash_ch, flash_t, flash_dirty;   /* the big letter of a letter jump */
s16 flash_x, flash_y;                       /* where it pops up: each theme puts it over its art, off the list */
static void flash_frame(u8 pal, const u8 *ramp, u8 bg) {
    Canvas c;
    u8 s[2];
    s16 y;
    c.buf = scratch;
    c.wt = 6;
    c.ht = 6;
    if (flash_dirty) {
        canvas_clear(&c, 0);
        canvas_rect(&c, 0, 0, 48, 48, bg);
        s[0] = flash_ch;
        s[1] = 0;
        text_draw(&c, &f_hero, (48 - (s16) text_width(&f_hero, s, 1)) / 2, 6, s, 1, ramp, 48);
        canvas_upload(&c, FLASH_T);
        flash_dirty = 0;
    }
    y = flash_y + (flash_t > 32 ? (flash_t - 32) * 3 : 0);  /* pops up into place */
    if (flash_t < 5) y -= (5 - flash_t) * 4;
    spr_canvas(&c, flash_x, y, FLASH_T, SPR_PRIO | SPR_PAL(pal));
    flash_t--;
}

void toast_frame(u16 tile, u8 pal, const u8 *ramp, u8 bg) {
    static Canvas c;
    static u16 w;
    s16 y;
    if (flash_t) flash_frame(pal, ramp, bg);
    if (!toast_timer) return;
    if (toast_dirty) {
        c.buf = scratch;
        c.wt = 20;
        c.ht = 2;
        w = text_width(&f_smallb, toast_text, 48) + 16;
        if (w > 160) w = 160;
        canvas_clear(&c, 0);
        canvas_rect(&c, 0, 0, w, 16, bg);
        text_draw(&c, &f_smallb, 8, 2, toast_text, 48, ramp, 156);
        if (toast_bar) canvas_rect(&c, 0, 0, (u16) (w * toast_bar) >> 8, 2, ramp[3]);   /* fills along the top edge */
        canvas_upload(&c, tile);
        toast_dirty = 0;
    }
    toast_timer--;
    /* slide down, hold, slide up */
    y = TOAST_Y;                /* under the button prompts, which sit at the top right */
    if (toast_timer > 172) y = TOAST_Y - (toast_timer - 172) * 3;
    if (toast_timer < 8) y = TOAST_Y - (8 - toast_timer) * 3;
    spr_canvas(&c, 312 - w, y, tile, SPR_PRIO | SPR_PAL(pal));
}

/* ================================================================== browsing */

static void load_rows(void) {
    u16 i;
    for (i = 0; i < view_rows; i++) {
        rows[i].name[0] = 0;
        rows[i].is_dir = 0;
        if (top + i < count && list_get(top + i, &rows[i])) rows[i].name[0] = 0;
    }
}

static void selection_changed(u8 what) {
    if (count) cur = rows[cursor - top];
    else memset(&cur, 0, sizeof (cur));
    cur_fav = 0;
    if (count && !cur.is_dir) {
        entry_full(&cur, tmp_path);
        cur_fav = list_is_fav(tmp_path);
    }
    meta_ok = 0;
    vma_close();
    rest_wait = ART_DELAY;
    ui_ready = 0;
    M_SEL();
    T->refresh(what | R_SEL);
}

static void open_dir(u16 keep) {
    u8 resp = list_open(path, &count), tries = 3;
    /* Bytes from the USB host (debug pings) can land in the FIFO while a folder
     * is read and spoil the reply: flush and read again. A real folder is never
     * empty at the root. */
    while ((resp || (!count && path[0] == '/' && !path[1])) && --tries) {
        fs_flush();
        resp = list_open(path, &count);
    }
    if (resp) {
        count = 0;
        toast((const u8 *) "Can't open this folder");
    }
    cursor = keep < count ? keep : (count ? count - 1 : 0);
    top = cursor >= view_rows ? cursor - view_rows / 2 : 0;
    if (count > view_rows && top > count - view_rows) top = count - view_rows;
    if (count <= view_rows) top = 0;
    load_rows();
    selection_changed(R_DIR | R_LIST);
}

static void move_cursor(s16 delta) {
    s16 c = (s16) cursor + delta;
    u16 old_top = top;
    if (!count) return;
    if (c < 0) c = (delta == -1) ? count - 1 : 0;
    else if (c >= (s16) count) c = (delta == 1) ? 0 : count - 1;
    if ((u16) c != cursor) sfx(SFX_MOVE);
    cursor = c;
    if (cursor < top) top = cursor;
    if (cursor >= top + view_rows) top = cursor - view_rows + 1;
    if (top == old_top + 1) {
        memcpy(&rows[0], &rows[1], sizeof (Entry) * (view_rows - 1));
        if (list_get(top + view_rows - 1, &rows[view_rows - 1])) rows[view_rows - 1].name[0] = 0;
    } else if (top + 1 == old_top) {
        u16 i;
        for (i = view_rows - 1; i > 0; i--) rows[i] = rows[i - 1];
        if (list_get(top, &rows[0])) rows[0].name[0] = 0;
    } else if (top != old_top) {
        load_rows();
    }
    selection_changed(top != old_top ? R_LIST : 0);
}

/* ---- letter jump: LEFT / RIGHT in a folder go to the previous / next first
 * letter. Folder lists are sorted (folders first, then games, by name), so a
 * binary search over the card's list finds the place in a few reads. */
static Entry probe;
static u8 key_at(u16 i, u8 *is_dir) {
    u8 c;
    if (list_get(i, &probe)) return 0xFF;
    if (is_dir) *is_dir = probe.is_dir;
    c = probe.name[0];
    if (c >= 'a' && c <= 'z') c -= 32;
    return c >= 'A' && c <= 'Z' ? c : '#';
}

/* first index in [lo, hi) whose key is >= k (or a file, when files) */
static u16 first_at_least(u16 lo, u16 hi, u8 k) {
    while (lo < hi) {
        u16 mid = (lo + hi) / 2;
        if (key_at(mid, 0) >= k) hi = mid;
        else lo = mid + 1;
    }
    return lo;
}

static u16 first_file(u16 lo, u16 hi) {
    while (lo < hi) {
        u16 mid = (lo + hi) / 2;
        u8 d = 0;
        key_at(mid, &d);
        if (!d) hi = mid;
        else lo = mid + 1;
    }
    return lo;
}

static void letter_jump(s8 dir) {
    u16 lo = (path[0] == '/' && path[1] == 0) ? list_extra_rows() : 0, b, s0, s1, t;
    u8 k, d = 0;
    if (count <= lo + 1 || cursor < lo) { move_cursor(dir * (s16) view_rows); return; }
    b = first_file(lo, count);
    s0 = cursor < b ? lo : b;
    s1 = cursor < b ? b : count;
    k = key_at(cursor, &d);
    if (dir > 0) {
        t = k >= 'Z' ? s1 : first_at_least(cursor + 1, s1, k + 1);
        if (t >= s1) t = s1 < count ? s1 : lo;          /* on to the games, or round to the top */
    } else {
        u16 g = first_at_least(s0, cursor + 1, k);      /* this letter's first */
        if (g < cursor) t = g;
        else if (g > s0) t = first_at_least(s0, g, key_at(g - 1, 0));
        else if (s0 > lo) t = first_at_least(lo, s0, key_at(s0 - 1, 0));
        else t = count - 1 >= lo ? first_at_least(b < count ? b : lo, count, key_at(count - 1, 0)) : cursor;
    }
    if (t == cursor) return;
    cursor = t;
    top = cursor >= view_rows / 2 ? cursor - view_rows / 2 : 0;
    if (count > view_rows && top > count - view_rows) top = count - view_rows;
    if (count <= view_rows) top = 0;
    load_rows();
    selection_changed(R_LIST);
    flash_ch = key_at(cursor, 0);
    flash_t = 36;
    flash_dirty = 1;
    sfx(SFX_MOVE);
}

void frame_end(void) {
    vdp_vsync();
    frame_mark = 0;
    if (vblank_once) {                  /* a picture swap: map and colours in one blank */
        vblank_once();
        vblank_once = 0;
    }
    spr_commit();
    pal_commit();
    if (vblank_hook) vblank_hook();
    sfx_step();
}

/* ---- the loading screen for big ROMs (launch.c calls this between pieces)
 * Full screen in the chosen theme's colours: "LOADING", the game's name and a bar
 * that follows the bytes the cart has read. VRAM 1664-1791 (between the plane A
 * and plane B tables) is free once the theme's planes are cleared. */
#define T_LOADTXT   1664        /* 20 x 4: LOADING */
#define T_LOADNAME  1744        /* 20 x 2: the game */
#define T_LOADBAR   1784        /* 4 lit + 4 dim */
static u8 loader_on;
const u8 *launch_name;          /* set by launch.c: the file being started */

u16 mix_rgb(u16 a, u16 b, u16 k) {      /* k/4 of the way from a to b, per channel */
    u16 r = 0, sh;
    for (sh = 1; sh < 12; sh += 4) {
        u16 x = (a >> sh) & 7, y = (b >> sh) & 7;
        r |= ((x * (4 - k) + y * k + 2) / 4) << sh;
    }
    return r;
}

const LoadStyle *load_style(void) {
    static const LoadStyle st_broadcast = {RGB(0, 0, 0), RGB(7, 7, 7), RGB(6, 7, 0), RGB(2, 2, 2), &f_title};
    static const LoadStyle st_shapes = {RGB(7, 7, 6), RGB(0, 0, 0), RGB(0, 2, 6), RGB(6, 6, 5), &f_title};
    static const LoadStyle st_sticker = {RGB(4, 5, 6), RGB(0, 0, 0), RGB(7, 1, 4), RGB(6, 6, 7), &f_heavy};
    static const LoadStyle st_blackbox = {RGB(7, 7, 7), RGB(0, 0, 0), RGB(7, 0, 0), RGB(5, 5, 5), &f_title};
    if (T == &th_shapes) return &st_shapes;
    if (T == &th_sticker) return &st_sticker;
    if (T == &th_blackbox) return &st_blackbox;
    return &st_broadcast;
}

void launch_tick(u32 done, u32 total) {
    Canvas c;
    s16 x, w;
    const LoadStyle *ls = load_style();
    if (!loader_on) {
        static const u8 ramp_txt[4] = {0, 2, 3, 1};
        u16 i;
        loader_on = 1;
        vblank_hook = 0;
        vblank_once = 0;
        spr_reset();
        spr_commit();
        plane_fill(VRAM_PLANE_A, 0, 0, 64, 32, 0);
        plane_fill(VRAM_PLANE_B, 0, 0, 64, 32, 0);
        *(vu16 *) 0xC00004 = 0x8C81;                /* H40, no shadow */
        *(vu16 *) 0xC00004 = 0x8B00;                /* whole-screen scroll */
        *(vu16 *) 0xC00004 = 0x8700;                /* backdrop: colour 0 */
        VDP_CTRL32 = VRAM_WR(VRAM_HSCROLL);
        VDP_DATA16 = 0;
        VDP_DATA16 = 0;
        VDP_CTRL32 = 0x40000010;                    /* VSRAM 0 */
        VDP_DATA16 = 0;
        VDP_DATA16 = 0;
        for (i = 0; i < 64; i++) pal_now(i, ls->bg);
        pal_now(1, ls->ink);
        pal_now(2, mix_rgb(ls->bg, ls->ink, 1));        /* antialiasing between paper and ink */
        pal_now(3, mix_rgb(ls->bg, ls->ink, 3));
        pal_now(4, ls->track);
        pal_now(6, ls->fill);
        pal_commit();
        c = cv(20, 4);
        canvas_clear(&c, 0);
        text_draw(&c, ls->f, 0, ls->f == &f_title ? 2 : 10, (const u8 *) "LOADING", 7, ramp_txt, 160);
        canvas_upload(&c, T_LOADTXT);
        c = cv(20, 2);
        canvas_clear(&c, 0);
        if (launch_name) {
            const u8 *n = launch_name, *e;
            for (e = n; *e; e++) if (*e == '/') n = e + 1;
            for (e = n; *e && *e != '.' && !(*e == ' ' && e[1] == '('); e++);
            text_draw_fit(&c, &f_list, 0, 1, n, e - n, ramp_txt, 160);
        }
        canvas_upload(&c, T_LOADNAME);
        c = cv(4, 1);
        canvas_clear(&c, 0);
        canvas_rect(&c, 0, 0, 32, 8, 6);
        canvas_upload(&c, T_LOADBAR);
        canvas_clear(&c, 0);
        canvas_rect(&c, 0, 0, 32, 8, 4);
        canvas_upload(&c, T_LOADBAR + 4);
    }
    spr_reset();
    c = cv(20, 4);
    spr_canvas(&c, 32, 72, T_LOADTXT, SPR_PRIO);
    c = cv(20, 2);
    spr_canvas(&c, 32, 104, T_LOADNAME, SPR_PRIO);
    w = total ? (s16) ((done >> 8) * 256 / ((total >> 8) + 1)) & ~7 : 0;
    for (x = 0; x + 32 <= w; x += 32) spr_add(32 + x, 136, 4, 1, SPR_PRIO | T_LOADBAR);
    for (; x < w; x += 8) spr_add(32 + x, 136, 1, 1, SPR_PRIO | T_LOADBAR);
    for (; x < 256 && (x & 31); x += 8) spr_add(32 + x, 136, 1, 1, SPR_PRIO | (T_LOADBAR + 4));
    for (; x < 256; x += 32) spr_add(32 + x, 136, 4, 1, SPR_PRIO | (T_LOADBAR + 4));
    vdp_display(1);
    frame_end();
}

/* One frame of the theme: sprites out at the blank, then its drawing work. */
static void tick(void) {
    spr_reset();
    T->frame();
    pal_step();
    frame_end();
    if (T->work) T->work();
}

static void show_now(void) {
    /* draw a frame with the current sprites before a long blocking job */
    spr_reset();
    T->frame();
    frame_end();
}

/* Where you were when a game started: restored at the next boot, so START+DOWN
 * (or power-on) brings you back to that game, not the top of the library. */
#define RESUME_FILE "/VMENU/RESUME.BIN"
static struct {
    u8 magic[2], depth, root_extra;
    u16 cursor;
    u16 stack[16];
    u8 path[PATH_MAX];
} resume __attribute__((aligned(4)));

static void resume_save(void) {
    u16 i;
    resume.magic[0] = 'R'; resume.magic[1] = '1';
    resume.depth = depth;
    resume.root_extra = root_extra;
    /* Recently played: the game just moved to the top */
    resume.cursor = (path[0] == LIST_PATH && path[1] == 'R') ? 0 : cursor;
    for (i = 0; i < 16; i++) resume.stack[i] = cursor_stack[i];
    str_copy(resume.path, path, PATH_MAX);
    fs_write_file((const u8 *) RESUME_FILE, (const u8 *) &resume, sizeof (resume));
}

/* 1 when the saved place could be opened */
static void audio_silence(void);
static void use_theme(u8 idx, u8 keep_place);

static u8 resume_load(void) {
    u16 len, i;
    if (fs_read_file((const u8 *) RESUME_FILE, (u8 *) &resume, sizeof (resume), &len)) return 0;
    if (len != sizeof (resume) || resume.magic[0] != 'R' || resume.magic[1] != '1') return 0;
    resume.path[PATH_MAX - 1] = 0;
    if (!resume.path[0]) return 0;
    str_copy(path, resume.path, PATH_MAX);
    open_dir(resume.cursor);
    if (!count) {                       /* gone or empty: back to the library */
        str_copy(path, (const u8 *) "/", PATH_MAX);
        return 0;
    }
    depth = resume.depth;
    root_extra = resume.root_extra;
    for (i = 0; i < 16; i++) cursor_stack[i] = resume.stack[i];
    return 1;
}

/* ---- Surprise me: the picks spin like a slot machine, slowing to a stop */
static void surprise(void) {
    static const u8 waits[] = {1, 1, 2, 2, 3};      /* short: the pad waits while it spins */
    u8 r, f;
    list_seed(*(vu16 *) 0xC00008);
    for (r = 0; r < sizeof (waits); r++) {
        if (r) list_shuffle();
        open_dir(0);
        sfx(r + 1 < sizeof (waits) ? SFX_MOVE : SFX_FAV);
        for (f = 0; f < waits[r]; f++) tick();
    }
    toast((const u8 *) "Left or right: spin again");
}

/* ---- time played: the cart's clock at launch, credited on the way back */
#define LAUNCH_FILE "/VMENU/LAUNCH.BIN"
static void clock_note(const u8 *full) {
    u32 now;
    u8 b[6 + PATH_MAX];
    u16 n = str_len(full);
    if (fs_clock(&now)) return;
    b[0] = 'L'; b[1] = '1';
    b[2] = now >> 24; b[3] = now >> 16; b[4] = now >> 8; b[5] = now;
    memcpy(b + 6, full, n);
    fs_write_file((const u8 *) LAUNCH_FILE, b, 6 + n);
}

/* At start-up: minutes since the last launch, up to 8 hours, go to that game.
 * (A console switched off mid-game and on again within 8 hours counts too.) */
static void launch_credit(void) {
    u8 b[6 + PATH_MAX + 1];
    u16 len;
    u32 now, then;
    if (fs_read_file((const u8 *) LAUNCH_FILE, b, sizeof (b) - 1, &len) || len < 7 || b[0] != 'L' || b[1] != '1')
        return;
    b[len] = 0;
    then = ((u32) b[2] << 24) | ((u32) b[3] << 16) | ((u32) b[4] << 8) | b[5];
    if (!fs_clock(&now) && now > then && now - then <= 480) list_time(b + 6, (u16) (now - then));
    fs_delete((const u8 *) LAUNCH_FILE);
}

static void enter(void) {
    u8 name[48];
    if (!count) return;
    if (path[0] == '/' && path[1] == 0) root_extra = list_extra_rows();
    if (cur.kind == LIST_JUKE) {
        jukebox();
        use_theme(theme_idx, 1);
        pal_from_black();
        return;
    }
    if (cur.kind && cur.kind != LIST_CONT) {           /* one of the list rows */
        u8 kind = cur.kind;
        path[0] = LIST_PATH;
        path[1] = list_letter(kind);
        str_copy(path + 2, cur.name, PATH_MAX - 2);
        if (depth < 16) cursor_stack[depth] = cursor;
        depth++;
        if (kind == LIST_SURPRISE) {
            surprise();
            return;
        }
        open_dir(0);
        sfx(SFX_OPEN);
        return;
    }
    if (cur.is_dir) {
        join_path(tmp_path, path, cur.name);
        str_copy(path, tmp_path, PATH_MAX);
        if (depth < 16) cursor_stack[depth] = cursor;
        depth++;
        open_dir(0);
        sfx(SFX_OPEN);                                  /* after the load, as the folder appears */
        return;
    }
    entry_full(&cur, tmp_path);
#ifdef RESUME_PICKER   /* not ready on the cart yet: save pictures can't be read there (HANDOFF 2026-12-18) */
    {   /* a game with save states: the Resume screen first */
        u8 r = resume_pick(tmp_path, load_style());
        if (r != RESUME_NONE) {
            use_theme(theme_idx, 1);
            open_dir(cursor);
            pal_from_black();
            if (r == RESUME_BACK) return;
            if (r == RESUME_FAIL) { toast((const u8 *) "Couldn't copy that save"); return; }
            entry_full(&cur, tmp_path);
        }
    }
#endif
    list_played(tmp_path);
    resume_save();
    clock_note(tmp_path);
    str_copy(name, (const u8 *) "Starting ", sizeof (name));
    clean_name(&cur, name + 9, sizeof (name) - 9);
    vma_close();
    toast(name);
    memcpy(pal_keep, pal_tgt, sizeof (pal_keep));
    sfx(SFX_LAUNCH);
    {   /* straight to black: the game appears out of the dark (no fade: speed pass) */
        u16 i;
        for (i = 0; i < 64; i++) pal_now(i, 0);
    }
    show_now();
    audio_silence();                                    /* the game gets the chips as at power-on */
    u8 launch_r = fs_launch(tmp_path);
    snd_init();
    if (loader_on) {                                    /* the loading screen replaced the theme */
        loader_on = 0;
        use_theme(theme_idx, 1);
    } else memcpy(pal_tgt, pal_keep, sizeof (pal_keep));   /* didn't start: come back up */
    pal_from_black();
    toast((const u8 *) (launch_r == FS_NEEDS_32X ? "Needs the 32X add-on"
                        : fs_backend_name()[0] == 'D' ? "This game is only on the cart"
                                                       : "Couldn't start this game"));
}

/* Cursor to return to; at the root, follow rows that Recently played or
 * Favorites added or removed above it meanwhile. */
static u16 back_cursor(void) {
    s16 c = depth < 16 ? (s16) cursor_stack[depth] : 0;
    if (path[0] == '/' && path[1] == 0) c += (s16) list_extra_rows() - (s16) root_extra;
    return c < 0 ? 0 : (u16) c;
}

static void back(void) {
    u16 i, cut = 0;
    if (path[0] == '/' && path[1] == 0) return;
    if (path[0] == LIST_PATH) {
        path[0] = '/';
        path[1] = 0;
        if (depth) depth--;
        lists_load();
        open_dir(back_cursor());
        return;
    }
    for (i = 0; path[i]; i++) {
        if (path[i] == '/') cut = i;
    }
    path[cut ? cut : 1] = 0;
    if (depth) depth--;
    open_dir(back_cursor());
}

/* C: add the game under the cursor to Favorites, or take it out. */
static void toggle_fav(void) {
    u8 now, had = list_has_favs();
    if (!count || cur.is_dir) return;
    entry_full(&cur, tmp_path);
    now = list_fav_toggle(tmp_path);
    sfx(now ? SFX_FAV : SFX_UNFAV);
    fav_fx_start(now);                                  /* the star pops on or drops off */
    if ((path[0] == '/' && path[1] == 0) || (path[0] == LIST_PATH && path[1] == 'F')) {
        /* the library's Favorites row, or the list itself, changed */
        u16 keep = cursor;
        if (path[0] == '/') {
            /* the Favorites row came or went: same game, rows shifted; keep the picture */
            if (!had && list_has_favs()) keep++;
            if (had && !list_has_favs() && keep) keep--;
            if (list_open(path, &count)) count = 0;
            cursor = keep < count ? keep : 0;
            top = cursor > view_rows / 2 ? cursor - view_rows / 2 : 0;
            if (count > view_rows && top > count - view_rows) top = count - view_rows;
            if (count <= view_rows) top = 0;
            load_rows();
            cur_fav = now;
            T->refresh(view_rows > 1 ? R_DIR | R_LIST | R_FAV : R_FAV);
        } else {
            open_dir(keep);
            if (!count) back();
        }
    } else {
        cur_fav = now;
        T->refresh(R_FAV);
    }
}

/* ================================================================== delete
 * Hold C on a game (about a second) to delete it from the card. A tap of C is
 * still Favorites. The game asks first; the path goes in VMENU/DELETED.TXT so
 * it can be put back from the NAS. CD games (cue + tracks) are left to the Mac. */
#define HOLD_HINT   16          /* frames before "keep holding" shows */
#define HOLD_DELETE 56          /* frames to open the question */
#define DELETED_LOG "/VMENU/DELETED.TXT"

static u8 can_delete(void) {
    u16 n;
    if (!count || cur.is_dir || cur.kind || !cur.name[0]) return 0;
    n = str_len(cur.name);
    if (n > 4 && cur.name[n - 4] == '.' && (cur.name[n - 3] | 32) == 'c'
            && (cur.name[n - 2] | 32) == 'u' && (cur.name[n - 1] | 32) == 'e') return 0;
    return 1;
}

/* Shows msg until A (1) or B / C / START (0). The menu keeps animating behind. */
static u8 ask(const u8 *msg) {
    u16 k;
    toast(msg);
    for (;;) {
        if (toast_timer < 172) toast_timer = 172;       /* stay up, no slide-out */
        tick();
        k = pad_poll() | usb_poll();
        if (k & PAD_A) break;
        if (k & (PAD_B | PAD_C | PAD_START)) { toast_timer = 1; return 0; }
    }
    toast_timer = 1;
    return 1;
}

static void delete_game(void) {
    u8 here;
    u16 keep = cursor;
    u8 resp;
    if (!can_delete()) {
        if (count && !cur.is_dir && !cur.kind) toast((const u8 *) "Delete CD games on the Mac");
        return;
    }
    /* the toast holds about 30 characters: the highlighted row names the game */
    if (!ask((const u8 *) "Delete this game?  A yes  B no")) return;
    entry_full(&cur, tmp_path);
    here = cur.link[0] == 0;
    resp = fs_delete(tmp_path);
    if (resp) {
        toast((const u8 *) "Couldn't delete it");
        return;
    }
    fs_append((const u8 *) DELETED_LOG, tmp_path, str_len(tmp_path));
    fs_append((const u8 *) DELETED_LOG, "\n", 1);
    list_forget(tmp_path);
    if (path[0] == LIST_PATH) {                         /* deleted from Recently / Favorites */
        open_dir(keep);
        if (!count) back();
    } else {
        list_drop(cursor, here);
        open_dir(keep);
    }
    pal_dip();
    sfx(SFX_DELETE);
    toast((const u8 *) "Deleted");
}

static void use_theme(u8 idx, u8 keep_place) {
    vma_close();
    theme_idx = idx < 4 ? idx : 0;
    T = themes[theme_idx];
    view_rows = T->rows;
    vblank_hook = 0;
    vblank_once = 0;
    *(vu16 *) 0xC00004 = 0x8B00;                /* whole-screen scrolling, at 0 */
    memset(scratch, 0, 896);
    vdp_write_vram(VRAM_HSCROLL, scratch, 896);
    spr_reset();
    spr_commit();
    T->init();
    if (keep_place) {
        top = cursor > view_rows / 2 ? cursor - view_rows / 2 : 0;
        if (count > view_rows && top > count - view_rows) top = count - view_rows;
        load_rows();
        selection_changed(R_DIR | R_LIST);
    }
}

/* ================================================================== settings */

static void settings_save(void) {
    u8 b[6] = {'V', 'S', 2, 0, 0, 0};
    b[3] = theme_idx;
    b[4] = saver_idx;
    b[5] = fx_mode;
    fs_write_file((const u8 *) SETTINGS_FILE, b, 6);
}

static void settings_load(void) {
    u8 b[6];
    u16 len;
    theme_idx = 0;
    saver_idx = 2;                                  /* 2 minutes */
    fx_mode = 0;                                    /* intro + sounds */
    if (!fs_read_file((const u8 *) SETTINGS_FILE, b, 6, &len) && len >= 4 && b[0] == 'V' && b[1] == 'S' && b[3] < 4) {
        theme_idx = b[3];
        if (len >= 5 && b[4] < 4) saver_idx = b[4];
        if (len >= 6 && b[5] < 3) fx_mode = b[5];
    }
    if (fs_theme_override() < 4) theme_idx = fs_theme_override();
}

/* ---- preview of the theme (or the screensaver) being picked, top right.
 * Small pictures from /VMENU/PREVIEW (assets/preview, tools/mkpreviews.py), two
 * tile slots so the next loads (a piece a frame) while one shows, then swaps
 * in one blank. No slide or flash (speed pass 2026-12-17). */
#define PV_X    22                  /* tiles */
#define PV_Y    2
static u8 pv_slot, pv_loading;

static void pv_swap(void) {
    u16 pal = 1 + pv_slot;
    plane_fill(VRAM_PLANE_B, PV_X, PV_Y, 16, 12, 0);
    plane_put(VRAM_PLANE_B, PV_X, PV_Y, (pal << 13) + (pv_slot ? 800 : 600), 0, 0);
    pal_block_to(pal * 16, vma.pal, 16);
    {
        u16 i;
        for (i = 0; i < 16; i++) pal_now(pal * 16 + i, vma.pal[i]);
    }
}

static void preview_start(u8 which) {
    static const char *const files[5] = {"/VMENU/PREVIEW/THEME0.VMA", "/VMENU/PREVIEW/THEME1.VMA",
                                         "/VMENU/PREVIEW/THEME2.VMA", "/VMENU/PREVIEW/SAVER.VMA",
                                         "/VMENU/PREVIEW/THEME3.VMA"};
    pv_loading = 0;
    if (vma_open_path((const u8 *) files[which]) || vma.w > 16 || vma.h > 12) {
        vma_close();
        plane_fill(VRAM_PLANE_B, PV_X, PV_Y, 16, 12, 0);
        return;
    }
    pv_slot ^= 1;
    pv_loading = 1;
}

/* while the frame has time; swaps the picture in at the next blank when done */
static void preview_step(void) {
    if (!pv_loading) return;
    if (vma_step(pv_slot ? 800 : 600, 200)) {
        pv_loading = 0;
        if (vma.w) vblank_once = pv_swap;
    }
}

/* A quiet full-screen sheet in the house style: black, white type, lime focus.
 * Each row is drawn once into its own tiles; the focus is a lime bar on plane A
 * under the rows, and the focused row's sprite switches to palette 3, which
 * turns its white and lime type dark. Moving the focus draws nothing; changing
 * a value redraws just that row (speed pass 2026-12-17: it used to redraw all
 * seven text blocks on every press and load the preview in one go). */
#define SET_ROWS    5
#define SET_Y       14              /* first row, in tiles */
#define T_SBAR      1000            /* one solid lime tile */
static void set_bar(u8 sel, u16 tile) {
    plane_fill(VRAM_PLANE_A, 3, SET_Y + sel * 2, 30, 2, tile);
}

static void settings(void) {
    static const char *const labels[] = {"Theme", "Screensaver", "Intro & sounds", "Classic menu", "Back"};
    static const char *const fx_names[] = {"Intro + sounds", "Intro only", "Off"};
    static const u16 pal[16] = {0, RGB(7, 7, 7), RGB(5, 5, 5), RGB(3, 3, 3), RGB(1, 1, 1), 0,
                                RGB(5, 7, 0), RGB(4, 5, 0), RGB(2, 3, 0)};
    static const u16 pal_sel[16] = {0, 0, 0, RGB(3, 4, 0), RGB(5, 6, 0), 0,
                                    0, RGB(3, 4, 0), RGB(4, 6, 0)};
    static const Ramp white = {0, 4, 3, 1}, dim = {0, 4, 4, 3}, lime = {0, 8, 7, 6};
    u8 sel = 0, idx = theme_idx, sv = saver_idx, fx0 = fx_mode, dirty = 0x1F, i, pv = 0xFF, want, shown = 0;
    Canvas c = {scratch, 30, 2};
    u16 keys, t;

    vma_close();
    vdp_display(0);
    plane_fill(VRAM_PLANE_A, 0, 0, 64, 32, 0);
    plane_fill(VRAM_PLANE_B, 0, 0, 64, 32, 0);
    *(vu16 *) 0xC00004 = 0x8C81;                    /* H40, no shadow */
    *(vu16 *) 0xC00004 = 0x8B00;                    /* whole-plane scrolling */
    memset(scratch, 0, 4);
    vdp_write_vram(VRAM_HSCROLL, scratch, 4);
    vblank_hook = 0;
    vblank_once = 0;
    pv_loading = 0;
    for (i = 0; i < 64; i++) pal_now(i, 0);
    for (i = 0; i < 16; i++) pal_now(i, pal[i]);
    for (i = 0; i < 16; i++) pal_now(48 + i, pal_sel[i]);
    pal_commit();
    memset(scratch, 0x66, 32);
    vdp_write_vram(T_SBAR * 32, scratch, 32);
    /* title and footer: drawn once */
    c.wt = 16; c.ht = 4;
    canvas_clear(&c, 0);
    text_draw(&c, &f_title, 0, 2, (const u8 *) "SETTINGS", 20, white, 128);
    canvas_upload(&c, 16);
    c.wt = 36; c.ht = 2;
    canvas_clear(&c, 0);
    text_draw(&c, &f_small, 0, 2, (const u8 *) "C: Favorites   Hold C: delete   RESET in a game: back here", 70,
              dim, 288);
    canvas_upload(&c, 440);
    set_bar(sel, T_SBAR);
    spr_reset();
    spr_commit();
    for (;;) {
        /* rows whose value changed (all of them at first, before the screen comes on) */
        while (dirty) {
            for (i = 0; !(dirty & (1 << i)); i++) ;
            dirty &= ~(1 << i);
            c.wt = 30; c.ht = 2;
            canvas_clear(&c, 0);
            text_draw(&c, &f_list, 8, 2, (const u8 *) labels[i], 20, white, 120);
            if (i <= 2) {
                const u8 *v = (const u8 *) (i == 0 ? themes[idx]->name : i == 1 ? saver_names[sv] : fx_names[fx_mode]);
                s16 x = 120;
                x = text_draw(&c, &f_listb, x, 2, (const u8 *) "<  ", 4, dim, 240);
                x = text_draw(&c, &f_listb, x, 2, v, 16, lime, 240);
                text_draw(&c, &f_listb, x, 2, (const u8 *) "  >", 4, dim, 240);
            }
            canvas_upload(&c, 80 + i * 60);
            if (shown) break;                           /* on screen: one row a frame */
        }
        spr_reset();
        c.wt = 16; c.ht = 4;
        spr_canvas(&c, 24, 44, 16, SPR_PRIO);
        c.wt = 30; c.ht = 2;
        for (i = 0; i < SET_ROWS; i++)
            spr_canvas(&c, 24, (SET_Y + i * 2) * 8 + 1, 80 + i * 60, SPR_PRIO | (i == sel ? SPR_PAL(3) : 0));
        c.wt = 36; c.ht = 2;
        spr_canvas(&c, 24, 204, 440, SPR_PRIO);
        want = sel == 1 ? 3 : (idx == 3 ? 4 : idx);   /* 3 is the screensaver picture */
        if (want != pv) {
            pv = want;
            preview_start(pv);
        }
        ui_ready = (!dirty ? 1 : 0) | (!pv_loading ? 2 : 0);
        pal_step();
        if (!shown) { vdp_display(1); shown = 1; }  /* (with the display off the blank flag never clears) */
        frame_end();
        M_FRAME();
        preview_step();
        keys = pad_poll() | usb_poll();
        M_POLL();
        if (keys & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT)) M_SEL();
        if (keys & (PAD_UP | PAD_DOWN)) {
            set_bar(sel, 0);
            sel = (keys & PAD_UP) ? (sel + SET_ROWS - 1) % SET_ROWS : (sel + 1) % SET_ROWS;
            set_bar(sel, T_SBAR);
            sfx(SFX_MOVE);
        }
        if (sel == 2 && (keys & (PAD_LEFT | PAD_RIGHT))) {
            fx_mode = (fx_mode + ((keys & PAD_LEFT) ? 2 : 1)) % 3;
            sfx(SFX_FAV);                           /* plays only when sounds are on: a preview */
            dirty |= 1 << 2;
        }
        if (sel == 0 && (keys & (PAD_LEFT | PAD_RIGHT))) {
            idx = (idx + ((keys & PAD_LEFT) ? 3 : 1)) % 4;
            dirty |= 1 << 0;
        }
        if (sel == 1 && (keys & (PAD_LEFT | PAD_RIGHT))) {
            sv = (sv + ((keys & PAD_LEFT) ? 3 : 1)) % 4;
            dirty |= 1 << 1;
        }
        if ((keys & PAD_A) && sel == 3) {
            str_copy(scratch, (const u8 *) "", 2);
            audio_silence();
            launch_classic();
            snd_init();
        }
        if ((keys & (PAD_B | PAD_START)) || ((keys & PAD_A) && sel != 3)) break;
    }
    vma_close();
    t = idx != theme_idx || sv != saver_idx || fx0 != fx_mode;
    theme_idx = idx;
    saver_idx = sv;
    if (t) settings_save();
    use_theme(theme_idx, 1);
}

/* ================================================================== sound
 * After START+DOWN the game's sound driver is still running on the Z80 and its
 * last notes are still keyed on: stop the Z80, key every FM channel off, turn
 * the DAC off and mute the PSG, so the menu starts in silence. */

#define Z80_BUSREQ  (*(vu16 *) 0xA11100)
#define Z80_RESET   (*(vu16 *) 0xA11200)
#define YM(n)       (*(vu8 *) (0xA04000 + (n)))
#define PSG         (*(vu8 *) 0xC00011)

static void audio_silence(void) {
    u8 port, r, ch;
    u16 t = 0;
    Z80_BUSREQ = 0x100;
    Z80_RESET = 0x100;
    while ((Z80_BUSREQ & 0x100) && ++t < 10000) ;
    for (ch = 0; ch < 3; ch++) {
        ym_write(0, 0x28, ch);                  /* key off, channels 1-3 */
        ym_write(0, 0x28, ch | 4);              /* and 4-6 */
    }
    for (port = 0; port < 2; port++) {
        for (r = 0x40; r < 0x50; r++) ym_write(port, r, 0x7F);     /* total level: silent */
        for (r = 0x80; r < 0x90; r++) ym_write(port, r, 0xFF);     /* fastest release */
        for (r = 0xB4; r < 0xB7; r++) ym_write(port, r, 0x00);     /* no output to L/R */
    }
    ym_write(0, 0x2B, 0x00);                    /* DAC off */
    ym_write(0, 0x22, 0x00);                    /* LFO off */
    ym_write(0, 0x27, 0x00);                    /* timers off, normal ch3 */
    Z80_RESET = 0;                              /* hold the Z80 in reset */
    Z80_BUSREQ = 0;
    PSG = 0x9F;
    PSG = 0xBF;
    PSG = 0xDF;
    PSG = 0xFF;
}

/* ================================================================== main */

u8 boot_combo;                      /* sega.s: this start came from the in-game exit combo */
int main(void) {
    u16 keys, idle = 0, c_hold = 0;
    const u8 *game;

    audio_silence();
    vdp_init();
    M_INIT();
    pad_init();
    if (fs_init()) {
        /* no SD: plain fallback so there is at least something on screen */
        for (;;) vdp_vsync();
    }
    vlog(boot_combo ? "boot after START+DOWN" : "boot", 0, 0, 0);
    settings_load();
    snd_init();
#ifdef BOOT_DIAG
    vlog("diag vdp-init-done", 0, 0, 0);
#endif
    intro();
#ifdef BOOT_DIAG
    vlog("diag intro-done", 0, 0, 0);
#endif
    lists_load();
#ifdef BOOT_DIAG
    vlog("diag lists-loaded", 0, 0, 0);
#endif
    launch_credit();
    str_copy(path, (const u8 *) "/", PATH_MAX);
    use_theme(theme_idx, 0);
    if (!resume_load()) open_dir(0);
#ifdef BOOT_DIAG
    vlog("diag root-open", 0, 0, 0);
#endif
    if (T->loading && rest_wait) {      /* fade in on the first picture, not on a black backdrop */
        u16 n = 400;                    /* display off: no vsync to wait for (its flag stays set) */
        rest_wait = 0;
        meta_load();
        T->rest();
        vdp_display(0);
        while (n-- && T->loading()) {
            spr_reset();
            T->frame();
            if (T->work) T->work();
            if (vblank_once) { vblank_once(); vblank_once = 0; }
        }
        vdp_display(1);
    }
    pal_from_black();
    if (launch_writeback(&game)) {
        u8 m[48];
        str_copy(m, (const u8 *) "Saved: ", sizeof (m));
        str_append(m, game, sizeof (m));
        m[ext_pos(m)] = 0;
        toast(m);
    }

    for (;;) {
        spr_reset();
        if (rest_wait && --rest_wait == 0) {
            M_T(0, meta_load(); T->rest());
        }
        T->frame();
        pal_step();
        frame_end();
        M_FRAME();
        M_REPORT();
        if (T->work) M_T(1, T->work());

        keys = pad_poll() | usb_poll();
        M_POLL();
        if (keys || pad_held()) idle = 0;
        else if (saver_idx && ++idle >= saver_frames[saver_idx]) {
            attract();
            idle = 0;
            use_theme(theme_idx, 1);
            pal_from_black();
            keys = 0;
        }
        if (keys & PAD_B) {                             /* B x5 quickly: calibration patterns (CRT rig) */
            if (frame_no - bseq_t < 40) bseq_n++; else bseq_n = 1;
            bseq_t = frame_no;
            if (bseq_n >= 5) {
                bseq_n = 0;
                pat_mode = 3; pat_level = 0; pat_area = 15;
                keys = PAD_PATTERN;
            }
        }
        frame_no++;
        if (keys & PAD_PATTERN) {                       /* calibration patterns from the Mac */
            pattern_screen();
            use_theme(theme_idx, 1);
            pal_from_black();
            keys = 0;
        }
        if (keys & PAD_UP) M_T(2, move_cursor(-1));
        if (keys & PAD_DOWN) M_T(2, move_cursor(1));
        if (keys & (PAD_LEFT | PAD_RIGHT)) {
            if (path[0] == LIST_PATH && path[1] == 'S') surprise();      /* spin again */
            else if (path[0] == LIST_PATH) move_cursor((keys & PAD_LEFT) ? -(s16) view_rows : view_rows);
            else letter_jump((keys & PAD_LEFT) ? -1 : 1);
        }
        if (keys & PAD_A) enter();
        if ((keys & PAD_B) && !(path[0] == '/' && path[1] == 0)) {
            back();
            sfx(SFX_BACK);                              /* after the load */
        }
        if (keys & PAD_START) settings();
        /* C: tap = Favorites (on release), hold = delete */
        if (keys & PAD_HOLDC) delete_game();
        if (keys & PAD_C) c_hold = (pad_held() & PAD_C) ? 1 : 0xFFFF;   /* 0xFFFF: a USB tap */
        if (c_hold == 0xFFFF) {
            c_hold = 0;
            toggle_fav();
        } else if (c_hold) {
            if (pad_held() & PAD_C) {
                c_hold++;
                if (c_hold == HOLD_HINT && can_delete()) toast((const u8 *) "Keep holding C to delete");
                if (c_hold > HOLD_HINT && can_delete())
                    toast_progress(1 + (c_hold - HOLD_HINT) * 254 / (HOLD_DELETE - HOLD_HINT));
                if (c_hold == HOLD_DELETE) {
                    c_hold = 0;
                    delete_game();
                }
            } else {
                if (c_hold < HOLD_HINT) toggle_fav();
                else toast_timer = 1;                   /* let go: hide the hint */
                c_hold = 0;
            }
        }
    }
    return 0;
}
