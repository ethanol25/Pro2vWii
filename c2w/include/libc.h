#ifndef LIBC_H
#define LIBC_H

#include "types.h"

// already in the driver blob, free to use
void *memcpy(void *dst, const void *src, u32 n);
void *memmove(void *dst, const void *src, u32 n);
void *memset(void *dst, int c, u32 n);
int memcmp(const void *a, const void *b, u32 n);
int strncmp(const char *a, const char *b, u32 n);
u32 strnlen(const char *s, u32 n);
int printf(const char *fmt, ...);

#endif
