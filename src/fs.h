/* Storage backend: the real SD card through the cart (fs_cart.c), or the
 * built-in demo data for emulators (fs_demo.c). */
#ifndef FS_H
#define FS_H

#include "sys.h"

#define NAME_MAX    120
#define PATH_MAX    384
#define MAX_ENTRIES 1500      /* largest card folder 186, largest list 741; 3000 left only 1.4 KB of stack (hangs) */

typedef struct {
    u8 name[NAME_MAX + 1];
    u8 is_dir;
    u8 kind;                /* 0 file or folder, LIST_RECENT / LIST_FAVS for those rows */
    u8 link[NAME_MAX + 1];  /* starting with '/': the game's own folder (in those lists) */  /* folder(s) the game sits in, under the open folder: a
                             * folder holding just one game is listed as that game */
} Entry;

/* 0 on success, otherwise an error code to show. */
u8 fs_init(void);
const u8 *fs_backend_name(void);

/* Opens a folder; returns the number of entries (folders first, sorted).
 * Only folders and files that can start (fs_shown) are listed. */
u8 fs_open_dir(const u8 *path, u16 *count);

/* Reads entry `index` of the open folder (link left empty). */
u8 fs_get_entry(u16 index, Entry *e);

/* Part of a file, from byte `off`. */
u8 fs_read_at(const u8 *path, u32 off, void *dst, u16 len);

/* The menu's view of a folder (list.c): the card's index file for it when
 * there is a current one (tools/mkindex.py), else the filtered listing. */
u8 list_open(const u8 *path, u16 *count);
u8 list_get(u16 index, Entry *e);

/* Recently played and Favorites: lists of full game paths on the card,
 * shown as the first rows of the library. Their "folder" paths start with
 * LIST_PATH (byte 1), then the kind letter. */
#define LIST_RECENT     1
#define LIST_FAVS       2
#define LIST_SURPRISE   3
#define LIST_PLAYED     4
#define LIST_SMART      5       /* 5.. : smart rows from VMENU/SMART/LISTS.TXT */
#define LIST_JUKE       9       /* the jukebox (juke.c): a screen, not a list */
#define LIST_CONT       10      /* Continue: the last game played, as a game row */
#define LIST_PATH       1
u8 list_letter(u8 kind);                /* the path letter of a list kind */
u8 list_kind(u8 letter);
const u8 *list_title(u8 kind);
void list_seed(u32 s);
void list_shuffle(void);                /* Surprise me: new picks (reopen the list after) */
void list_time(const u8 *full, u16 mins);
void list_counts(const u8 *full, u16 *plays, u16 *mins);
void lists_load(void);
u8 list_is_fav(const u8 *full);
u8 list_has_favs(void);
u8 list_fav_toggle(const u8 *full);     /* 1 now a favorite, 0 not */
void list_played(const u8 *full);
u8 list_extra_rows(void);
void list_drop(u16 index, u8 here);
void list_forget(const u8 *full);
u8 list_first_name(u8 kind, u8 *out, u16 max);

/* 0 = hide, 1 = show, 2 = a .bin (hidden if the folder has a .cue), 3 = a .cue */
u8 fs_shown(const u8 *name, u8 is_dir, u8 at_root);

/* Loads a whole file into RAM. Returns 0 and sets *len, or an error. */
u8 fs_read_file(const u8 *path, u8 *dst, u16 max, u16 *len);

/* Reads a file a piece at a time (one file open at once). */
u8 fs_stream_open(const u8 *path, u32 *size);
u8 fs_stream_read(void *dst, u16 len);
void fs_stream_close(void);

/* Writes a whole file (creates or replaces it). */
u8 fs_write_file(const u8 *path, const u8 *src, u16 len);
u8 fs_write_at(const u8 *path, u32 off, const void *src, u16 len);
u8 fs_append(const u8 *path, const void *src, u16 len);
/* drop stray bytes in the cart's FIFO (USB host traffic); no-op elsewhere */
void fs_flush(void);
/* fs_launch: a 32X game and no 32X (VMENU/HAS32X.TXT absent) */
#define FS_NEEDS_32X 0x32
u8 fs_delete(const u8 *path);
u8 fs_clock(u32 *minutes);              /* the cart's clock in minutes since 2000; 0 = ok */

/* ---- save states (resume.c)
 * fs_info: size and FAT date/time of a file (0 = it exists).
 * fs_map: loads a whole save state (up to 256 KB) into the cart's buffer; then fs_peek(base, off, dst, len)
 *   copies pieces of it into RAM (base is only meaningful to fs_peek).
 * fs_copy: copies a file of up to 256 KB (creates or replaces dst). */
u8 fs_info(const u8 *path, u32 *size, u16 *date, u16 *time);
u8 fs_map(const u8 *path, const u8 **base);
void fs_peek(const u8 *base, u32 off, void *dst, u16 len);
u8 fs_copy(const u8 *src, const u8 *dst);
/* the emulator build's theme for captures (make demo THEME=n); 0xFF: none */
u8 fs_theme_override(void);

/* Starts a game. Only returns on error. */
u8 fs_launch(const u8 *path);

#endif
