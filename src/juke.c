/* Jukebox: a "SOUND TEST" screen that plays music from the card.
 *
 * Tracks are listed in /VMENU/MUSIC/TRACKS.TXT as "FILE|Title|Artist" lines.
 * FILE.FMS: an FM song (tools/mkfms.py) played by the chips themselves:
 * YM2612 + PSG + DAC drums, src/fmplay.c (md-music's driver).
 * FILE.PCM: 8-bit unsigned mono PCM at JUKE_RATE (17547 Hz) (tools/mkmusic.py).
 * PCM: The Z80 plays
 * them through the YM2612's DAC from a 4 KB ring in its own RAM; every frame
 * the 68000 tops the ring up from the card. The card can only have one file
 * open, so music plays on this screen only (the themes stream box art).
 *
 * Z80 RAM: 0x0000 player, 0x0FF0 read pointer (Z80 writes), 0x0FF2 write
 * pointer (68000 writes, little-endian), 0x1000-0x1FFF the ring. When the two
 * pointers meet the Z80 outputs silence (0x80) and waits.
 *
 * Screen: plane A = level meter (palette 3); sprites = type (palette 0). */
#include "ui.h"
#include "theme_common.h"
#include "vdp.h"
#include "pad.h"
#include "retro.h"
#include "dbg.h"
#include "fmplay.h"

#define Z80_RAM     ((vu8 *) 0xA00000)
#define Z80_BUSREQ  (*(vu16 *) 0xA11100)
#define Z80_RESET   (*(vu16 *) 0xA11200)
#define VDP_DATA16  (*(vu16 *) 0xC00000)
#define VDP_CTRL32  (*(vu32 *) 0xC00004)
#define VRAM_WR(a)  ((u32) (0x4000 | ((a) & 0x3FFF)) << 16 | ((a) >> 14))

#define JUKE_RATE   17547UL      /* samples a second: 3579545 / 204 */
#define LIST_FILE   "/VMENU/MUSIC/TRACKS.TXT"
#define MAX_TRACKS  64
#define LIST_MAX    3072
#define CHUNK       512
#define FEED_MAX    768         /* most bytes sent a frame (a frame plays ~296) */

#define T_LED       16          /* 6 tiles: off/on x green, yellow, red */
#define T_HEAD      40          /* 30 x 2 */
#define T_NUM       100         /* 21 x 2: genre and place in it */
#define T_TITLE     150         /* 21 x 4 */
#define T_ARTIST    260         /* 21 x 2 */
#define T_ALBUM     520         /* 21 x 2 */
#define T_YEAR      570         /* 21 x 2 */
#define T_ART       1000        /* 14 x 14: the album cover, palettes 1-2 */
#define ART_X       2           /* tiles */
#define ART_Y       4
#define COL_X       136         /* the text column, pixels */
#define COL_W       168
#define T_NEXT      320         /* 36 x 2 */
#define T_TIME      400         /* 10 x 2 */
#define T_HINT      430         /* 30 x 2 */
#define T_BARPX     500         /* 1 tile: progress bar */

#define BARS        36
#define BAR_ROWS    5
#define BAR_TOP     19          /* plane rows 19-23 */

/* The player (tools/z80juke.py): sets up the DAC, then a counted loop of
 * 100 + 13 * N + pad Z80 cycles a sample. N and the pad are set from a
 * measurement (calibrate()): the cycle count in the Z80 manual says 204 for
 * 17547 Hz, but BlastEm ran that 12% fast, and only the console can say which
 * is right. */
static const u8 z80_prog[] = {  /* tools/z80juke.py */
    0xF3, 0x31, 0xF0, 0x0F, 0x3E, 0x2B, 0x32, 0x00, 0x40, 0xCD, 0x63, 0x00,
    0x3E, 0x80, 0x32, 0x01, 0x40, 0xCD, 0x63, 0x00, 0x3E, 0xB6, 0x32, 0x02,
    0x40, 0xCD, 0x63, 0x00, 0x3E, 0xC0, 0x32, 0x03, 0x40, 0xCD, 0x63, 0x00,
    0x3E, 0x2A, 0x32, 0x00, 0x40, 0xCD, 0x63, 0x00, 0x21, 0x00, 0x10, 0x11,
    0x01, 0x40, 0x22, 0xF0, 0x0F, 0xED, 0x4B, 0xF2, 0x0F, 0x79, 0xBD, 0x20,
    0x04, 0x78, 0xBC, 0x28, 0x1D, 0x7E, 0x12, 0x2C, 0x20, 0x08, 0x24, 0x7C,
    0xFE, 0x20, 0x20, 0x02, 0x26, 0x10, 0x06, 0x08, 0x10, 0xFE, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0xD4, 0x3E, 0x80,
    0x12, 0x18, 0xEB, 0x3A, 0x00, 0x40, 0x17, 0x38, 0xFA, 0xC9,
};
#define Z80_WAIT_AT  0x4F   /* ld b,N operand */
#define Z80_PAD_AT   0x52   /* 10 pad bytes */

static u8 list_buf[LIST_MAX];
static u8 *t_file[MAX_TRACKS], *t_title[MAX_TRACKS], *t_artist[MAX_TRACKS];
static u8 *t_album[MAX_TRACKS], *t_year[MAX_TRACKS], *t_genre[MAX_TRACKS];
#define MAX_GENRES  8
static u8 *genres[MAX_GENRES];
static u8 ngenres, gsel;        /* gsel 0 = all */
static u8 ntracks, track, paused, playing;
static u8 is_fm;                /* the open track is an .FMS */
static u8 z80_fm;               /* the Z80 runs the FM driver (menu sounds held) */
/* The PCM player's buffers and the FM player's state share this RAM: one plays at a time. */
static union {
    struct { u8 chunk[CHUNK]; u8 stage[FEED_MAX]; } pcm;
    FmWork fm;
} wk __attribute__((aligned(4)));
#define chunk   wk.pcm.chunk
#define stage   wk.pcm.stage
static u16 chunk_pos, chunk_len;
static u32 left, total, sent;
static u16 wptr;                /* 0x1000-0x1FFF */
static u8 level[BARS], shown[BARS];
static u16 head_w, num_w, title_w, artist_w, album_w, year_w, next_w, time_w, hint_w;
static u16 last_secs;

/* ------------------------------------------------------------------ Z80 */

static void bus_take(void) {
    u16 t = 0;
    Z80_BUSREQ = 0x100;
    while ((Z80_BUSREQ & 0x100) && ++t < 10000) ;
}

static void bus_give(void) { Z80_BUSREQ = 0; }

/* Loads the player, resets the Z80 (and with it the YM), sets up the DAC and
 * lets the Z80 run. The ring starts empty: silence until it is fed. */
static u8 cal_n, cal_pad;   /* the loop's delay: djnz count, pad cycles (35-47); no initialisers: .data is in ROM */

static void z80_start(void) {
    u16 i;
    bus_take();
    {
        /* two pointers: GCC 16 turned the indexed form into
         * move.b (a0)+,(0,a0,d0.l), which on a 68000 writes one byte too high */
        const u8 *src = z80_prog;
        vu8 *dst = Z80_RAM;
        for (i = 0; i < sizeof (z80_prog); i++) {
            *dst++ = *src++;
            __asm__ volatile ("" : "+a" (src), "+a" (dst));
        }
    }
    Z80_RAM[Z80_WAIT_AT] = cal_n;
    {
        /* the pad: 5 pairs of 7 (ld a,0), 8 (nop nop) or 12 (jr +0) cycles */
        u8 extra = cal_pad - 35, c = extra / 5, b = extra % 5, k;
        for (k = 0; k < 5; k++) {
            u8 at = Z80_PAD_AT + k * 2;
            if (k < c) { Z80_RAM[at] = 0x18; Z80_RAM[at + 1] = 0x00; }
            else if (k < c + b) { Z80_RAM[at] = 0x00; Z80_RAM[at + 1] = 0x00; }
            else { Z80_RAM[at] = 0x3E; Z80_RAM[at + 1] = 0x00; }
        }
    }
    Z80_RAM[0xFF0] = 0x00; Z80_RAM[0xFF1] = 0x10;
    Z80_RAM[0xFF2] = 0x00; Z80_RAM[0xFF3] = 0x10;
    wptr = 0x1000;
    /* the usual order: reset on, bus back, reset off; the Z80 then sets up the DAC itself */
    Z80_RESET = 0;
    bus_give();
    for (i = 0; i < 64; i++) __asm__ volatile ("nop");
    Z80_RESET = 0x100;
}

/* Stops the Z80 and hands the chips back to the menu's sounds. */
static void z80_stop(void) {
    u16 i;
    if (z80_fm) {
        fm_quiet();                     /* keys off, PSG off, Z80 in reset */
        z80_fm = 0;
    }
    bus_take();
    Z80_RESET = 0;
    for (i = 0; i < 64; i++) __asm__ volatile ("nop");
    snd_init();                         /* releases reset, keeps the bus, re-patches FM */
    sfx_hold(0);                        /* menu sounds back */
}

/* ------------------------------------------------------------------ tracks */

static void parse_list(u16 len) {
    u16 i = 0;
    ntracks = 0;
    while (i < len && ntracks < MAX_TRACKS) {
        u8 f = 0;
        t_file[ntracks] = list_buf + i;
        t_title[ntracks] = t_artist[ntracks] = t_album[ntracks] = t_year[ntracks] = t_genre[ntracks] = (u8 *) "";
        while (i < len && list_buf[i] != '\n' && list_buf[i] != '\r') {
            if (list_buf[i] == '|') {
                list_buf[i] = 0;
                if (f == 0) t_title[ntracks] = list_buf + i + 1;
                else if (f == 1) t_artist[ntracks] = list_buf + i + 1;
                else if (f == 2) t_album[ntracks] = list_buf + i + 1;
                else if (f == 3) t_year[ntracks] = list_buf + i + 1;
                else if (f == 4) t_genre[ntracks] = list_buf + i + 1;
                f++;
            }
            i++;
        }
        while (i < len && (list_buf[i] == '\n' || list_buf[i] == '\r')) list_buf[i++] = 0;
        if (t_file[ntracks][0]) {
            if (!t_title[ntracks][0]) t_title[ntracks] = t_file[ntracks];
            ntracks++;
        }
    }
}

static u8 fms_name(const u8 *f) {
    u16 n = str_len(f);
    return n > 4 && f[n - 4] == '.' && (f[n - 3] | 32) == 'f' && (f[n - 2] | 32) == 'm' && (f[n - 1] | 32) == 's';
}

static u8 same(const u8 *a, const u8 *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void find_genres(void) {
    u8 i, g;
    ngenres = 0;
    for (i = 0; i < ntracks; i++) {
        if (!t_genre[i][0]) continue;
        for (g = 0; g < ngenres && !same(genres[g], t_genre[i]); g++) ;
        if (g == ngenres && ngenres < MAX_GENRES) genres[ngenres++] = t_genre[i];
    }
}

static u8 in_genre(u8 i) { return !gsel || same(t_genre[i], genres[gsel - 1]); }

/* the next (dir 1) or previous (dir -1) track in the chosen genre */
static u8 step_track(u8 from, s8 dir) {
    u8 i, t = from;
    for (i = 0; i < ntracks; i++) {
        t = (u8) ((t + ntracks + dir) % ntracks);
        if (in_genre(t)) return t;
    }
    return from;
}

/* The cover: /VMENU/MUSIC/ART/<file name without extension>.VMA (tools/mkfms.py), 14 x 14 tiles in
 * two palettes. Read whole before the track opens (the card has one file open at a time). */
static void load_art(void) {
    u8 path[PATH_MAX], *d;
    const u8 *f = t_file[track];
    u16 i;
    str_copy(path, (const u8 *) "/VMENU/MUSIC/ART/", PATH_MAX);
    d = path + str_len(path);
    while (*f && *f != '.' && d < path + PATH_MAX - 5) *d++ = *f++;
    str_copy(d, (const u8 *) ".VMA", 5);
    plane_fill(VRAM_PLANE_B, ART_X, ART_Y, 14, 14, 0);
    if (vma_open_path(path)) return;
    if (vma.w > 14 || vma.h > 14 || vma.npal > 2) { vma_close(); return; }
    while (!vma_step(T_ART, 196)) ;
    for (i = 0; i < 32; i++) pal_now(16 + i, vma.pal[i]);
    pal_commit();
    plane_put(VRAM_PLANE_B, ART_X, ART_Y, (1 << 13) + T_ART, 0, 0);
}

static u8 open_track(void) {
    u8 path[PATH_MAX];
    str_copy(path, (const u8 *) "/VMENU/MUSIC/", PATH_MAX);
    str_append(path, t_file[track], PATH_MAX);
    is_fm = fms_name(t_file[track]);
    sent = 0;
    if (is_fm) {
        total = left = 0;
        chunk_pos = chunk_len = 0;
        if (fm_open(&wk.fm, path)) { fs_stream_close(); return 1; }
        return 0;
    }
    if (fs_stream_open(path, &total)) { total = left = 0; return 1; }
    left = total;
    sent = 0;
    chunk_pos = chunk_len = 0;
    return 0;
}

/* bytes to `dst` in Z80 RAM; the bus must be ours. Two pointers and a
 * barrier: GCC 16 turns an indexed copy into move.b (a0)+,(0,a0,d0.l), which
 * on a 68000 writes one byte too high. */
static void z80_copy(u16 dst, const u8 *src, u16 n) {
    vu8 *d = Z80_RAM + dst;
    while (n--) {
        *d++ = *src++;
        __asm__ volatile ("" : "+a" (src), "+a" (d));
    }
}

/* Tops the Z80's ring up. The Z80 stops while the 68000 has its bus, and the
 * music with it, so the bus is held only for a tight copy: the card reads and
 * the meter happen outside. */
static void feed(void) {
    u16 r, room, n = 0, i, k, per, first;
    bus_take();
    r = Z80_RAM[0xFF0] | (Z80_RAM[0xFF1] << 8);
    bus_give();
    room = (r - wptr - 1) & 0x0FFF;
    if (room > FEED_MAX) room = FEED_MAX;
    while (n < room) {
        u16 take;
        if (chunk_pos == chunk_len) {
            if (!left) break;
            chunk_len = left > CHUNK ? CHUNK : (u16) left;
            if (fs_stream_read(chunk, chunk_len)) { left = 0; chunk_len = 0; break; }
            left -= chunk_len;
            chunk_pos = 0;
        }
        take = chunk_len - chunk_pos;
        if (take > room - n) take = room - n;
        memcpy(stage + n, chunk + chunk_pos, take);
        chunk_pos += take;
        n += take;
    }
    if (!n) return;
    first = 0x2000 - wptr;
    if (first > n) first = n;
    bus_take();
    z80_copy(wptr, stage, first);
    if (n > first) z80_copy(0x1000, stage + first, n - first);
    wptr += n;
    if (wptr >= 0x2000) wptr -= 0x1000;
    Z80_RAM[0xFF2] = wptr & 0xFF;
    Z80_RAM[0xFF3] = wptr >> 8;
    bus_give();
    sent += n;
    /* the meter: BARS slices of this frame's sound, loudest sample in each */
    per = n / BARS;
    if (!per) per = 1;
    for (k = 0, i = 0; k < BARS && i < n; k++) {
        u16 end = i + per;
        u8 m = 0;
        if (end > n) end = n;
        for (; i < end; i += 2) {
            u8 v = stage[i] >= 128 ? stage[i] - 128 : 128 - stage[i];
            if (v > m) m = v;
        }
        i = end;
        level[k] = m;
    }
}

static u8 drained(void) {
    u16 r;
    bus_take();
    r = Z80_RAM[0xFF0] | (Z80_RAM[0xFF1] << 8);
    bus_give();
    return r == wptr;
}

/* ------------------------------------------------------------------ drawing */

static u16 text_box(u16 tile, u8 wt, u8 ht, const Font *f, s16 y, const u8 *s, const Ramp r, u16 maxw) {
    Canvas c = cv(wt, ht);
    s16 x;
    canvas_clear(&c, 0);
    x = text_draw_fit(&c, f, 0, y, s, 120, r, maxw);
    canvas_upload(&c, tile);
    return x + 2;
}

/* the title as big as it fits: DIN 32 on one line, else Avenir Heavy on one or two lines */
static void draw_title(const u8 *t) {
    Canvas c = cv(21, 4);
    u8 up[48];
    u16 n;
    str_copy(up, t, sizeof (up));
    upper(up);
    n = str_len(up);
    canvas_clear(&c, 0);
    if (text_width(&f_title, up, n) <= COL_W) {
        title_w = text_draw(&c, &f_title, 0, 0, up, n, white, COL_W) + 2;
    } else if (text_width(&f_heavy, up, n) <= COL_W) {
        title_w = text_draw(&c, &f_heavy, 0, 8, up, n, white, COL_W) + 2;
    } else {
        u16 cut = n / 2, w1, w2;
        while (cut > 0 && up[cut] != ' ') cut--;
        if (!cut) cut = n / 2;
        w1 = text_draw_fit(&c, &f_heavy, 0, 0, up, cut, white, COL_W);
        w2 = text_draw_fit(&c, &f_heavy, 0, 16, up + cut + 1, n - cut - 1, white, COL_W);
        title_w = (w1 > w2 ? w1 : w2) + 2;
    }
    canvas_upload(&c, T_TITLE);
}

static void draw_track(void) {
    u8 line[64], k, pos = 0, cnt = 0;
    for (k = 0; k < ntracks; k++) if (in_genre(k)) { cnt++; if (k == track) pos = cnt; }
    str_copy(line, gsel ? genres[gsel - 1] : (const u8 *) "All music", sizeof (line));
    upper(line);
    k = (u8) str_len(line);
    line[k++] = ' '; line[k++] = ' ';
    line[k++] = '0' + pos / 10; line[k++] = '0' + pos % 10;
    line[k++] = ' '; line[k++] = '/'; line[k++] = ' ';
    line[k++] = '0' + cnt / 10; line[k++] = '0' + cnt % 10;
    line[k] = 0;
    num_w = text_box(T_NUM, 21, 2, &f_smallb, 3, line, dim, COL_W);
    draw_title(t_title[track]);
    str_copy(line, t_artist[track], sizeof (line));
    upper(line);
    artist_w = text_box(T_ARTIST, 21, 2, &f_smallb, 3, line, lime, COL_W);
    album_w = text_box(T_ALBUM, 21, 2, &f_small, 3, t_album[track], light, COL_W);
    str_copy(line, t_year[track], sizeof (line));
    if (t_year[track][0] && t_genre[track][0]) str_append(line, (const u8 *) "   ", sizeof (line));
    str_append(line, t_genre[track], sizeof (line));
    year_w = text_box(T_YEAR, 21, 2, &f_small, 3, line, dim, COL_W);
    str_copy(line, (const u8 *) "NEXT   ", sizeof (line));
    k = step_track(track, 1);
    if (k != track) {
        str_append(line, t_title[k], sizeof (line));
        if (t_artist[k][0]) { str_append(line, (const u8 *) "  -  ", sizeof (line)); str_append(line, t_artist[k], sizeof (line)); }
    } else line[0] = 0;
    next_w = text_box(T_NEXT, 36, 2, &f_small, 3, line, dim, 284);
    last_secs = 0xFFFF;
    head_w = text_box(T_HEAD, 30, 2, &f_smallb, 3, (const u8 *) "MUSIC", dim, 200);
}

static void draw_time(void) {
    u8 s[16];
    u16 a = (u16) (is_fm ? fm_elapsed() / 60 : sent / JUKE_RATE), b = (u16) (is_fm ? fm_length() / 60 : total / JUKE_RATE), i = 0;
    if (a == last_secs) return;
    last_secs = a;
    s[i++] = '0' + a / 60 % 10; s[i++] = ':'; s[i++] = '0' + a % 60 / 10; s[i++] = '0' + a % 10;
    s[i++] = ' '; s[i++] = '/'; s[i++] = ' ';
    s[i++] = '0' + b / 60 % 10; s[i++] = ':'; s[i++] = '0' + b % 60 / 10; s[i++] = '0' + b % 10;
    s[i] = 0;
    time_w = text_box(T_TIME, 10, 2, &f_smallb, 3, s, light, 78);
}

static void draw_hints(void) {
    Canvas c = cv(30, 2);
    s16 x = 0;
    canvas_clear(&c, 0);
    x = hint(&c, x, 'A', 6, paused ? "PLAY" : "PAUSE");
    x = hint(&c, x + 8, 'B', 2, "BACK");
    x = text_draw(&c, &f_smallb, x + 12, 3, (const u8 *) "D-PAD  SONG / GENRE", 19, light, 238);
    canvas_upload(&c, T_HINT);
    hint_w = x + 2;
}

static void meter(void) {
    u8 b, row;
    for (b = 0; b < BARS; b++) {
        u8 v = level[b] > 8 ? (level[b] - 8) / 22 + 1 : 0;   /* 0-5 */
        if (v > BAR_ROWS) v = BAR_ROWS;
        if (paused || !playing) v = 0;
        if (v > shown[b]) shown[b] = v;
        else if (shown[b] && (b + (u8) last_secs) & 1) shown[b]--;   /* falls slower than it rises */
        level[b] = 0;
    }
    for (row = 0; row < BAR_ROWS; row++) {
        u8 lit = BAR_ROWS - row;        /* this row lights at this level */
        u8 hue = row < 1 ? 2 : row < 2 ? 1 : 0;
        VDP_CTRL32 = VRAM_WR(VRAM_PLANE_A + (BAR_TOP + row) * 128 + 2 * 2);
        for (b = 0; b < BARS; b++) {
            u16 e = (3 << 13) | (T_LED + (shown[b] >= lit ? 3 + hue : hue));
            VDP_DATA16 = e;
        }
    }
}

/* ------------------------------------------------------------------ speed */

/* Fills the ring with silence, leaves the Z80 alone for 8 frames and counts
 * how many samples it took: the loop's real speed, with no bus stalls in it.
 * Then sets the loop so it plays at JUKE_RATE. Once a boot (about 0.2 s). */
static u8 calibrated;

static void calibrate(void) {
    u16 r0, r1, f, k;
    u32 got, clk, fps1000, actual10, off10, want10, d;
    u8 pal = (*(vu16 *) 0xC00004) & 1;
    cal_n = 8;
    cal_pad = 40;                       /* the manual says 244 cycles */
    z80_start();
    memset(stage, 0x80, sizeof (stage));
    bus_take();
    for (k = 0; k < 5; k++) z80_copy(0x1000 + k * FEED_MAX, stage, k < 4 ? FEED_MAX : 0x0FFF - 4 * FEED_MAX);
    wptr = 0x1FFF;
    Z80_RAM[0xFF2] = 0xFF;
    Z80_RAM[0xFF3] = 0x1F;
    bus_give();
    frame_end();
    bus_take();
    r0 = Z80_RAM[0xFF0] | (Z80_RAM[0xFF1] << 8);
    bus_give();
    for (f = 0; f < 8; f++) frame_end();
    bus_take();
    r1 = Z80_RAM[0xFF0] | (Z80_RAM[0xFF1] << 8);
    bus_give();
    got = (r1 - r0) & 0x0FFF;
    if (got < 500 || r1 == wptr) return;    /* did not run, or ran dry: keep the manual's numbers */
    clk = pal ? 3546895UL : 3579545UL;
    fps1000 = pal ? 49701UL : 59922UL;
    /* samples a second = got * fps / 8; actual cycles a sample x10 */
    actual10 = clk * 10 / (got * fps1000 / 8000UL);
    off10 = 2440 > actual10 ? 2440 - actual10 : 0;     /* what the manual over-counts */
    want10 = clk * 10 / JUKE_RATE;
    d = (want10 + off10 + 5) / 10;      /* manual cycles to ask for */
    if (d < 160 || d > 320) return;
    cal_pad = 35 + (u8) ((d - 135) % 13);
    cal_n = (u8) ((d - 100 - cal_pad) / 13);
    calibrated = 1;
}

/* ------------------------------------------------------------------ screen */

static void start_track(void) {
    u8 tries;
    if (z80_fm) {                       /* the last song's notes off before anything else */
        fm_quiet();
        z80_fm = 0;
    }
    for (tries = 0; tries < ntracks; tries++) {
        load_art();
        if (!open_track()) break;
        track = step_track(track, 1);
    }
    paused = 0;
    playing = tries < ntracks;
    if (playing && is_fm) {
        sfx_hold(1);                    /* the Z80 owns the YM2612 now */
        z80_fm = 1;
        fm_begin();
    } else {
        sfx_hold(0);
        if (!calibrated) {
            calibrate();                /* once a boot, the first time a PCM track plays */
            if (!calibrated) { cal_n = 5; cal_pad = 39; }  /* 100 + 65 + 39 = 204, by the manual */
        }
        z80_start();
    }
    draw_track();
    draw_hints();
    if (playing && !is_fm) feed();
}

static void screen_init(void) {
    u16 i;
    Canvas c;
    vblank_hook = 0;
    vdp_display(0);
    spr_reset();
    spr_commit();
    plane_fill(VRAM_PLANE_A, 0, 0, 64, 32, 0);
    plane_fill(VRAM_PLANE_B, 0, 0, 64, 32, 0);
    *(vu16 *) 0xC00004 = 0x8C81;
    *(vu16 *) 0xC00004 = 0x8B00;
    *(vu16 *) 0xC00004 = 0x8700;
    for (i = 0; i < 64; i++) pal_now(i, 0);
    for (i = 1; i < 16; i++) pal_now(i, ui_pal[i]);
    pal_now(48 + 4, RGB(1, 1, 1));      /* LED off */
    pal_now(48 + 7, RGB(1, 6, 1));      /* green */
    pal_now(48 + 8, RGB(7, 6, 0));      /* yellow */
    pal_now(48 + 9, RGB(7, 1, 0));      /* red */
    pal_now(48 + 1, RGB(0, 1, 0));      /* off tints, so the meter reads as unlit LEDs */
    pal_now(48 + 2, RGB(1, 1, 0));
    pal_now(48 + 3, RGB(1, 0, 0));
    pal_commit();
    /* LED tiles: 0-2 off (green, yellow, red tints), 3-5 lit */
    c = cv(6, 1);
    canvas_clear(&c, 0);
    for (i = 0; i < 3; i++) canvas_rect(&c, i * 8, 2, 7, 5, 1 + i);
    for (i = 0; i < 3; i++) canvas_rect(&c, 24 + i * 8, 2, 7, 5, 7 + i);
    canvas_upload(&c, T_LED);
    c = cv(4, 1);
    canvas_clear(&c, 0);
    canvas_rect(&c, 0, 3, 32, 2, 6);    /* a 2-pixel lime line: 4 tiles */
    canvas_upload(&c, T_BARPX);
    canvas_clear(&c, 0);
    canvas_rect(&c, 0, 3, 32, 2, 4);    /* the part still to play, dim */
    canvas_upload(&c, T_BARPX + 4);
    for (i = 0; i < BARS; i++) level[i] = shown[i] = 0;
    meter();
    vdp_display(1);
}

static void screen_frame(void) {
    Canvas c;
    u16 w;
    spr_reset();
    c = cv(30, 2); spr_canvas_w(&c, 16, 10, T_HEAD, SPR_PRIO, head_w);
    c = cv(30, 2); spr_canvas_w(&c, 304 - hint_w, 10, T_HINT, SPR_PRIO, hint_w);
    c = cv(21, 2); spr_canvas_w(&c, COL_X, 30, T_NUM, SPR_PRIO, num_w);
    c = cv(21, 4); spr_canvas_w(&c, COL_X, 46, T_TITLE, SPR_PRIO, title_w);
    c = cv(21, 2); spr_canvas_w(&c, COL_X + 1, 82, T_ARTIST, SPR_PRIO, artist_w);
    c = cv(21, 2); spr_canvas_w(&c, COL_X + 1, 96, T_ALBUM, SPR_PRIO, album_w);
    c = cv(21, 2); spr_canvas_w(&c, COL_X + 1, 108, T_YEAR, SPR_PRIO, year_w);
    /* progress: a lime line in the text column, under the song's details */
    if (is_fm) w = fm_length() ? (u16) (fm_elapsed() * COL_W / (fm_length() + 1)) : 0;
    else w = total ? (u16) ((sent >> 4) * COL_W / ((total >> 4) + 1)) : 0;
    {
        s16 x;
        w &= ~7;
        for (x = 0; x + 32 <= (s16) w; x += 32) spr_add(COL_X + x, 126, 4, 1, SPR_PRIO | T_BARPX);
        for (; x < (s16) w; x += 8) spr_add(COL_X + x, 126, 1, 1, SPR_PRIO | T_BARPX);
        for (; x < COL_W && (x & 31); x += 8) spr_add(COL_X + x, 126, 1, 1, SPR_PRIO | (T_BARPX + 4));
        for (; x + 32 <= COL_W; x += 32) spr_add(COL_X + x, 126, 4, 1, SPR_PRIO | (T_BARPX + 4));
        for (; x < COL_W; x += 8) spr_add(COL_X + x, 126, 1, 1, SPR_PRIO | (T_BARPX + 4));
    }
    c = cv(10, 2); spr_canvas_w(&c, COL_X, 132, T_TIME, SPR_PRIO, time_w);
    c = cv(36, 2); spr_canvas_w(&c, 16, 198, T_NEXT, SPR_PRIO, next_w);
}

void jukebox(void) {
    u16 len, keys;
    if (fs_read_file((const u8 *) LIST_FILE, list_buf, LIST_MAX - 1, &len) || !len) {
        toast((const u8 *) "No music yet: see tools/mkmusic.py");
        return;
    }
    list_buf[len] = 0;
    parse_list(len);
    if (!ntracks) return;
    find_genres();
    if (gsel > ngenres) gsel = 0;
    if (track >= ntracks || !in_genre(track)) track = step_track(track % ntracks, 1);
    screen_init();
    start_track();
    for (;;) {
        if (playing && !paused && !is_fm) feed();
        draw_time();
        screen_frame();
        meter();
        frame_end();
        if (playing && is_fm) {         /* right after the vertical blank: an even 60 Hz */
            fm_frame();
            fm_levels(level, BARS);
        }
        keys = pad_poll() | usb_poll();
        if (keys & PAD_B) break;
        if (keys & (PAD_A | PAD_START)) {
            if (!playing) { start_track(); continue; }
            paused ^= 1;
            if (is_fm) fm_pause(paused);
            else if (paused) bus_take();     /* the Z80 stops where it is: the DAC holds, silence */
            else bus_give();
            draw_hints();
        }
        if (keys & (PAD_LEFT | PAD_RIGHT) && ngenres > 1) {
            u8 k;
            fs_stream_close();
            gsel = (u8) ((gsel + (keys & PAD_LEFT ? ngenres : 1)) % (ngenres + 1));
            for (k = 0; k < ntracks && !in_genre(k); k++) ;
            track = k < ntracks ? k : 0;    /* the genre's first song */
            sfx(SFX_MOVE);
            start_track();
        } else if (keys & (PAD_UP | PAD_DOWN)) {
            fs_stream_close();
            track = step_track(track, (keys & PAD_UP) ? -1 : 1);
            sfx(SFX_MOVE);              /* held (silent) while the FM driver has the chip */
            start_track();
        }
        if (playing && !paused && (is_fm ? fm_done() : !left && chunk_pos == chunk_len && drained())) {
            fs_stream_close();
            track = step_track(track, 1);   /* on to the next, like an album */
            start_track();
        }
    }
    fs_stream_close();
    z80_stop();
    vdp_display(0);
    spr_reset();
    spr_commit();
    plane_fill(VRAM_PLANE_A, 0, 0, 64, 32, 0);
    plane_fill(VRAM_PLANE_B, 0, 0, 64, 32, 0);
    for (len = 0; len < 64; len++) pal_now(len, 0);
    pal_commit();
}
