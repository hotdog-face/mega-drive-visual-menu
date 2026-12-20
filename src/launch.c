/* Game hand-off to Krikzz's OS.
 *
 * Krikzz's OS keeps its state in MEGA/sys/registery.dat (1074 bytes):
 *   0x000  last game path (512 bytes)       0x201  last CD image path
 *   0x402  ROM size (u32)   0x406  type (u16, 1 = Mega Drive ROM)
 *   0x40A  ROM CRC32        0x412  mapper bytes (80 01 01 for Mega Drive)
 *   0x42B  "Last Game Autoboot" option
 *   0x430  Fletcher-16 over bytes 0x000-0x42F, sums seeded 0xAA and 0x55,
 *          stored as sum1, sum2. A file that fails it is replaced by defaults.
 *
 * To start a game we point the registry at it with autoboot on, then load
 * Krikzz's OS into the memory the menu runs from and jump to it; it boots
 * the game straight away. When this menu is the cart's startup menu
 * (MEGA/megaos.dat), Krikzz's OS lives in MEGA/krikzz-os.dat. */
#include "launch.h"
#include "fs.h"
#include "everdrive.h"
#include "dbg.h"

#define REG_PATH    "MEGA/sys/registery.dat"
#define REG_SIZE    1074
#define REG_GAME    0x000
#define REG_CUE     0x201
#define REG_PATHMAX 0x1FF
#define REG_AUTO    0x42B
/* in-game hotkeys, as pad bits (START 0x80, A 0x40, C 0x20, B 0x10, RLDU 8421) like the menu key 0x82 */
#define HOTKEY_SAVE 0xC0
#define HOTKEY_LOAD 0x90
#define REG_SUM     0x430

#define OS_APP      "MEGA/megaos.dat"       /* we were started as a program */
#define OS_SECOND   "MEGA/krikzz-os.dat"    /* we are the startup menu */

#define CMD_F_FRD_MEM 0xCB
#define CMD_REINIT    0x25

u8 launch_reinit = 0;
u8 launch_keep_os = 0;          /* 1: Krikzz's menu on Reset (launch_classic) */

#define PENDING     "VMENU/PENDING.SAV"
static u8 read_header(const u8 *path, u32 *size);
static u32 hdr_save_size(void);
static u8 saves_prepare(const u8 *path, u32 bsize);
static u8 ext_is(const u8 *path, const char *e);


/* ---- Reset stub: put into Krikzz's OS image (menu memory) when we hand a
 * game to it. On console Reset the cart runs menu memory: the trampoline copies
 * reset_reload (below) to work RAM and runs it, which loads MEGA/megaos.dat
 * (this menu, 256 KB) back into menu memory and starts it. Position
 * independent: only cart registers and immediates. */
#define RESET_STUB_AT   0x3F000             /* Krikzz's OS image is zeros from 0x24A40 */
static u8 reset_blob[640] __attribute__((aligned(4)));
static u16 reset_blob_len;
void reset_tramp(void);
void reset_tramp_end(void);
asm(".pushsection .text\n"
    ".globl reset_tramp\n"
    "reset_tramp:\n"
    "    move.w #0x2700, %sr\n"
    "    lea reset_tramp_end(%pc), %a0\n"
    "    lea 0xFF0000, %a1\n"
    "    move.w #159, %d0\n"
    "0:  move.l (%a0)+, (%a1)+\n"
    "    dbra %d0, 0b\n"
    "    jmp 0xFF0000\n"
    "    .balign 4\n"
    ".globl reset_tramp_end\n"
    "reset_tramp_end:\n"
    ".popsection\n");

#define P(c) EDIO->FIFODATA = (c)
void reset_reload(void) {
    u16 n;
    asm volatile("move.w #0x2700, %sr");
    *(vu16 *) 0xC00004 = 0x8104;                    /* display off */
    for (n = 0; n < 4096 && (EDIO->FIFOSTAT & FIFO_RXF_MSK); n++) (void) EDIO->FIFODATA;
    /* mount the SD first: after Reset from a Mega-CD game the cart has it unmounted (file ops fail 0x0C) */
    EDIO->FIFODATA = '+'; EDIO->FIFODATA = '+' ^ 0xFF; EDIO->FIFODATA = 0xC0; EDIO->FIFODATA = 0xC0 ^ 0xFF;
    EDIO->FIFODATA = '+'; EDIO->FIFODATA = '+' ^ 0xFF; EDIO->FIFODATA = 0x10; EDIO->FIFODATA = 0x10 ^ 0xFF;
    for (n = 0; n < 2; ) if (EDIO->FIFOSTAT & FIFO_RXF_MSK) { (void) EDIO->FIFODATA; n++; }
    EDIO->FIFODATA = '+'; EDIO->FIFODATA = '+' ^ 0xFF; EDIO->FIFODATA = 0xC9; EDIO->FIFODATA = 0xC9 ^ 0xFF;
    P(1);                                           /* FA_READ */
    P(0); P(15);                                    /* "MEGA/megaos.dat" */
    P('M'); P('E'); P('G'); P('A'); P('/'); P('m'); P('e'); P('g'); P('a'); P('o'); P('s');
    P('.'); P('d'); P('a'); P('t');
    EDIO->FIFODATA = '+'; EDIO->FIFODATA = '+' ^ 0xFF; EDIO->FIFODATA = 0x10; EDIO->FIFODATA = 0x10 ^ 0xFF;
    for (n = 0; n < 2; ) if (EDIO->FIFOSTAT & FIFO_RXF_MSK) { (void) EDIO->FIFODATA; n++; }
    EDIO->FIFODATA = '+'; EDIO->FIFODATA = '+' ^ 0xFF; EDIO->FIFODATA = 0xCB; EDIO->FIFODATA = 0xCB ^ 0xFF;
    P(0x00); P(0xF8); P(0x00); P(0x00);             /* ADDR_FCI_MENU */
    P(0x00); P(0x04); P(0x00); P(0x00);             /* 256 KB */
    {
        u16 st; EDIO->SYSSTAT = STATUS_CMD_OK; EDIO->FIFODATA = 0;
        while (1) { st = EDIO->SYSSTAT;
            if ((st & (0xFFF0 | STATUS_STROBE)) != (0x55A0 | STATUS_STROBE)) continue;
            st = EDIO->SYSSTAT;
            if ((st & (0xFFF0 | STATUS_STROBE)) != 0x55A0) continue;
            if ((st & STATUS_CMD_OK) != 0) continue;
            break; }
    }
    asm volatile("move.l 0, %sp\n\tmove.l 4, %a0\n\tjmp (%a0)");
}
void reset_reload_end(void) {}
#undef P

/* builds reset_blob: the trampoline, then reset_reload (0 = too big, no stub) */
static void reset_blob_make(void) {
    u16 t = (u16) ((u32) reset_tramp_end - (u32) reset_tramp);
    u16 r = (u16) ((u32) reset_reload_end - (u32) reset_reload), i;
    reset_blob_len = 0;
    if (t + r > sizeof (reset_blob) || r > 640) return;
    for (i = 0; i < t; i++) reset_blob[i] = ((const u8 *) reset_tramp)[i];
    for (i = 0; i < r; i++) reset_blob[t + i] = ((const u8 *) reset_reload)[i];
    reset_blob_len = (t + r + 3) & ~3;
}

/* ---- RAM-resident chain loader. Runs after our own code is overwritten, so
 * it makes no calls and touches only cart registers. Kept between the two
 * symbols below so its length is known. */
#define CHAIN_CMD(c) do { EDIO->FIFODATA = '+'; EDIO->FIFODATA = '+' ^ 0xFF; \
        EDIO->FIFODATA = (c); EDIO->FIFODATA = (c) ^ 0xFF; } while (0)
#define CHAIN_HALT(req) do { u16 st; EDIO->SYSSTAT = (req); EDIO->FIFODATA = 0; \
        while (1) { st = EDIO->SYSSTAT; \
            if ((st & (0xFFF0 | STATUS_STROBE)) != (0x55A0 | STATUS_STROBE)) continue; \
            st = EDIO->SYSSTAT; \
            if ((st & (0xFFF0 | STATUS_STROBE)) != 0x55A0) continue; \
            if ((st & (req)) != 0) continue; \
            break; } } while (0)

void chain_ram(u32 addr, u32 len, u8 reinit) {
    asm volatile("move.w #0x2700, %sr");
    CHAIN_CMD(CMD_F_FRD_MEM);
    EDIO->FIFODATA = addr >> 24; EDIO->FIFODATA = addr >> 16;
    EDIO->FIFODATA = addr >> 8;  EDIO->FIFODATA = addr;
    EDIO->FIFODATA = len >> 24;  EDIO->FIFODATA = len >> 16;
    EDIO->FIFODATA = len >> 8;   EDIO->FIFODATA = len;
    CHAIN_HALT(STATUS_CMD_OK);
    if (reinit) {
        CHAIN_CMD(CMD_REINIT);
        CHAIN_HALT(STATUS_CFG_OK | STATUS_FPG_OK);
    }
    if (reset_blob_len) {
        /* Krikzz's OS now fills menu memory. Put our reset stub in its unused
         * tail and point its reset vector at it, so console Reset during a
         * game reloads this menu (MEGA/megaos.dat) instead of showing
         * Krikzz's menu. The OS itself starts at its original entry. */
        u32 sp0, pc0, a;
        u16 i;
        asm volatile("move.l 0, %0\n\tmove.l 4, %1" : "=d" (sp0), "=d" (pc0));
        a = (ADDR_FCI_MENU + RESET_STUB_AT) | 0x80000000UL;
        CHAIN_CMD(0x1A);                                /* CMD_MEM_WR */
        EDIO->FIFODATA = a >> 24; EDIO->FIFODATA = a >> 16; EDIO->FIFODATA = a >> 8; EDIO->FIFODATA = a;
        EDIO->FIFODATA = 0; EDIO->FIFODATA = 0;
        EDIO->FIFODATA = reset_blob_len >> 8; EDIO->FIFODATA = reset_blob_len;
        EDIO->FIFODATA = 0;
        for (i = 0; i < reset_blob_len; i++) EDIO->FIFODATA = reset_blob[i];
        CHAIN_HALT(STATUS_CMD_OK);
        a = (ADDR_FCI_MENU + 4) | 0x80000000UL;
        CHAIN_CMD(0x1A);
        EDIO->FIFODATA = a >> 24; EDIO->FIFODATA = a >> 16; EDIO->FIFODATA = a >> 8; EDIO->FIFODATA = a;
        EDIO->FIFODATA = 0; EDIO->FIFODATA = 0; EDIO->FIFODATA = 0; EDIO->FIFODATA = 4;
        EDIO->FIFODATA = 0;
        EDIO->FIFODATA = 0; EDIO->FIFODATA = (u8) (RESET_STUB_AT >> 16);
        EDIO->FIFODATA = (u8) (RESET_STUB_AT >> 8); EDIO->FIFODATA = (u8) RESET_STUB_AT;
        CHAIN_HALT(STATUS_CMD_OK);
        asm volatile("move.l %0, %%sp\n\tmove.l %1, %%a0\n\tjmp (%%a0)" :: "d" (sp0), "d" (pc0) : "a0");
    }
    asm volatile("move.l 0, %sp\n\tmove.l 4, %a0\n\tjmp (%a0)");
}
/* Mirrors the game start in Krikzz's OS (megaos.dat 0x7480/0x7512): display
 * and VBlank off, port control registers cleared (Sega's boot code treats
 * nonzero ones as a warm reset and skips all setup), the whole 128-byte
 * MapConfig sent with CMD_MEM_WR to 0x81800080 (bit 31 set, as Krikzz does),
 * wait for CMD_OK, then the game's reset vector. */
void start_ram(const u8 *cfg128, u8 flags) {
    u8 i;
    asm volatile("move.w #0x2700, %sr");
    *(vu16 *) 0xC00004 = 0x8006;
    *(vu16 *) 0xC00004 = 0x8104;
    *(vu8 *) 0xA10009 = 0;
    *(vu8 *) 0xA1000B = 0;
    *(vu8 *) 0xA1000D = 0;
    CHAIN_CMD(0x1A);                                   /* CMD_MEM_WR */
    EDIO->FIFODATA = 0x81; EDIO->FIFODATA = 0x80;      /* ADDR_FCI_CFG + 0x80 */
    EDIO->FIFODATA = 0x00; EDIO->FIFODATA = 0x80;
    EDIO->FIFODATA = 0; EDIO->FIFODATA = 0; EDIO->FIFODATA = 0; EDIO->FIFODATA = 0x80;
    EDIO->FIFODATA = 0;                                /* no ack */
    for (i = 0; i < 128; i++) EDIO->FIFODATA = cfg128[i];
    CHAIN_HALT(STATUS_CMD_OK);
    {   /* the cart switches to the game a little after CMD_OK: wait until the
         * game's own name (cfg128[128..143] = ROM 0x120) is what we read, or
         * the reset vector would restart this menu instead (~0.5 s max) */
        u16 t0 = EDIO->TIMER, took;
        while ((u16) (EDIO->TIMER - t0) < 500) {
            vu8 *rom = (vu8 *) 0x120;
            for (i = 0; i < 16 && rom[i] == cfg128[128 + i]; i++);
            if (i == 16) break;
        }
        took = EDIO->TIMER - t0;
        if (flags & 2) {    /* USB test launch (*n): tell the host what ROM 0x120 reads */
            vu8 *rom = (vu8 *) 0x120;
            CHAIN_CMD(0x22);                            /* CMD_USB_WR */
            EDIO->FIFODATA = 0; EDIO->FIFODATA = 22;
            EDIO->FIFODATA = 'N'; EDIO->FIFODATA = 'A'; EDIO->FIFODATA = 'T';
            EDIO->FIFODATA = i == 16 ? '+' : '-';
            EDIO->FIFODATA = took >> 8; EDIO->FIFODATA = took;
            for (i = 0; i < 16; i++) EDIO->FIFODATA = rom[i];
        }
        t0 = EDIO->TIMER;
        while ((u16) (EDIO->TIMER - t0) < 2);
    }
    asm volatile("move.l 0, %sp\n\tmove.l 4, %a0\n\tjmp (%a0)");
}
void chain_ram_end(void) {}

static u8 chain_buf[1536] __attribute__((aligned(4)));

const u8 *launch_note;

static u8 reg[REG_SIZE + 2] __attribute__((aligned(4)));

void ed_cmd_tx(u8 cmd);
void ed_halt(u8 status);

static void put32(u8 *p, u32 v) {
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static void reg_sign(void) {
    u8 s1 = 0xAA, s2 = 0x55;
    u16 i;
    for (i = 0; i < REG_SUM; i++) {
        s1 += reg[i];
        s2 += s1;
    }
    reg[REG_SUM] = s1;
    reg[REG_SUM + 1] = s2;
}

/* True when this program runs from the cart's menu memory, i.e. it is the
 * cart's startup menu rather than a program Krikzz's OS started. */
u8 launch_is_os(void) {
    static u8 probe[32] __attribute__((aligned(4)));
    const u8 *self = (const u8 *) reg_sign;
    u8 i;
    ed_cmd_mem_rd(ADDR_FCI_MENU + (u32) self, probe, sizeof (probe));
    for (i = 0; i < sizeof (probe); i++) {
        if (probe[i] != self[i]) return 0;
    }
    return 1;
}

/* Loads Krikzz's OS over the memory we run from and jumps to its reset
 * vector. Only returns if the file can't be opened. */
extern u8 dbg_on;
static u8 os_pending(void);

static u8 chain_os(void) {
    u8 as_os = launch_is_os();
    const u8 *path = as_os ? (const u8 *) OS_SECOND : (const u8 *) OS_APP;
    u32 addr = as_os ? ADDR_FCI_MENU : ADDR_FCI_ROM;
    u32 size;
    u8 resp;

    dbg_hex("chain as_os", as_os);
    if (as_os && !launch_keep_os) {
        reset_blob_make();
        if (reset_blob_len && os_pending()) reset_blob_len = 0;   /* Reset comes back here: we write its saves */
    } else {
        reset_blob_len = 0;
        ed_cmd_file_del((u8 *) PENDING);
    }
    dbg_hex("reset stub", reset_blob_len);
    vlog(reset_blob_len ? "start-os back-to-vmenu" : "start-os back-to-krikzz",
         reg[REG_GAME] ? reg + REG_GAME : reg + REG_CUE, reg + 0x400, 0x1D);
    resp = ed_file_get_size((u8 *) path, &size);
    if (!resp) resp = ed_cmd_file_open((u8 *) path, FA_READ);
    if (resp) {
        launch_note = (const u8 *) "Krikzz OS file missing";
        return resp;
    }
    ed_cmd_file_close();
    resp = ed_cmd_file_open((u8 *) path, FA_READ);
    if (resp) return resp;
    {
        u32 n = (u32) chain_ram_end - (u32) chain_ram, i;
        void (*fn)(u32, u32, u8) = (void *) chain_buf;
        for (i = 0; i < n && i < sizeof (chain_buf); i++) chain_buf[i] = ((u8 *) chain_ram)[i];
        dbg_hex("chain ram len", n);
        dbg_on = 0;     /* no USB writes from here: a host-triggered debug stream hung the hand-off (12-18) */
        fn(addr, size, launch_reinit);
    }
    return 0x70;
}

static const u8 *base_name(const u8 *path);

/* ---- long loads: timed (VMENU/LOADLOG.TXT) and shown (main.c's launch_tick) */
#define LOADLOG     "/VMENU/LOADLOG.TXT"
#define BIG_FILE    0x200000        /* bigger than this: loading screen, chunked load */
#define LOAD_CHUNK  0x80000

static u16 bcd2(u8 v) { return (v >> 4) * 10 + (v & 15); }

static u32 now_secs(void) {
    RtcTime t;
    ed_cmd_rtc_get(&t);
    return ((u32) bcd2(t.hur) * 60 + bcd2(t.min)) * 60 + bcd2(t.sec);
}

static void put_num(u8 *out, u16 *at, u32 v) {
    u8 d[10];
    u16 n = 0;
    do { d[n++] = '0' + v % 10; v /= 10; } while (v && n < 10);
    while (n) out[(*at)++] = d[--n];
}

/* ---- VMENU/LOG.TXT: what the menu did, for checking a play session afterwards.
 * "HH:MM:SS event detail | hex", newest last; restarted past 64 KB. */
#define EVLOG       "/VMENU/LOG.TXT"
static const u8 hexd[] = "0123456789ABCDEF";

void vlog(const char *ev, const u8 *detail, const u8 *hx, u16 nhx) {
    u8 line[300];
    u16 at = 0, i;
    u32 t = now_secs(), size = 0;
    u8 h = t / 3600, m = t / 60 % 60, sc = t % 60;
    line[at++] = '0' + h / 10; line[at++] = '0' + h % 10; line[at++] = ':';
    line[at++] = '0' + m / 10; line[at++] = '0' + m % 10; line[at++] = ':';
    line[at++] = '0' + sc / 10; line[at++] = '0' + sc % 10; line[at++] = ' ';
    while (*ev && at < 40) line[at++] = *ev++;
    if (detail) {
        line[at++] = ' ';
        while (*detail && at < 200) line[at++] = *detail++;
    }
    if (hx && nhx) {
        line[at++] = ' '; line[at++] = '|';
        for (i = 0; i < nhx && at < sizeof (line) - 4; i++) {
            line[at++] = ' '; line[at++] = hexd[hx[i] >> 4]; line[at++] = hexd[hx[i] & 15];
        }
    }
    line[at++] = '\n';
    if (!ed_file_get_size((u8 *) EVLOG + 1, &size) && size > 0x10000) ed_cmd_file_del((u8 *) EVLOG + 1);
    fs_append((const u8 *) EVLOG, line, at);
}

/* one line: "<step> <bytes> <seconds> <file name>" (the clock wraps at midnight) */
static void load_log(const char *step, const u8 *path, u32 size, u32 t0) {
    u8 line[200];
    u16 at = 0;
    u32 t1 = now_secs(), dt = t1 >= t0 ? t1 - t0 : t1 + 86400 - t0;
    const u8 *b = base_name(path);
    while (*step) line[at++] = *step++;
    line[at++] = ' ';
    put_num(line, &at, size);
    line[at++] = ' ';
    put_num(line, &at, dt);
    line[at++] = ' ';
    while (*b && at < sizeof (line) - 2) line[at++] = *b++;
    line[at++] = '\n';
    fs_append((const u8 *) LOADLOG, line, at);
}

/* the file's CRC, as one call (the cart's base-CRC convention for split calls
 * is unknown, and Krikzz's registry wants the real one) */
static u8 file_crc(const u8 *path, u32 size, u32 *crc) {
    u32 t0, done = 0;
    u8 resp;
    launch_name = path;
    if (size > BIG_FILE) launch_tick(0, 1);         /* the loading screen, before the long wait */
    t0 = now_secs();
    *crc = 0;
    resp = ed_cmd_file_open((u8 *) path, FA_READ);
    /* in 256 KB pieces so the bar moves: the cart's CRC takes the previous
     * piece's CRC as its base (checked against zlib over USB, 2026-12-18) */
    while (!resp && done < size) {
        u32 n = size - done;
        if (size > BIG_FILE && n > 0x40000) n = 0x40000;
        resp = ed_cmd_file_crc(n, crc);
        done += n;
        if (size > BIG_FILE) launch_tick(done, size);
    }
    ed_cmd_file_close();
    if (size > BIG_FILE) load_log("crc", path, size, t0);
    return resp;
}

static u8 load_registry(void) {
    u16 len;
    u8 resp = fs_read_file((const u8 *) REG_PATH, reg, REG_SIZE, &len);
    if (resp || len != REG_SIZE) {
        launch_note = (const u8 *) "Registry read failed";
        return resp ? resp : 0x61;
    }
    return 0;
}

static u8 save_registry(void) {
    u8 resp;
    reg_sign();
    resp = fs_write_file((const u8 *) REG_PATH, reg, REG_SIZE);
    if (resp) launch_note = (const u8 *) "Registry write failed";
    return resp;
}

/* Mega CD / Sega CD games (.cue): the registry as Krikzz's OS writes it for
 * one (notes/reg_e.dat, Popful Mail): no ROM path, the .cue at 0x201, the size
 * of the cue's first FILE, type 4, mapper 80 08 0A 00 00 00 00 01, and the CRC
 * of 0x200 bytes of that file from the volume header ("SEGADISCSYSTEM"), past
 * the 16-byte sync/header of a raw 2352-byte sector. */
static u8 cd_buf[1024] __attribute__((aligned(4)));
static u8 cd_bin[REG_PATHMAX + 1];

static u8 launch_cd(const u8 *path) {
    u8 resp, *f, *e;
    u16 i, len, plen = str_len(path), dlen = plen;
    u32 size = 0, crc = 0, at = 0;

    resp = fs_read_file(path, cd_buf, sizeof (cd_buf) - 1, &len);
    if (resp) { launch_note = (const u8 *) "Can't read game"; return resp; }
    cd_buf[len] = 0;
    /* FILE "name" ... : the first one holds the data track */
    for (f = cd_buf; *f; f++)
        if ((f[0] == 'F' || f[0] == 'f') && (f[1] == 'I' || f[1] == 'i') && (f[2] == 'L' || f[2] == 'l')
            && (f[3] == 'E' || f[3] == 'e') && f[4] == ' ') break;
    if (!*f) { launch_note = (const u8 *) "No FILE in the cue"; return 0x62; }
    f += 5;
    while (*f == ' ') f++;
    if (*f == '"') { f++; for (e = f; *e && *e != '"'; e++) ; }
    else for (e = f; *e && *e != ' ' && *e != '\r' && *e != '\n'; e++) ;
    while (dlen && path[dlen - 1] != '/') dlen--;
    if (dlen + (e - f) >= REG_PATHMAX) { launch_note = (const u8 *) "Path too long"; return 0x60; }
    for (i = 0; i < dlen; i++) cd_bin[i] = path[i];
    for (; f < e; f++) cd_bin[i++] = *f;
    cd_bin[i] = 0;
    dbg("cd bin ");
    dbg((const char *) cd_bin);
    dbg("\n");

    resp = ed_file_get_size(cd_bin, &size);
    if (!resp) resp = ed_cmd_file_open(cd_bin, FA_READ);
    if (!resp) resp = ed_cmd_file_read(cd_buf, 16);
    if (!resp) {
        /* raw sectors start with the sync pattern 00 FF x10 00 */
        if (cd_buf[0] == 0 && cd_buf[1] == 0xFF && cd_buf[10] == 0xFF && cd_buf[11] == 0) at = 0x10;
        resp = ed_cmd_file_set_ptr(at);
    }
    if (!resp) resp = ed_cmd_file_crc(0x200, &crc);
    ed_cmd_file_close();
    dbg_hex("cd crc", crc);
    { u8 c4[4]; c4[0] = crc >> 24; c4[1] = crc >> 16; c4[2] = crc >> 8; c4[3] = crc;
      vlog("cd-bin", cd_bin, c4, 4); }
    if (resp) { launch_note = (const u8 *) "Can't read game"; return resp; }

    resp = load_registry();
    if (resp) return resp;
    for (i = 0; i < REG_PATHMAX; i++) {
        reg[REG_GAME + i] = 0;
        reg[REG_CUE + i] = i < plen ? path[i] : 0;
    }
    for (i = 0x400; i < 0x41D; i++) reg[i] = 0;
    put32(reg + 0x402, size);
    reg[0x407] = 4;
    put32(reg + 0x40A, crc);
    reg[0x412] = 0x80;
    reg[0x413] = 0x08;                  /* MAP_MCD */
    reg[0x414] = 0x0A;
    reg[0x419] = 0x01;
    reg[0x41A] = 0x01;
    reg[0x41B] = 0xC0;
    reg[0x41C] = 0x90;
    reg[REG_AUTO] = 1;
    resp = save_registry();
    if (resp) return resp;
    launch_note = (const u8 *) "Starting...";
#ifdef CD_KEEP_OS
    launch_keep_os = 1;                 /* old behaviour: Krikzz's menu on Reset, it writes the saves */
#else
    launch_keep_os = 0;                 /* Reset → this menu (verified 12-19, Popful Mail x2); os_writeback writes cd saves */
#endif
    return chain_os();
}

u8 launch_game(const u8 *path) {
    u8 resp;
    u16 i, plen = str_len(path);
    u32 size, crc = 0;

    if (plen >= REG_PATHMAX) {
        launch_note = (const u8 *) "Path too long";
        return 0x60;
    }

    if (ext_is(path, ".cue")) return launch_cd(path);
    dbg("crc start\n");
    resp = ed_file_get_size((u8 *) path, &size);
    if (!resp) resp = file_crc(path, size, &crc);
    dbg_hex("crc resp", resp);
    if (resp) {
        launch_note = (const u8 *) "Can't read game";
        return resp;
    }
    dbg_hex("launch size", size);
    dbg_hex("launch crc", crc);

    dbg("reg load\n");
    resp = load_registry();
    dbg_hex("reg load resp", resp);
    if (resp) return resp;

    for (i = 0; i < REG_PATHMAX; i++) {
        reg[REG_GAME + i] = i < plen ? path[i] : 0;
        reg[REG_CUE + i] = 0;
    }
    for (i = 0x400; i < 0x41D; i++) reg[i] = 0;
    put32(reg + 0x402, size);
    if (ext_is(path, ".nes")) {
        /* as Krikzz's OS writes them for NES (captured 12-18 from 1943 and Adventure
         * Island II: identical, his NES core reads the iNES mapper itself) */
        reg[0x406 + 2] = 0x20;              /* save size 0x2000 */
        reg[0x412] = 0xFF;
        reg[0x413] = 0x0C;
        reg[0x414] = 0x01;
        reg[0x417] = 0x01;
    } else {
        reg[0x407] = 1;                     /* save size 0x10000 */
        put32(reg + 0x40A, crc);
        reg[0x412] = 0x80;
        reg[0x413] = 0x01;
        reg[0x414] = 0x01;
    }
    reg[0x41A] = 0x01;
    reg[0x41B] = HOTKEY_SAVE;               /* quick save / quick load (slot 00): resume.c */
    reg[0x41C] = HOTKEY_LOAD;
    reg[REG_AUTO] = 1;

    resp = save_registry();
    dbg_hex("reg save resp", resp);
    if (resp) return resp;

    {   /* the game's own save in save RAM, and write-back armed for it */
        u32 hsize = 0, bs = 0;
        if (!read_header(path, &hsize) && hsize >= 0x200) bs = hdr_save_size();
        resp = saves_prepare(path, bs);
        if (resp) return resp;
    }

    launch_note = (const u8 *) "Starting...";
    /* Reset comes back to this menu only for Mega Drive ROMs: their saves are
     * written back by launch_writeback. Other systems still go through
     * Krikzz's menu on Reset, which writes their saves. */
    launch_keep_os = !(ext_is(path, ".md") || ext_is(path, ".bin") || ext_is(path, ".gen")
                       || ext_is(path, ".nes"));   /* NES saves: os_writeback, like Krikzz's generic save */
    return chain_os();
}

u8 launch_classic(void) {
    u8 resp;
    dbg_on = 0;                         /* see fs_launch */
    launch_keep_os = 1;
    ed_cmd_file_del((u8 *) PENDING);    /* we can't know which game will run */
    resp = load_registry();
    if (resp) return resp;
    reg[REG_AUTO] = 0;
    resp = save_registry();
    if (resp) return resp;
    return chain_os();
}

/* ---- Native start for Mega Drive ROMs: no Krikzz OS involved.
 * Loads the ROM into cart memory and the battery save into save RAM, writes
 * the 8-byte mapper block Krikzz's OS writes at ADDR_FCI_CFG+0xF8
 * (map_idx, mask, map_cfg, bram_cfg, ss keys, sys_ctrl), and jumps to the
 * game's reset vector.
 *
 * Rules read from Krikzz's OS on real hardware (tools/realcfg.py):
 *   mask     = 0x30 | log2(ROM size rounded up to a power of 2, in 8 KB units)
 *              512 KB 0x36, 1 MB 0x37, 2 MB 0x38, 3-4 MB 0x39
 *   bram_cfg = 1 (SRM), 2 (SRM3M) for ROMs over 2 MB (with 1, save RAM
 *              covers ROM at 0x200000 and Earthworm Jim stalls)
 *   rest     = 01 .. 00 .. 00 00 82 86
 * ROMs that need anything else (SSF, SVP, EEPROM saves, > 4 MB, not a .md/
 * .bin/.gen file) go through Krikzz's OS instead.
 *
 * Saves: the game writes to cart save RAM; when this menu next starts (console
 * Reset or power-on) launch_writeback() copies it to MEGA/gamedata/<rom>/
 * bram.srm, keeping the old file as bram.bak. */
#define NATIVE_MAX  0x400000
#define SSF_MAX     0x1000000       /* SEGA SSF: the Pro's mapper banks it itself */
#define BRAM_MAX    0x10000
#define PEND_MAGIC  0x564D5356      /* VMSV */

u8 launch_sysctl = 0;               /* USB test (*x): forces the mapper block's sys_ctrl when set */
u8 launch_z80 = 0;                  /* USB test (*x): 1 = leave the Z80 in reset instead of parked */
u8 launch_diag = 0;                 /* 1: *n USB test launch reports to the host */
u8 launch_mask = 0;                 /* 0 = work it out; debug command can force */

typedef struct {
    u32 magic;
    u32 bsize;
    u32 crc;
    u8 path[500];
} Pending;

static Pending pend __attribute__((aligned(4)));
static u8 mapcfg[128 + 16] __attribute__((aligned(4)));   /* + game name at ROM 0x120 */
static u8 *const tail = mapcfg + 120;
static u8 hdr[0x100] __attribute__((aligned(4)));
static u8 dir_path[540] __attribute__((aligned(4)));

static const u8 *base_name(const u8 *path) {
    const u8 *b = path;
    while (*path) { if (*path == '/') b = path + 1; path++; }
    return b;
}

static u8 lower(u8 c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static u8 ext_is(const u8 *path, const char *e) {
    u16 n = str_len(path), m = 0, i;
    while (e[m]) m++;
    if (n < m) return 0;
    for (i = 0; i < m; i++) if (lower(path[n - m + i]) != (u8) e[i]) return 0;
    return 1;
}

static u32 rd32(const u8 *p) {
    return ((u32) p[0] << 24) | ((u32) p[1] << 16) | ((u32) p[2] << 8) | p[3];
}

static u8 dir_make(const u8 *p) {
    ed_cmd_tx(0xD2);                /* CMD_F_DIR_MK */
    ed_tx_string((u8 *) p);
    return ed_check_status();       /* 8 = already there */
}

/* MEGA/gamedata/<rom file name> into dir_path */
static void save_dir(const u8 *rom) {
    str_copy(dir_path, (const u8 *) "MEGA/gamedata/", sizeof (dir_path));
    str_copy(dir_path + str_len(dir_path), base_name(rom), sizeof (dir_path) - 40);
}

static void save_file(const u8 *rom, const char *leaf) {
    save_dir(rom);
    str_copy(dir_path + str_len(dir_path), (const u8 *) leaf, 16);
}

static u32 bram_crc(u32 len) {
    u32 c = 0;
    ed_cmd_mem_crc(ADDR_FCI_BRAM, len, &c);
    return c;
}

/* CRC of len bytes of val, made in the cart's data buffer */
static u32 fill_crc(u8 val, u32 len) {
    u32 c = 0;
    ed_cmd_mem_set(val, ADDR_FCI_DBUF, len);
    ed_cmd_mem_crc(ADDR_FCI_DBUF, len, &c);
    return c;
}

/* Save RAM bytes the header declares (0 = none), as Krikzz stores them:
 * the raw 0x200000-based image, 8 KB at least. */
static u32 hdr_save_size(void) {
    u32 s0 = rd32(hdr + 0xB4), s1 = rd32(hdr + 0xB8), b = 0x2000;
    if (hdr[0xB0] != 'R' || hdr[0xB1] != 'A') return 0;
    if (s0 >= 0x200000 && s1 > s0 && s1 < 0x400000) {
        u32 n = (s1 | 1) - 0x200000 + 1;
        if (n > b) b = n > BRAM_MAX ? BRAM_MAX : n;
    }
    return b;
}

/* Reads the ROM header (0x100-0x1FF) into hdr[]. */
static u8 read_header(const u8 *path, u32 *size) {
    u8 resp = ed_file_get_size((u8 *) path, size);
    if (!resp) resp = ed_cmd_file_open((u8 *) path, FA_READ);
    if (!resp && *size >= 0x200) resp = ed_cmd_file_set_ptr(0x100);
    if (!resp && *size >= 0x200) resp = ed_cmd_file_read(hdr, 0x100);
    ed_cmd_file_close();
    if (!resp && *size < 0x200) { u16 i; for (i = 0; i < sizeof (hdr); i++) hdr[i] = 0; }
    return resp;
}

/* Puts the game's own save in save RAM (blank if it has none) and records
 * it for launch_writeback(), so whatever runs the game - us or Krikzz's OS -
 * starts from the right data and its changes are filed under its name. */
static u8 saves_prepare(const u8 *path, u32 bsize) {
    u32 fsize;
    u8 resp;
    save_file(path, "/bram.srm");
    ed_cmd_mem_set(0, ADDR_FCI_BRAM, BRAM_MAX);
    if (!ed_file_get_size(dir_path, &fsize) && fsize) {
        if (fsize > BRAM_MAX) fsize = BRAM_MAX;
        if (fsize > bsize) bsize = fsize;
        if (!ed_cmd_file_open(dir_path, FA_READ)) {
            resp = ed_cmd_file_read_mem(ADDR_FCI_BRAM, fsize);
            dbg_hex("bram load", resp);
        }
        ed_cmd_file_close();
    }
    if (!bsize) {                   /* no saves: nothing to write back */
        ed_cmd_file_del((u8 *) PENDING);
        return 0;
    }
    pend.magic = PEND_MAGIC;
    pend.bsize = bsize;
    pend.crc = bram_crc(bsize);
    str_copy(pend.path, path, sizeof (pend.path));
    resp = fs_write_file((const u8 *) PENDING, (const u8 *) &pend, sizeof (pend));
    dbg_hex("pending", resp);
    if (resp) launch_note = (const u8 *) "Can't write VMENU";
    return resp;
}

/* True when VMENU/USEOS.TXT names this ROM file (one name per line): games
 * that only start correctly through Krikzz's OS. */
#define USEOS       "VMENU/USEOS.TXT"
static u8 useos_buf[2048] __attribute__((aligned(4)));

static u8 use_os(const u8 *path) {
    const u8 *name = base_name(path), *p;
    u16 len, i = 0, n = str_len(name);
    if (fs_read_file((const u8 *) USEOS, useos_buf, sizeof (useos_buf) - 1, &len)) return 0;
    useos_buf[len] = 0;
    while (i < len) {
        u16 j = 0;
        p = useos_buf + i;
        while (i + j < len && p[j] != '\n' && p[j] != '\r') j++;
        if (j == n) {
            u16 k = 0;
            while (k < n && lower(p[k]) == lower(name[k])) k++;
            if (k == n) return 1;
        }
        i += j + 1;
    }
    return 0;
}

/* 0 when the ROM can start natively; fills tail[] */
static u8 native_plan(const u8 *path, u32 size, u32 *bsize) {
    u8 k = 0, sram, ssf;
    u32 s0, s1;

    if (!(ext_is(path, ".md") || ext_is(path, ".bin") || ext_is(path, ".gen"))) return 1;
    ssf = hdr[0] == 'S' && hdr[5] == 'S' && hdr[6] == 'S' && hdr[7] == 'F';      /* SEGA SSF */
    /* SSF natively "hung" on the cart (14 MB, 2026-12-17), maybe only a very
     * slow load with nothing on screen. Krikzz's OS starts them unless
     * VMENU/SSFNATIVE.TXT exists (to try the native path, now with a loading
     * bar and LOADLOG.TXT timings). */
    if (ssf) {
        u8 b;
        if (fs_read_at((const u8 *) "/VMENU/SSFNATIVE.TXT", 0, &b, 1)) return 3;
        if (size > SSF_MAX) return 2;
    }
    if (size < 0x200 || (size > NATIVE_MAX && !ssf)) return 2;
    if (use_os(path)) return 6;
    if (hdr[0x83] == 'M' && hdr[0x84] == 'K' && hdr[0x86] == '1' && hdr[0x87] == '2'
            && hdr[0x88] == '2' && hdr[0x89] == '9') return 4;                     /* Virtua Racing SVP */

    sram = hdr[0xB0] == 'R' && hdr[0xB1] == 'A';
    s0 = rd32(hdr + 0xB4);
    s1 = rd32(hdr + 0xB8);
    if (sram && hdr[0xB3] == 0x40) return 5;            /* EEPROM save (RA E8 40) */
    if (sram && s1 <= s0 + 1) return 5;
    *bsize = hdr_save_size();

    while ((0x2000UL << k) < size) k++;
    tail[0] = MAP_SMD;
    tail[1] = launch_mask ? launch_mask : 0x30 | k;
    tail[2] = 0;
    /* SRM3M keeps 0x200000+ as ROM; SSF games get 1 like Krikzz's OS gives
     * them (measured: 14 MB SSF = 01 3B 00 01 00 00 82 86) */
    tail[3] = size > 0x200000 && !ssf ? 2 : 1;
    tail[4] = HOTKEY_SAVE;                  /* START+A: quick save to slot 00 */
    tail[5] = HOTKEY_LOAD;                  /* START+B: quick load it (resume.c sets it up) */
    tail[6] = 0x82;
    tail[7] = 0x86;
    return 0;
}

/* Point Krikzz's registry at this game with autoboot off, so if its OS runs
 * later it files save RAM under the right game. */
static u8 registry_point(const u8 *path, u32 size, u32 crc) {
    u16 i, plen = str_len(path);
    u8 resp;
    if (plen >= REG_PATHMAX) return 0x60;
    resp = load_registry();
    if (resp) return resp;
    for (i = 0; i < REG_PATHMAX; i++) {
        reg[REG_GAME + i] = i < plen ? path[i] : 0;
        reg[REG_CUE + i] = 0;
    }
    for (i = 0x400; i < 0x416; i++) reg[i] = 0;
    put32(reg + 0x402, size);
    reg[0x407] = 1;
    put32(reg + 0x40A, crc);
    reg[0x412] = 0x80;
    reg[0x413] = 0x01;
    reg[0x414] = 0x01;
    reg[0x41B] = HOTKEY_SAVE;
    reg[0x41C] = HOTKEY_LOAD;
    reg[REG_AUTO] = 0;
    return save_registry();
}

/* Leave the Z80 the way Krikzz's OS does (megaos.dat 0x1E708): running an
 * idle loop, bus held by the 68k. */
static void z80_park(void) {
    static const u8 idle[8] = {0xF3, 0x31, 0xF0, 0xDF, 0xC3, 0x04, 0x00, 0xFF};
    vu8 *z = (vu8 *) 0xA00000;
    u8 i;
    *(vu16 *) 0xA11100 = 0x100;
    *(vu16 *) 0xA11200 = 0x100;
    for (i = 0; i < 8; i++) z[i] = idle[i];
    *(vu16 *) 0xA11200 = 0;
    *(vu16 *) 0xA11200 = 0x100;
    *(vu16 *) 0xA11100 = 0;
    for (i = 0; i < 128; i++) asm volatile("nop");
    *(vu16 *) 0xA11100 = 0x100;
}

u8 launch_native(const u8 *path) {
    u8 resp, why;
    u32 size, bsize = 0, crc = 0;
    u16 plen = str_len(path);

    if (plen >= sizeof (pend.path)) return launch_game(path);
    /* 12-18 playtest: natively started games hung black (Pulseman, Musha Aleste, Lion King, S&K, MW4: the
     * game's vblank never seems to run) while Krikzz's OS starts the same file fine. His OS is the default
     * now; VMENU/NATIVE.TXT on the card (or a USB *n test) turns the native start back on. */
    if (!launch_diag) {
        u8 b;
        if (fs_read_at((const u8 *) "/VMENU/NATIVE.TXT", 0, &b, 1)) return launch_game(path);
    }

    resp = read_header(path, &size);
    if (resp) { launch_note = (const u8 *) "Can't read game"; return resp; }

    why = native_plan(path, size, &bsize);
    dbg_hex("native plan", why);
    if (why) return launch_game(path);              /* Krikzz's OS knows best */
    /* log BEFORE loading: a file write after the ROM and mapper are set up
     * hung the start (2026-12-18, Wonder Boy in Monster World) */
    vlog("start-native", path, tail, 8);

    resp = file_crc(path, size, &crc);
    if (!resp) resp = ed_cmd_file_open((u8 *) path, FA_READ);
    if (!resp) {
        /* big ROMs in pieces, with the bar moving and the time logged */
        u32 done = 0, t0 = now_secs();
        while (!resp && done < size) {
            u32 n = size - done;
            if (size > BIG_FILE && n > LOAD_CHUNK) n = LOAD_CHUNK;
            resp = ed_cmd_file_read_mem(ADDR_FCI_ROM + done, n);
            done += n;
            if (size > BIG_FILE) launch_tick(done, size);
        }
        if (size > BIG_FILE) load_log(resp ? "load-fail" : "load", path, size, t0);
    }
    ed_cmd_file_close();
    dbg_hex("rom load", resp);
    if (resp) { launch_note = (const u8 *) "Can't read game"; return resp; }
    {   /* space between the ROM and the mapper's size reads as erased */
        u32 span = 0x2000UL << (tail[1] & 0x0F);
        if (span > size) ed_cmd_mem_set(0xFF, ADDR_FCI_ROM + size, span - size);
    }

    resp = registry_point(path, size, crc);
    dbg_hex("registry", resp);
    if (resp) return resp;

    resp = saves_prepare(path, bsize);
    if (resp) return resp;

    {   /* keep the rest of the MapConfig (cheats, filters) as the cart has it */
        u8 keep[8], i;
        for (i = 0; i < 8; i++) keep[i] = tail[i];
        ed_cmd_mem_rd(ADDR_FCI_CFG + 0x80, mapcfg, 120);
        for (i = 0; i < 8; i++) tail[i] = keep[i];
        tail[7] |= 0x80;
        if (launch_sysctl) tail[7] = launch_sysctl;
        for (i = 0; i < 16; i++) mapcfg[128 + i] = hdr[0x20 + i];
    }
    dbg_hex("start mask", tail[1]);
    if (launch_z80 & 2) {   /* test: video chip as near power-on as we can: regs 0, VRAM/CRAM/VSRAM cleared */
        vu16 *ctl = (vu16 *) 0xC00004, *dat = (vu16 *) 0xC00000;
        u16 r;
        u32 k;
        *ctl = 0x8104; *ctl = 0x8F02;
        *(vu32 *) 0xC00004 = 0x40000000; for (k = 0; k < 0x8000; k++) *dat = 0;   /* VRAM */
        *(vu32 *) 0xC00004 = 0xC0000000; for (k = 0; k < 64; k++) *dat = 0;       /* CRAM */
        *(vu32 *) 0xC00004 = 0x40000010; for (k = 0; k < 40; k++) *dat = 0;       /* VSRAM */
        for (r = 0; r < 24; r++) if (r != 1) *ctl = 0x8000 | (r << 8);
        *ctl = 0x8104;
    }
    if (launch_z80 & 1) { *(vu16 *) 0xA11100 = 0x100; *(vu16 *) 0xA11200 = 0; }
    else z80_park();
    {
        u32 n = (u32) chain_ram_end - (u32) start_ram, i;
        void (*fn)(const u8 *, u8) = (void *) chain_buf;
        for (i = 0; i < n && i < sizeof (chain_buf); i++) chain_buf[i] = ((u8 *) start_ram)[i];
        dbg_on = 0;
        fn(mapcfg, launch_reinit | (launch_diag ? 2 : 0));
    }
    return 0x71;
}

/* Called once at menu start. Copies save RAM back to the SD card if the last
 * natively started game changed it. Returns 1 when a save was written. */
/* ---- Saves of games Krikzz's OS started (PEND_OS). Reset brings them back to
 * this menu instead of his, so we write their saves the way his OS does on
 * its next start (krikzz-os.dat 0x7B56 and 0x785C), from the registry it used:
 * save type = reg[0x414] & 15 (0 none, 10 CD), save size = u32 at reg[0x406].
 * Others: MEGA/gamedata/<rom>/bram.srm from save RAM, cut to the power-of-2
 * size that holds its last used 8 KB block (blank = 0, or 0xFF for type 6).
 * CD: cd-cart.srm (256 KB from save RAM, if reg[0x425]) and cd-bram.brm (8 KB
 * from ADDR_FCI_BRM_CD, if reg[0x424]); with a flag 0 they go to gamedata/cd-shared
 * like his (7A22/79EC). Unlike his, a file is written only when the RAM differs from it and
 * is not blank, and the old file is kept as <name>.bak. */
#define PEND_OS     0x564D4F53      /* VMOS */
#define BRAM_OS_MAX 0x40000         /* ADDR_FCI_DBUF holds 256 KB */

static u8 region_blank(u32 addr, u32 len, u8 fill) {
    u32 a = 0, b;
    ed_cmd_mem_crc(addr, len, &a);
    b = fill_crc(fill, len);
    return a == b;
}

/* write len bytes at addr to <gamedata>/<leaf> if they differ from the file */
static u8 region_save(const u8 *rom, const char *leaf, const char *bak, u32 addr, u32 len) {
    u32 osize = 0, c_ram = 0, c_old = 1;
    u8 resp;
    if (!len || len > BRAM_OS_MAX) return 0;
    if (region_blank(addr, len, 0) || region_blank(addr, len, 0xFF)) return 0;
    ed_cmd_mem_crc(addr, len, &c_ram);
    save_file(rom, leaf);
    if (!ed_file_get_size(dir_path, &osize) && osize && osize <= BRAM_OS_MAX) {
        resp = ed_cmd_file_open(dir_path, FA_READ);
        if (!resp) resp = ed_cmd_file_read_mem(ADDR_FCI_DBUF, osize);
        ed_cmd_file_close();
        if (resp) return 0;                         /* can't read the old one: leave it */
        if (osize == len) { c_old = 0; ed_cmd_mem_crc(ADDR_FCI_DBUF, len, &c_old); }
        if (osize == len && c_old == c_ram) return 0;
        save_file(rom, bak);
        if (!ed_cmd_file_open(dir_path, FA_WRITE | FA_CREATE_ALWAYS))
            ed_cmd_file_write_mem(ADDR_FCI_DBUF, osize);
        ed_cmd_file_close();
    }
    save_dir(rom);
    dir_make((const u8 *) "MEGA/gamedata");
    dir_make(dir_path);
    save_file(rom, leaf);
    resp = ed_cmd_file_open(dir_path, FA_WRITE | FA_CREATE_ALWAYS);
    if (!resp) resp = ed_cmd_file_write_mem(addr, len);
    ed_cmd_file_close();
    dbg_hex("os wb", resp);
    return resp ? 0 : 1;
}

static u8 os_pending(void) {
    pend.magic = PEND_OS;
    pend.bsize = pend.crc = 0;
    str_copy(pend.path, reg[REG_GAME] ? reg + REG_GAME : reg + REG_CUE, sizeof (pend.path));
    return fs_write_file((const u8 *) PENDING, (const u8 *) &pend, sizeof (pend));
}

static u8 same_name(const u8 *a, const u8 *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static u8 os_writeback(void) {
    const u8 *rom;
    u8 cfg, fill, done = 0;
    u32 size, w, i;
    if (load_registry()) return 0;
    rom = reg[REG_GAME] ? reg + REG_GAME : reg + REG_CUE;
    reg[REG_GAME + REG_PATHMAX - 1] = 0;
    reg[REG_CUE + REG_PATHMAX - 1] = 0;
    if (!same_name(base_name(rom), base_name(pend.path))) return 0;   /* another game ran since */
    cfg = reg[0x414] & 15;
    dbg_hex("os wb cfg", cfg);
    if (!cfg) return 0;
    if (cfg == 10) {
        /* like his: per-game files when the flag is set, else MEGA/gamedata/cd-shared; mapper 4: no BRAM file */
        const u8 *shared = (const u8 *) "cd-shared";
        done |= region_save(reg[0x425] && reg[0x413] != 4 ? rom : shared,
                            "/cd-cart.srm", "/cd-cart.bak", ADDR_FCI_BRAM, 0x40000);
        if (reg[0x413] != 4)
            done |= region_save(reg[0x424] ? rom : shared, "/cd-bram.brm", "/cd-bram.bak", ADDR_FCI_BRM_CD, 0x2000);
        return done;
    }
    fill = cfg == 6 ? 0xFF : 0;
    size = rd32(reg + 0x406);
    if (!size || size > BRAM_OS_MAX) return 0;
    if (region_blank(ADDR_FCI_BRAM, size, fill)) return 0;
    w = size;
    if (size > 0x2000) {
        w = 0x2000;
        for (i = 0x2000; i < size; i += i)
            if (!region_blank(ADDR_FCI_BRAM + i, i, fill)) w = i + i;
    }
    return region_save(rom, "/bram.srm", "/bram.bak", ADDR_FCI_BRAM, w);
}

u8 launch_writeback(const u8 **game) {
    u8 i_os;
    u16 len;
    u32 now;
    u8 resp;

    *game = 0;
    if (fs_read_file((const u8 *) PENDING, (u8 *) &pend, sizeof (pend), &len)) return 0;
    if (len == sizeof (pend) && pend.magic == PEND_OS) {
        pend.path[sizeof (pend.path) - 1] = 0;
        ed_cmd_file_del((u8 *) PENDING);           /* once: his OS may run games after this */
        i_os = os_writeback();
        vlog(i_os ? "save-written os" : "save-unchanged os", pend.path, 0, 0);
        if (!i_os) return 0;
        *game = base_name(pend.path);
        return 1;
    }
    if (len != sizeof (pend) || pend.magic != PEND_MAGIC
            || !pend.bsize || pend.bsize > BRAM_MAX) return 0;
    pend.path[sizeof (pend.path) - 1] = 0;
    *game = base_name(pend.path);

    now = bram_crc(pend.bsize);
    dbg_hex("wb crc was", pend.crc);
    dbg_hex("wb crc now", now);
    if (now == pend.crc) { vlog("save-unchanged md", pend.path, 0, 0); return 0; }
    /* blank RAM means it was lost (or never used): never write that over a save */
    if (now == fill_crc(0, pend.bsize) || now == fill_crc(0xFF, pend.bsize)) return 0;

    save_dir(pend.path);
    dir_make((const u8 *) "MEGA/gamedata");
    dir_make(dir_path);

    {   /* keep the previous save as bram.bak */
        u32 osize;
        save_file(pend.path, "/bram.srm");
        if (!ed_file_get_size(dir_path, &osize) && osize && osize <= BRAM_MAX) {
            resp = ed_cmd_file_open(dir_path, FA_READ);
            if (!resp) resp = ed_cmd_file_read_mem(ADDR_FCI_DBUF, osize);
            ed_cmd_file_close();
            if (!resp) {
                save_file(pend.path, "/bram.bak");
                if (!ed_cmd_file_open(dir_path, FA_WRITE | FA_CREATE_ALWAYS))
                    ed_cmd_file_write_mem(ADDR_FCI_DBUF, osize);
                ed_cmd_file_close();
            }
        }
    }

    save_file(pend.path, "/bram.srm");
    resp = ed_cmd_file_open(dir_path, FA_WRITE | FA_CREATE_ALWAYS);
    if (!resp) resp = ed_cmd_file_write_mem(ADDR_FCI_BRAM, pend.bsize);
    ed_cmd_file_close();
    dbg_hex("wb write", resp);
    vlog(resp ? "save-FAILED md" : "save-written md", pend.path, 0, 0);
    if (resp) return 0;

    pend.crc = now;                 /* written: same RAM next boot is no change */
    fs_write_file((const u8 *) PENDING, (const u8 *) &pend, sizeof (pend));
    return 1;
}
