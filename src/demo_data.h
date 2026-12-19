#ifndef DEMO_DATA_H
#define DEMO_DATA_H

#include "sys.h"

typedef struct {
    const char *parent;
    const char *name;
    u8 is_dir;
} DemoEntry;

typedef struct {
    const char *path;
    const u8 *data;     /* 0: compressed in the art blob (playtest build, tools/mkdemo.py --blob) */
    u32 len;            /* bytes when read */
    u32 blob;           /* ROM offset of the compressed bytes (tools/lzw2.py), read through the Sega mapper */
    u32 clen;
} DemoFile;

extern const DemoEntry demo_entries[];
extern const u16 demo_entry_count;
extern const DemoFile demo_files[];
extern const u16 demo_file_count;

#endif
