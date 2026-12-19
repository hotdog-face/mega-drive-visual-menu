#include "dbg.h"
#include "everdrive.h"
#include "launch.h"
#include "pad.h"

#define VDP_DATA16  (*(vu16 *) 0xC00000)
#define VDP_CTRL32  (*(vu32 *) 0xC00004)

static u16 chunk[512] __attribute__((aligned(4)));

u8 dbg_on;          /* set once the host sends a command: USB writes can stall with no host */
static u16 dbg_quiet;   /* usb_poll calls (~frames) since the host last sent a command */
#define DBG_TIMEOUT 600 /* ~10 s: after that, stop writing to USB. CRT playtest 2026-12-17: the cable
                         * was pulled after a "*w", every later dbg() write stalled, the menu crawled
                         * and leaving the pattern (dbg "pattern off") hung on a black screen. */

void dbg(const char *s) {
    u16 n = 0;
    if (!dbg_on) return;
    while (s[n]) n++;
    ed_cmd_usb_wr((void *) s, n);
}

void dbg_hex(const char *label, u32 v) {
    char b[64];
    u16 i = 0, k;
    while (*label && i < 48) b[i++] = *label++;
    b[i++] = ' ';
    for (k = 0; k < 8; k++) b[i++] = "0123456789ABCDEF"[(v >> (28 - k * 4)) & 15];
    b[i++] = '\n';
    b[i] = 0;
    dbg(b);
}

/* code: 0 = VRAM read, 0x20 = CRAM read, 0x10 = VSRAM read (second control word bits) */
static void send_vdp(u32 code, u32 addr, u32 bytes) {
    u32 a, i;
    for (a = 0; a < bytes; a += sizeof (chunk)) {
        u32 n = bytes - a < sizeof (chunk) ? bytes - a : sizeof (chunk);
        u32 p = addr + a;
        VDP_CTRL32 = ((p & 0x3FFF) << 16) | (p >> 14) | code;
        for (i = 0; i < n / 2; i++) chunk[i] = VDP_DATA16;
        ed_cmd_usb_wr(chunk, n);
    }
}

u16 usb_poll(void) {
    u8 c[2];
    if (ed_fifo_busy()) {                   /* nothing from the host */
        if (dbg_on && ++dbg_quiet >= DBG_TIMEOUT) dbg_on = 0;
        return 0;
    }
    ed_fifo_rd(c, 2);
    if (c[0] != '*') return 0;
    dbg_on = 1;
    dbg_quiet = 0;
    if (c[1] == 'v') {
        ed_cmd_usb_wr("VRAM", 4);
        send_vdp(0x00, 0, 0x10000);
        send_vdp(0x20, 0, 128);
        send_vdp(0x10, 0, 80);
    } else if (c[1] == 'l') {               /* launch a path: *l + len16 + path */
        static u8 lp[512] __attribute__((aligned(4)));
        u16 n;
        u8 r;
        ed_fifo_rd(&n, 2);
        if (n > 510) n = 510;
        ed_fifo_rd(lp, n);
        lp[n] = 0;
        dbg("usb launch "); dbg((const char *) lp); dbg("\n");
        r = launch_game(lp);
        dbg_hex("launch failed", r);
        dbg((const char *) launch_note); dbg("\n");
    } else if (c[1] == 'n') {               /* native launch a path (test): *n + len16 + path */
        static u8 np[512] __attribute__((aligned(4)));
        extern u8 launch_diag;
        u8 launch_native(const u8 *path);
        u16 n;
        u8 r;
        ed_fifo_rd(&n, 2);
        if (n > 510) n = 510;
        ed_fifo_rd(np, n);
        np[n] = 0;
        launch_diag = 1;
        r = launch_native(np);
        launch_diag = 0;
        dbg_hex("native failed", r);
    } else if (c[1] == 'p') {               /* press: *p + mask16 + polls8, as if from the pad */
        extern u16 pad_force;
        extern u8 pad_force_n;
        u8 b[3];
        ed_fifo_rd(b, 3);
        pad_force = (b[0] << 8) | b[1];
        pad_force_n = b[2] ? b[2] : 1;
        dbg_on = 0;                          /* as a real press: nothing on USB after this */
    } else if (c[1] == 'x') {               /* launch knobs: *x + sys_ctrl8 + z80mode8 */
        extern u8 launch_sysctl, launch_z80;
        u8 b[2];
        ed_fifo_rd(b, 2);
        launch_sysctl = b[0];
        launch_z80 = b[1];
    } else if (c[1] == 'c') {               /* Krikzz's menu, autoboot off */
        u8 r = launch_classic();
        dbg_hex("classic failed", r);
    } else if (c[1] == 'm') {               /* chain mode: *m + byte (1 = reinit) */
        extern u8 launch_reinit;
        ed_fifo_rd(&launch_reinit, 1);
        dbg_hex("reinit", launch_reinit);
    } else if (c[1] == 'd') {               /* list a folder: *d + len16 + path */
        static u8 dp[256] __attribute__((aligned(4)));
        static u8 nm[128] __attribute__((aligned(4)));
        FileInfo inf;
        u16 n, size, i;
        u8 r;
        ed_fifo_rd(&n, 2);
        if (n > 250) n = 250;
        ed_fifo_rd(dp, n);
        dp[n] = 0;
        r = ed_cmd_dir_load(dp, 0);
        dbg_hex("dir resp", r);
        if (!r) {
            ed_cmd_dir_get_size(&size);
            inf.file_name = nm;
            for (i = 0; i < size; i++) {
                if ((i % 20) == 0) ed_cmd_dir_get_recs(i, size - i < 20 ? size - i : 20, 120);
                if (ed_rx_next_rec(&inf)) break;
                dbg(inf.is_dir ? "D " : "F ");
                dbg((const char *) nm);
                dbg_hex("", inf.size);
            }
        }
        dbg("end\n");
    } else if (c[1] == 'g') {               /* native start: *g + mask + len16 + path */
        extern u8 launch_mask;
        static u8 gp[512] __attribute__((aligned(4)));
        u16 n;
        ed_fifo_rd(&launch_mask, 1);
        ed_fifo_rd(&n, 2);
        if (n > 510) n = 510;
        ed_fifo_rd(gp, n);
        gp[n] = 0;
        dbg("native "); dbg((const char *) gp); dbg("\n");
        dbg_hex("failed", launch_native(gp));
    } else if (c[1] == 's') {               /* mem_set test: *s + val + addr32 + len32 */
        u8 v; u32 a, n;
        ed_fifo_rd(&v, 1); ed_fifo_rd(&a, 4); ed_fifo_rd(&n, 4);
        ed_cmd_mem_set(v, a, n);
        dbg_hex("memset done", n);
    } else if (c[1] == 'r') {               /* time cart reads: *r + off32 + count16 + len16 -> "TIME" + ms16 + bytes */
        static u8 kb[512] __attribute__((aligned(4)));
        u32 off; u16 n, len, i, t0, ms;
        ed_fifo_rd(&off, 4); ed_fifo_rd(&n, 2); ed_fifo_rd(&len, 2);
        if (len > 512) len = 512;
        off &= 0x3FFFF;                     /* only ever the save-state buffer, through the cart */
        t0 = ed_get_ticks();
        for (i = 0; i < n; i++) ed_cmd_mem_rd(ADDR_FCI_SST_BF + off, kb, len);
        ms = ed_get_ticks() - t0;
        ed_cmd_usb_wr("TIME", 4);
        ed_cmd_usb_wr((u8 *) &ms, 2);
        ed_cmd_usb_wr(kb, len);
    } else if (c[1] == 'w') {               /* pattern: *w + mode + level + area% */
        extern u8 pat_mode, pat_level, pat_area;
        u8 b[4];
        ed_fifo_rd(b, 4);                   /* mode level area pad */
        pat_mode = b[0]; pat_level = b[1]; pat_area = b[2];
        return PAD_PATTERN;
    } else if (c[1] == 't') {               /* pad trace: "PADT" + count + 64 x 4 words */
        extern u16 pad_tr[64][4];
        extern u8 pad_tr_n;
        static u16 tb[1 + 256] __attribute__((aligned(4)));
        u16 i;
        tb[0] = pad_tr_n;
        for (i = 0; i < 256; i++) tb[1 + i] = ((u16 *) pad_tr)[i];
        ed_cmd_usb_wr("PADT", 4);
        ed_cmd_usb_wr(tb, sizeof (tb));
    } else if (c[1] == 'p') {               /* ping */
        ed_cmd_usb_wr("pong\n", 5);
    } else if (c[1] == 'k') {
        u16 keys;
        ed_fifo_rd(&keys, 2);
        return keys;
    }
    return 0;
}
