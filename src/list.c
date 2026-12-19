/* What the browser lists in a folder.
 *
 * Best case the card has an index for it, built on the Mac by tools/mkindex.py:
 *   /VMENU/IDX/<first hex digit>/<CRC32 of the folder path in capitals>.IDX
 *   "VMI1", u16 n, u16 raw (the filtered listing's size when it was built),
 *   u32 0, u16 offset/4 of each record, then records:
 *   u8 is_dir, u8 name length, u8 link length, u8 0, name, link
 * It hides folders with nothing to start and lists a folder holding a single
 * game as that game (link = the folder), so every line starts something.
 * If the folder changed since (raw differs) or there is no index, the plain
 * listing is used, which already hides files that can't start. */
#include "fs.h"
#include "sys.h"
#include "dbg.h"

u32 crc32(const u8 *p, u16 n);

static u8 idx_path[40];
static u8 use_idx;
static u16 idx_n;
static u16 idx_off[MAX_ENTRIES];
static u8 idx_hdr[12] __attribute__((aligned(4)));   /* the open list's header, as on the card */
static u8 rec[4 + 2 * NAME_MAX + 4] __attribute__((aligned(4)));

static u8 same(const u8 *a, const char *b) {
    while (*a && *a == (u8) *b) { a++; b++; }
    return *a == (u8) *b;
}

/* ------------------------------------------------------------------ lists
 * Rows at the top of the library, each a list of full game paths:
 *   Recently played, Favorites (kept here, saved on the card),
 *   Surprise me (8 random games from /VMENU/ALL.IDX, new each time),
 *   Most played (/VMENU/PLAYS.TXT: "path<TAB>plays<TAB>minutes", most first),
 *   smart rows from /VMENU/SMART/LISTS.TXT ("title|FILE.TXT|flags", flag u =
 *   leave out games already played; tools/mksmart.py). */
#define RECENT_FILE "/VMENU/RECENT.TXT"
#define FAVS_FILE   "/VMENU/FAVS.TXT"
#define PLAYS_FILE  "/VMENU/PLAYS.TXT"
#define SMART_DIR   "/VMENU/SMART/"
#define ALL_FILE    "/VMENU/ALL.IDX"
#define LIST_BYTES  3072
#define RECENT_MAX  12
#define SMART_MAX   4
#define PICKS       8

static u8 lbuf[4][LIST_BYTES] __attribute__((aligned(4)));   /* recent, favs, plays, the open list */
static u16 llen[4];
static u8 extra, extra_kind[6 + SMART_MAX];   /* rows added at the top of the library */
static u8 virt;                         /* the open folder is one of the lists (its kind) */
static u16 vstart[64], vn;
static u8 smart_n, smart_title[SMART_MAX][28], smart_file[SMART_MAX][16], smart_flags[SMART_MAX];
static u16 all_n, all_rec;
static u32 seed;
static u8 open_kind;                    /* what the open-list buffer holds */

static u8 buf_of(u8 kind) {
    if (kind == LIST_CONT) return 0;
    return kind <= LIST_PLAYED ? (kind == LIST_RECENT ? 0 : kind == LIST_FAVS ? 1 : kind == LIST_PLAYED ? 2 : 3) : 3;
}

static u8 has_music;

u8 list_letter(u8 kind) {
    static const char l[] = "?RFSP";
    if (kind == LIST_JUKE) return 'J';
    return kind >= LIST_SMART ? '0' + kind - LIST_SMART : (u8) l[kind];
}

u8 list_kind(u8 letter) {
    if (letter >= '0' && letter < '0' + SMART_MAX) return LIST_SMART + letter - '0';
    return letter == 'R' ? LIST_RECENT : letter == 'F' ? LIST_FAVS : letter == 'S' ? LIST_SURPRISE : LIST_PLAYED;
}

const u8 *list_title(u8 kind) {
    switch (kind) {
    case LIST_RECENT: return (const u8 *) "Recently played";
    case LIST_FAVS: return (const u8 *) "Favorites";
    case LIST_SURPRISE: return (const u8 *) "Surprise me";
    case LIST_PLAYED: return (const u8 *) "Most played";
    case LIST_JUKE: return (const u8 *) "Jukebox";
    case LIST_CONT: return (const u8 *) "Continue";
    }
    return smart_title[kind - LIST_SMART];
}

static void load_one(u8 k, const char *file) {
    u16 len;
    if (fs_read_file((const u8 *) file, lbuf[k], LIST_BYTES - 1, &len)) len = 0;
    llen[k] = len;
    lbuf[k][len] = 0;
}

static u16 line_len(const u8 *p, const u8 *end) {
    u16 n = 0;
    while (p + n < end && p[n] != '\n' && p[n] != '\r') n++;
    return n;
}

/* the path part of a line (Most played lines carry counts after a tab) */
static u16 path_len(const u8 *p, const u8 *end) {
    u16 n = 0;
    while (p + n < end && p[n] != '\n' && p[n] != '\r' && p[n] != '\t') n++;
    return n;
}

void list_seed(u32 s) { seed ^= s; }

static u16 rnd(void) {
    seed = seed * 1103515245UL + 12345;
    return (u16) (seed >> 16);
}

void lists_load(void) {
    u16 i, n = 0, len;
    u8 *p, *end, f;
    load_one(0, RECENT_FILE);
    load_one(1, FAVS_FILE);
    load_one(2, PLAYS_FILE);
    {
        u8 b;
        has_music = !fs_read_at((const u8 *) "/VMENU/MUSIC/TRACKS.TXT", 0, &b, 1);
    }
    /* smart rows: title|file|flags */
    smart_n = 0;
    load_one(3, SMART_DIR "LISTS.TXT");
    p = lbuf[3];
    end = p + llen[3];
    while (p < end && smart_n < SMART_MAX) {
        u16 m = line_len(p, end), j = 0;
        u8 *q = p;
        f = 0;
        while (q < p + m && *q != '|' && j < 27) smart_title[smart_n][j++] = *q++;
        smart_title[smart_n][j] = 0;
        while (q < p + m && *q != '|') q++;
        if (q < p + m) q++;
        j = 0;
        while (q < p + m && *q != '|' && j < 15) smart_file[smart_n][j++] = *q++;
        smart_file[smart_n][j] = 0;
        if (q < p + m) q++;
        while (q < p + m) { if (*q == 'u') f |= 1; q++; }
        smart_flags[smart_n] = f;
        if (smart_title[smart_n][0] && smart_file[smart_n][0]) smart_n++;
        p += m + 1;
    }
    llen[3] = 0;
    open_kind = 0;
    /* Surprise me pool */
    all_n = 0;
    if (!fs_read_at((const u8 *) ALL_FILE, 0, lbuf[3], 8) && lbuf[3][0] == 'V' && lbuf[3][1] == 'M'
            && lbuf[3][2] == 'A' && lbuf[3][3] == 'L') {
        all_n = (lbuf[3][4] << 8) | lbuf[3][5];
        all_rec = (lbuf[3][6] << 8) | lbuf[3][7];
        if (all_rec < 16 || all_rec > 255) all_n = 0;
    }
    (void) i; (void) n; (void) len;
}

static u16 find(u8 k, const u8 *full, u16 *at) {
    const u8 *p = lbuf[k], *end = lbuf[k] + llen[k];
    u16 n = str_len(full), m;
    while (p < end) {
        m = line_len(p, end);
        if (path_len(p, end) == n) {
            u16 i = 0;
            while (i < n && p[i] == full[i]) i++;
            if (i == n) { *at = p - lbuf[k]; return m; }
        }
        p += m + 1;
    }
    return 0;
}

static void save_one(u8 k, const char *file) {
    fs_write_file((const u8 *) file, lbuf[k], llen[k]);
}

/* Removes one line (at, length m, plus its newline). */
static void cut(u8 k, u16 at, u16 m) {
    u16 take = m + (at + m < llen[k] ? 1 : 0);
    memcpy(lbuf[k] + at, lbuf[k] + at + take, llen[k] - at - take);
    llen[k] -= take;
    lbuf[k][llen[k]] = 0;
}

/* Puts "line\n" in at byte `at` (a line start), dropping last lines if full. */
static u8 put_at(u8 k, u16 at, const u8 *line, u16 n) {
    u16 i;
    if (!n || n + 2 >= LIST_BYTES) return 0;
    if (llen[k] && lbuf[k][llen[k] - 1] != '\n') lbuf[k][llen[k]++] = '\n';
    while (llen[k] + n + 1 >= LIST_BYTES) {           /* drop the last line */
        i = llen[k] - 1;
        while (i && lbuf[k][i - 1] != '\n') i--;
        llen[k] = i;
    }
    if (at > llen[k]) at = llen[k];
    for (i = llen[k]; i > at; i--) lbuf[k][i - 1 + n + 1] = lbuf[k][i - 1];
    memcpy(lbuf[k] + at, line, n);
    lbuf[k][at + n] = '\n';
    llen[k] += n + 1;
    lbuf[k][llen[k]] = 0;
    return 1;
}

static u8 put_first(u8 k, const u8 *full, u16 max_lines) {
    u16 at, m, lines = 0, i;
    if ((m = find(k, full, &at))) cut(k, at, m);
    if (!put_at(k, 0, full, str_len(full))) return 0;
    for (i = 0; i < llen[k]; i++) {
        if (lbuf[k][i] == '\n' && ++lines == max_lines) { llen[k] = i; break; }
    }
    lbuf[k][llen[k]] = 0;
    return 1;
}

/* ---- Most played: "path\tplays\tminutes" lines, most plays first */
static u16 num_at(const u8 *p, const u8 *end, u16 *val) {
    u16 n = 0, v = 0;
    while (p + n < end && p[n] >= '0' && p[n] <= '9') v = v * 10 + p[n++] - '0';
    *val = v;
    return n;
}

static u16 put_num(u8 *o, u16 v) {
    u8 t[6];
    u16 n = 0, i;
    do { t[n++] = '0' + v % 10; v /= 10; } while (v);
    for (i = 0; i < n; i++) o[i] = t[n - 1 - i];
    return n;
}

static void line_counts(const u8 *p, const u8 *end, u16 *plays, u16 *mins) {
    u16 n = path_len(p, end);
    *plays = *mins = 0;
    p += n;
    if (p < end && *p == '\t') p += 1 + num_at(p + 1, end, plays);
    if (p < end && *p == '\t') num_at(p + 1, end, mins);
}

static void plays_add(const u8 *full, u16 add_plays, u16 add_mins) {
    u8 line[PATH_MAX + 16];
    u16 at, m, plays = 0, mins = 0, n = str_len(full), k;
    const u8 *p, *end;
    if (n > PATH_MAX) return;
    if ((m = find(2, full, &at))) {
        line_counts(lbuf[2] + at, lbuf[2] + llen[2], &plays, &mins);
        cut(2, at, m);
    } else if (!add_plays) return;                  /* time for a game not counted: skip */
    plays += add_plays;
    mins = mins + add_mins < mins ? 0xFFFF : mins + add_mins;
    memcpy(line, full, n);
    k = n;
    line[k++] = '\t';
    k += put_num(line + k, plays);
    line[k++] = '\t';
    k += put_num(line + k, mins);
    /* the place: before the first line with fewer plays */
    p = lbuf[2];
    end = p + llen[2];
    at = llen[2];
    while (p < end) {
        u16 pl, mi;
        line_counts(p, end, &pl, &mi);
        if (pl < plays) { at = p - lbuf[2]; break; }
        p += line_len(p, end) + 1;
    }
    put_at(2, at, line, k);
    save_one(2, PLAYS_FILE);
}

void list_played(const u8 *full) {
    if (put_first(0, full, RECENT_MAX)) save_one(0, RECENT_FILE);
    plays_add(full, 1, 0);
}

void list_time(const u8 *full, u16 mins) {
    if (mins) plays_add(full, 0, mins);
}

/* plays and minutes of a game (0, 0 if never started from this menu) */
void list_counts(const u8 *full, u16 *plays, u16 *mins) {
    u16 at;
    *plays = *mins = 0;
    if (find(2, full, &at)) line_counts(lbuf[2] + at, lbuf[2] + llen[2], plays, mins);
}

/* ---- Surprise me: PICKS random games into the open-list buffer */
void list_shuffle(void) {
    u8 rec[256];
    u16 i, n, at, tries = 0;
    llen[3] = 0;
    open_kind = LIST_SURPRISE;
    for (i = 0; i < PICKS && all_n && tries < PICKS * 4; tries++) {
        u16 r = (u16) (((u32) rnd() * all_n) >> 16);
        if (all_rec > sizeof (rec) || fs_read_at((const u8 *) ALL_FILE, (u32) (r + 1) * all_rec, rec, all_rec)) break;
        rec[all_rec - 1] = 0;
        n = str_len(rec);
        if (!n || llen[3] + n + 1 >= LIST_BYTES || find(3, rec, &at)) continue;   /* no repeats */
        memcpy(lbuf[3] + llen[3], rec, n);
        llen[3] += n;
        lbuf[3][llen[3]++] = '\n';
        lbuf[3][llen[3]] = 0;
        i++;
    }
    lbuf[3][llen[3]] = 0;
}

/* a smart row's file into the open-list buffer; flag u drops played games */
static void load_smart(u8 i) {
    u8 file[32];
    u16 at, m;
    str_copy(file, (const u8 *) SMART_DIR, sizeof (file));
    str_append(file, smart_file[i], sizeof (file));
    load_one(3, (const char *) file);
    if (smart_flags[i] & 1) {
        const u8 *p;
        at = 0;
        while (at < llen[3]) {
            u8 save;
            p = lbuf[3] + at;
            m = line_len(p, lbuf[3] + llen[3]);
            save = lbuf[3][at + m];
            lbuf[3][at + m] = 0;
            if (m && find(2, p, &(u16){0})) {
                lbuf[3][at + m] = save;
                cut(3, at, m);
                continue;
            }
            lbuf[3][at + m] = save;
            at += m + 1;
        }
    }
}

/* The file name (no folders) of the first game in a row's list: the row
 * borrows that game's art. Surprise me has none (it changes every time). */
u8 list_first_name(u8 kind, u8 *out, u16 max) {
    u8 tmp[200];
    const u8 *b, *end;
    u16 m, i, cut_at = 0;
    if (kind == LIST_SURPRISE) {                /* a teaser: any game's art */
        u16 r = (u16) (((u32) rnd() * all_n) >> 16);
        memset(tmp, 0, sizeof (tmp));
        if (!all_n || all_rec > sizeof (tmp) || fs_read_at((const u8 *) ALL_FILE, (u32) (r + 1) * all_rec, tmp, all_rec))
            return 0;
        b = tmp;
        end = tmp + str_len(tmp);
    } else if (kind >= LIST_SMART) {
        u8 file[32];
        str_copy(file, (const u8 *) SMART_DIR, sizeof (file));
        str_append(file, smart_file[kind - LIST_SMART], sizeof (file));
        memset(tmp, 0, sizeof (tmp));
        if (fs_read_at(file, 0, tmp, sizeof (tmp) - 1)) return 0;
        b = tmp;
        end = tmp + str_len(tmp);
    } else {
        b = lbuf[buf_of(kind)];
        end = b + llen[buf_of(kind)];
    }
    m = path_len(b, end);
    for (i = 0; i < m; i++) if (b[i] == '/') cut_at = i + 1;
    if (m <= cut_at || m - cut_at >= max) return 0;
    memcpy(out, b + cut_at, m - cut_at);
    out[m - cut_at] = 0;
    return 1;
}

/* A game at row `index` of the open folder was deleted: take its row out of
 * the folder list on the card too (header + offset table), so the list stays
 * in step with the folder. `here` = the file was in this folder (not a link to
 * another one), so the folder's own entry count drops as well. */
void list_drop(u16 index, u8 here) {
    u16 raw;
    if (virt || index < extra) return;
    index -= extra;
    if (!use_idx || index >= idx_n) return;
    memcpy(idx_off + index, idx_off + index + 1, (idx_n - index - 1) * 2);
    idx_n--;
    raw = (idx_hdr[6] << 8) | idx_hdr[7];
    if (here && raw) raw--;
    idx_hdr[4] = idx_n >> 8; idx_hdr[5] = idx_n;
    idx_hdr[6] = raw >> 8;   idx_hdr[7] = raw;
    if (fs_write_at(idx_path, 0, idx_hdr, 12)
            || (idx_n && fs_write_at(idx_path, 12, idx_off, idx_n * 2))) use_idx = 0;
}

/* Takes a deleted game out of Recently played, Favorites and Most played. */
void list_forget(const u8 *full) {
    static const char *const files[3] = {RECENT_FILE, FAVS_FILE, PLAYS_FILE};
    u16 at, m;
    u8 k;
    for (k = 0; k < 3; k++) {
        if ((m = find(k, full, &at))) {
            cut(k, at, m);
            save_one(k, files[k]);
        }
    }
}

static u8 build_extras(void) {
    u8 n = 0, i;
    if (llen[0]) extra_kind[n++] = LIST_CONT;
    if (llen[0]) extra_kind[n++] = LIST_RECENT;
    if (llen[1]) extra_kind[n++] = LIST_FAVS;
    if (all_n) extra_kind[n++] = LIST_SURPRISE;
    if (llen[2]) extra_kind[n++] = LIST_PLAYED;
    for (i = 0; i < smart_n; i++) extra_kind[n++] = LIST_SMART + i;
    if (has_music) extra_kind[n++] = LIST_JUKE;
    return n;
}

/* How many list rows the library root has now */
u8 list_extra_rows(void) {
    return build_extras();
}

u8 list_has_favs(void) {
    return llen[1] != 0;
}

u8 list_is_fav(const u8 *full) {
    u16 at;
    return find(1, full, &at) ? 1 : 0;
}

u8 list_fav_toggle(const u8 *full) {
    u16 at, m = find(1, full, &at);
    u8 now;
    if (m) { cut(1, at, m); now = 0; }
    else now = put_first(1, full, 60);
    save_one(1, FAVS_FILE);
    return now;
}

static u16 index_lines(u8 k) {
    const u8 *p = lbuf[k], *end = lbuf[k] + llen[k];
    u16 n = 0, m;
    while (p < end && n < 64) {
        m = line_len(p, end);
        if (m) vstart[n++] = p - lbuf[k];
        p += m + 1;
    }
    return n;
}

static u8 lower(u8 c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static u8 ext_is(const u8 *name, u16 n, const char *e) {
    u16 m = str_len((const u8 *) e), i;
    if (n <= m) return 0;
    for (i = 0; i < m; i++) {
        if (lower(name[n - m + i]) != (u8) e[i]) return 0;
    }
    return 1;
}

u8 fs_shown(const u8 *name, u8 is_dir, u8 at_root) {
    u16 n = str_len(name);
    if (name[0] == '.') return 0;                               /* Mac junk, hidden */
    if (is_dir) {
        if (at_root && (same(name, "VMENU") || same(name, "MEGA")
                || same(name, "System Volume Information"))) return 0;
        return 1;
    }
    if (at_root && str_starts(name, (const u8 *) "0 Visual Menu")) return 0;   /* this menu */
    if (ext_is(name, n, ".md") || ext_is(name, n, ".gen") || ext_is(name, n, ".smd")
            || ext_is(name, n, ".sms") || ext_is(name, n, ".sg") || ext_is(name, n, ".32x")
            || ext_is(name, n, ".iso") || ext_is(name, n, ".nes")) return 1;
    if (ext_is(name, n, ".cue")) return 3;
    if (ext_is(name, n, ".bin")) return 2;
    return 0;
}

static const char hex[] = "0123456789ABCDEF";

u8 list_open(const u8 *path, u16 *count) {
    u8 resp, up[PATH_MAX + 1];
    u16 raw, i, n;
    u32 c;

    use_idx = 0;
    virt = 0;
    extra = 0;
    if (path[0] == LIST_PATH) {                 /* one of the lists */
        virt = list_kind(path[1]);
        if (virt == LIST_SURPRISE && open_kind != LIST_SURPRISE) list_shuffle();
        open_kind = virt;
        if (virt >= LIST_SMART) load_smart(virt - LIST_SMART);
        vn = index_lines(buf_of(virt));
        *count = vn;
        return 0;
    }
    open_kind = 0;                              /* Surprise me picks anew next time */
    resp = fs_open_dir(path, &raw);
    if (resp) return resp;
    if (path[0] == '/' && path[1] == 0) extra = build_extras();
    *count = raw + extra;

    n = str_len(path);
    for (i = 0; i <= n && i < PATH_MAX; i++) up[i] = path[i] >= 'a' && path[i] <= 'z' ? path[i] - 32 : path[i];
    c = crc32(up, n);
    str_copy(idx_path, (const u8 *) "/VMENU/IDX/0/00000000.IDX", sizeof (idx_path));
    idx_path[11] = hex[c >> 28];
    for (i = 0; i < 8; i++) idx_path[13 + i] = hex[(c >> (28 - 4 * i)) & 15];

    if (fs_read_at(idx_path, 0, rec, 12)) return 0;
    memcpy(idx_hdr, rec, 12);
    if (rec[0] != 'V' || rec[1] != 'M' || rec[2] != 'I' || rec[3] != '1') return 0;
    idx_n = (rec[4] << 8) | rec[5];
    if (((rec[6] << 8) | rec[7]) != raw) { dbg("index out of date\n"); return 0; }
    if (idx_n > MAX_ENTRIES) return 0;
    if (idx_n && fs_read_at(idx_path, 12, idx_off, idx_n * 2)) return 0;
    use_idx = 1;
    *count = idx_n + extra;
    return 0;
}

u8 list_get(u16 index, Entry *e) {
    u8 resp, nl, ll;
    e->link[0] = 0;
    e->kind = 0;
    if (virt) {                                 /* a full path: "/dir/dir/game.md" */
        const u8 *b = lbuf[buf_of(virt)], *p, *end = b + llen[buf_of(virt)];
        u16 m, cut_at = 0, i;
        if (index >= vn) return 0x50;
        p = b + vstart[index];
        m = path_len(p, end);
        for (i = 0; i < m; i++) if (p[i] == '/') cut_at = i;
        if (cut_at + 1 >= m || m - cut_at - 1 > NAME_MAX || cut_at > NAME_MAX) return 0x51;
        memcpy(e->name, p + cut_at + 1, m - cut_at - 1);
        e->name[m - cut_at - 1] = 0;
        memcpy(e->link, p, cut_at ? cut_at : 1);
        e->link[cut_at ? cut_at : 1] = 0;
        e->is_dir = 0;
        return 0;
    }
    if (index < extra && extra_kind[index] == LIST_CONT) {   /* the last game, ready to start */
        const u8 *p = lbuf[0], *end = lbuf[0] + llen[0];
        u16 m = path_len(p, end), cut_at = 0, i;
        for (i = 0; i < m; i++) if (p[i] == '/') cut_at = i;
        if (cut_at + 1 >= m || m - cut_at - 1 > NAME_MAX || cut_at > NAME_MAX) return 0x51;
        memcpy(e->name, p + cut_at + 1, m - cut_at - 1);
        e->name[m - cut_at - 1] = 0;
        memcpy(e->link, p, cut_at ? cut_at : 1);
        e->link[cut_at ? cut_at : 1] = 0;
        e->is_dir = 0;
        e->kind = LIST_CONT;
        return 0;
    }
    if (index < extra) {
        e->kind = extra_kind[index];
        e->is_dir = 1;
        str_copy(e->name, list_title(e->kind), NAME_MAX);
        return 0;
    }
    index -= extra;
    if (!use_idx) return fs_get_entry(index, e);
    if (index >= idx_n) return 0x50;
    resp = fs_read_at(idx_path, (u32) idx_off[index] * 4, rec, sizeof (rec));
    if (resp) return resp;
    nl = rec[1] > NAME_MAX ? NAME_MAX : rec[1];
    ll = rec[2] > NAME_MAX ? NAME_MAX : rec[2];
    e->is_dir = rec[0];
    memcpy(e->name, rec + 4, nl);
    e->name[nl] = 0;
    memcpy(e->link, rec + 4 + rec[1], ll);
    e->link[ll] = 0;
    return 0;
}
