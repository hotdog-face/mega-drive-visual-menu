/* Basic types and helpers shared by the menu and Krikzz's everdrive.c. */
#ifndef SYS_H
#define SYS_H

#define s8      char
#define s16     short
#define s32     long

#define u8      unsigned char
#define u16     unsigned short
#define u32     unsigned long

#define vu8     volatile unsigned char
#define vu16    volatile unsigned short
#define vu32    volatile unsigned long

#define NULL    ((void *)0)

void mem_copy(void *src, void *dst, u16 len);
u32 min(u32 v1, u32 v2);

void *memcpy(void *dst, const void *src, unsigned long n);
void *memset(void *dst, int c, unsigned long n);
unsigned long strlen(const char *s);

u16 str_len(const u8 *s);
void str_copy(u8 *dst, const u8 *src, u16 max);
void str_append(u8 *dst, const u8 *src, u16 max);
u8 str_starts(const u8 *s, const u8 *prefix);

#endif
