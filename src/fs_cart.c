/* SD card access through the Mega EverDrive Pro's I/O (Krikzz's everdrive.c). */
#include "fs.h"
#include "everdrive.h"
#include "launch.h"
#include "dbg.h"

/* The cart sorts the folder for us. We keep our own index so Mac junk files
 * ("._name", ".DS_Store") stay hidden without changing anything on the card. */
static u16 visible[MAX_ENTRIES];
static u16 visible_count;
static u8 name_buf[NAME_MAX + 2] __attribute__((aligned(4)));
#define SCAN_BATCH 20

u8 fs_init(void) {
    /* Stop the Mega-CD sub-CPU, like Krikzz's OS on every start (krikzz-os.dat 0xCE10/0xD008: clr.w 0xA12000;
     * the cart answers there). After Reset from a CD game it is still running the game's CD program, and
     * this menu then hung on a purple dot screen. */
    *(volatile u16 *) 0xA12000 = 0;
    return ed_init();
}

const u8 *fs_backend_name(void) {
    return (const u8 *) "SD";
}

u8 fs_open_dir(const u8 *path, u16 *count) {
    u8 resp;
    u16 size, i;
    FileInfo inf;

    dbg("open_dir "); dbg((const char *) path); dbg("\n");
    resp = ed_cmd_dir_load((u8 *) path, DIR_OPT_SORTED | DIR_OPT_HIDESYS);
    dbg_hex("dir_load resp", resp);
    if (resp) return resp;
    ed_cmd_dir_get_size(&size);

    /* Scan the names: only folders and games are listed (no "._" Mac files,
     * saves, text files, or a CD image's .bin tracks next to its .cue). */
    visible_count = 0;
    inf.file_name = name_buf;
    {
        u8 cue = 0, at_root = path[0] == '/' && path[1] == 0, k;
        u16 j;
        /* Ask for records in batches: the cart refuses big requests (error 0x82). */
        for (i = 0; i < size; i++) {
            if ((i % SCAN_BATCH) == 0) ed_cmd_dir_get_recs(i, min(SCAN_BATCH, size - i), NAME_MAX);
            resp = ed_rx_next_rec(&inf);
            if (resp) { dbg_hex("rec err", resp); dbg_hex("at", i); return resp; }
            k = fs_shown(name_buf, inf.is_dir, at_root);
            if (k == 3) { cue = 1; k = 1; }
            if (k && visible_count < MAX_ENTRIES) visible[visible_count++] = i | (k == 2 ? 0x8000 : 0);
        }
        for (i = j = 0; i < visible_count; i++) {
            if (!(visible[i] & 0x8000)) visible[j++] = visible[i];
            else if (!cue) visible[j++] = visible[i] & 0x7FFF;
        }
        visible_count = j;
    }
    *count = visible_count;
    dbg_hex("dir size", size);
    dbg_hex("visible", visible_count);
    return 0;
}

u8 fs_get_entry(u16 index, Entry *e) {
    u8 resp;
    FileInfo inf;

    if (index >= visible_count) return 0x50;
    inf.file_name = name_buf;
    ed_cmd_dir_get_recs(visible[index], 1, NAME_MAX);
    resp = ed_rx_next_rec(&inf);
    if (resp) return resp;
    str_copy(e->name, name_buf, NAME_MAX + 1);
    e->is_dir = inf.is_dir ? 1 : 0;
    return 0;
}

/* The cart has ONE open file. A picture streams over many frames while other
 * code reads small files (the old Shelf theme's spines read META, CRT playtest
 * 2026-12-17: the box then loaded garbage). Every one-off file call parks the stream
 * (close, keep path + position) and puts it back after (reopen + seek). */
static u8 stream_open;
static u8 stream_path[160];
static u32 stream_pos;

static u8 park(void) {
    if (!stream_open) return 0;
    ed_cmd_file_close();
    return 1;
}

static void unpark(u8 was) {
    if (!was) return;
    if (ed_cmd_file_open(stream_path, FA_READ) || (stream_pos && ed_cmd_file_set_ptr(stream_pos)))
        stream_open = 0;                /* gone: the next stream read fails cleanly */
}

u8 fs_read_at(const u8 *path, u32 off, void *dst, u16 len) {
    u8 was = park();
    u8 resp = ed_cmd_file_open((u8 *) path, FA_READ);
    if (!resp && off) resp = ed_cmd_file_set_ptr(off);
    if (!resp) resp = ed_cmd_file_read(dst, len);
    ed_cmd_file_close();
    unpark(was);
    return resp;
}

static u8 read_file(const u8 *path, u8 *dst, u16 max, u16 *len) {
    u8 resp;
    u32 size;

    dbg("read "); dbg((const char *) path); dbg("\n");
    resp = ed_file_get_size((u8 *) path, &size);
    dbg_hex("size resp", resp); dbg_hex("size", size);
    if (resp) return resp;
    if (size > max) size = max;
    resp = ed_cmd_file_open((u8 *) path, FA_READ);
    if (resp) return resp;
    resp = ed_cmd_file_read(dst, size);
    dbg_hex("read resp", resp);
    ed_cmd_file_close();
    if (resp) return resp;
    *len = size;
    return 0;
}

u8 fs_read_file(const u8 *path, u8 *dst, u16 max, u16 *len) {
    u8 was = park(), resp = read_file(path, dst, max, len);
    unpark(was);
    return resp;
}

u8 fs_stream_open(const u8 *path, u32 *size) {
    u8 resp;
    u16 i;
    if (stream_open) fs_stream_close();
    resp = ed_file_get_size((u8 *) path, size);
    if (resp) return resp;
    for (i = 0; path[i] && i < sizeof (stream_path) - 1; i++) stream_path[i] = path[i];
    stream_path[i] = 0;
    stream_pos = 0;
    resp = ed_cmd_file_open((u8 *) path, FA_READ);
    if (!resp) stream_open = 1;
    return resp;
}

u8 fs_stream_read(void *dst, u16 len) {
    u8 resp;
    if (!stream_open) return 0x71;
    resp = ed_cmd_file_read(dst, len);
    stream_pos += len;
    return resp;
}

void fs_stream_close(void) {
    if (stream_open) ed_cmd_file_close();
    stream_open = 0;
}

u8 fs_write_file(const u8 *path, const u8 *src, u16 len) {
    u8 resp, was = park();
    resp = ed_cmd_file_open((u8 *) path, FA_WRITE | FA_CREATE_ALWAYS);
    if (!resp) {
        resp = ed_cmd_file_write((void *) src, len);
        ed_cmd_file_close();
    }
    unpark(was);
    return resp;
}

/* Overwrite len bytes at off in an existing file (the folder lists' header). */
u8 fs_write_at(const u8 *path, u32 off, const void *src, u16 len) {
    u8 was = park();
    u8 resp = ed_cmd_file_open((u8 *) path, FA_WRITE | FA_OPEN_EXISTING);
    if (!resp) {
        if (off) resp = ed_cmd_file_set_ptr(off);
        if (!resp) resp = ed_cmd_file_write((void *) src, len);
        ed_cmd_file_close();
    }
    unpark(was);
    return resp;
}

/* Add to the end of a file, making it if needed (the deleted-games log). */
u8 fs_append(const u8 *path, const void *src, u16 len) {
    u8 was = park();
    u8 resp = ed_cmd_file_open((u8 *) path, FA_WRITE | FA_OPEN_APPEND);
    if (!resp) {
        resp = ed_cmd_file_write((void *) src, len);
        ed_cmd_file_close();
    }
    unpark(was);
    return resp;
}

u8 fs_delete(const u8 *path) {
    u8 was = park(), resp = ed_cmd_file_del((u8 *) path);
    unpark(was);
    return resp;
}

void ed_fifo_flush();
void fs_flush(void) { ed_fifo_flush(); }

/* ---- save states: whole .SAV files (0x34000 bytes) go through the cart's buffers.
 * In menu mode the CPU sees the save-state buffer (ADDR_FCI_SST_BF) at 0x080000
 * was assumed; it isn't (2026-12-18 on the cart): see fs_map / fs_peek. */
#define BUF_MAX     0x40000UL

u8 fs_info(const u8 *path, u32 *size, u16 *date, u16 *time) {
    FileInfo inf;
    u8 resp, was = park();
    inf.file_name = name_buf;
    resp = ed_cmd_file_info((u8 *) path, &inf);
    unpark(was);
    if (resp) return resp;
    if (inf.is_dir) return 1;
    *size = inf.size;
    *date = inf.date;
    *time = inf.time;
    return 0;
}

static u8 load_to(const u8 *path, u32 addr, u32 *len) {
    u32 size;
    u16 d, t;
    u8 resp = fs_info(path, &size, &d, &t);
    if (resp) return resp;
    if (!size || size > BUF_MAX) return 0x61;
    resp = ed_cmd_file_open((u8 *) path, FA_READ);
    if (resp) return resp;
    resp = ed_cmd_file_read_mem(addr, size);
    ed_cmd_file_close();
    *len = size;
    return resp;
}

u8 fs_map(const u8 *path, const u8 **base) {
    /* the console can't see the save-state buffer in menu mode: it stays there and
     * fs_peek copies pieces into RAM through the cart's controller */
    u8 was = park(), resp;
    u32 len = 0;
    resp = load_to(path, ADDR_FCI_SST_BF, &len);
    if (!resp && len < 0x20240) resp = 0x63;
    unpark(was);
    *base = 0;
    return resp;
}

void fs_peek(const u8 *base, u32 off, void *dst, u16 len) {
    (void) base;
    ed_cmd_mem_rd(ADDR_FCI_SST_BF + off, dst, len);
}

u8 fs_copy(const u8 *src, const u8 *dst) {
    u8 was = park(), resp;
    u32 len = 0;
    resp = load_to(src, ADDR_FCI_DBUF, &len);
    if (!resp) resp = ed_cmd_file_open((u8 *) dst, FA_WRITE | FA_CREATE_ALWAYS);
    if (!resp) {
        resp = ed_cmd_file_write_mem(ADDR_FCI_DBUF, len);
        ed_cmd_file_close();
    }
    unpark(was);
    return resp;
}

extern u8 dbg_on;
u8 fs_launch(const u8 *path) {
    u8 r;
    u16 n = 0;
    dbg_on = 0;     /* a pad launch: no USB debug writes (they block with no host reading; 12-18 hangs) */
    while (path[n]) n++;
    /* no 32X on this console (12-18): say so instead of a black screen.
     * VMENU/HAS32X.TXT on the card lets them start. */
    if (n > 4 && path[n - 4] == '.' && path[n - 3] == '3' && path[n - 2] == '2'
            && (path[n - 1] | 0x20) == 'x') {
        u8 b;
        if (fs_read_at((const u8 *) "/VMENU/HAS32X.TXT", 0, &b, 1)) return FS_NEEDS_32X;
    }
    r = launch_native(path);         /* returns only when it couldn't start */
    vlog("start-FAILED", path, &r, 1);
    if (launch_note) vlog("  note", launch_note, 0, 0);
    return r;
}

static u16 bcd(u8 v) { return (v >> 4) * 10 + (v & 15); }

/* minutes since 2000 from the cart's clock (BCD); 0 = ok */
u8 fs_clock(u32 *minutes) {
    static const u16 before[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    RtcTime t;
    u16 y, m;
    u32 days;
    ed_cmd_rtc_get(&t);
    y = bcd(t.yar);
    m = bcd(t.mon);
    if (m < 1 || m > 12 || y > 99) return 1;
    days = (u32) y * 365 + (y + 3) / 4 + before[m - 1] + bcd(t.dom) + (m > 2 && !(y & 3));
    *minutes = (days * 24 + bcd(t.hur)) * 60 + bcd(t.min);
    return 0;
}

u8 fs_theme_override(void) { return 0xFF; }
