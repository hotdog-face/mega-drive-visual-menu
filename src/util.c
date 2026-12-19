#include "sys.h"

/* gcc may emit calls to these even in freestanding code. */
void *memcpy(void *dst, const void *src, unsigned long n) {
    u8 *d = dst;
    const u8 *s = src;
    if (!(((u32) d | (u32) s) & 1)) {
        u32 *dl = (u32 *) d;
        const u32 *sl = (const u32 *) s;
        while (n >= 16) { *dl++ = *sl++; *dl++ = *sl++; *dl++ = *sl++; *dl++ = *sl++; n -= 16; }
        while (n >= 4) { *dl++ = *sl++; n -= 4; }
        d = (u8 *) dl;
        s = (const u8 *) sl;
    }
    while (n--) *d++ = *s++;
    return dst;
}

void *memset(void *dst, int c, unsigned long n) {
    u8 *d = dst;
    if (!((u32) d & 1)) {
        u32 v = (u8) c, *dl = (u32 *) d;
        v |= v << 8;
        v |= v << 16;
        while (n >= 16) { *dl++ = v; *dl++ = v; *dl++ = v; *dl++ = v; n -= 16; }
        while (n >= 4) { *dl++ = v; n -= 4; }
        d = (u8 *) dl;
    }
    while (n--) *d++ = (u8) c;
    return dst;
}

unsigned long strlen(const char *s) {
    const char *p = s;
    while (*p) p++;
    return p - s;
}

void mem_copy(void *src, void *dst, u16 len) {
    memcpy(dst, src, len);
}

u32 min(u32 v1, u32 v2) {
    return v1 < v2 ? v1 : v2;
}

u16 str_len(const u8 *s) {
    u16 n = 0;
    while (s[n]) n++;
    return n;
}

/* Copies at most max-1 characters and always terminates. */
void str_copy(u8 *dst, const u8 *src, u16 max) {
    u16 i = 0;
    while (src[i] && i + 1 < max) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

void str_append(u8 *dst, const u8 *src, u16 max) {
    u16 n = str_len(dst);
    if (n < max) str_copy(dst + n, src, max - n);
}

u8 str_starts(const u8 *s, const u8 *prefix) {
    while (*prefix) {
        if (*s++ != *prefix++) return 0;
    }
    return 1;
}
