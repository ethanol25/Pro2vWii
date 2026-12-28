#ifndef UTILS_H
#define UTILS_H

#include <assert.h>
#include <string.h>

#include "egc_types.h"

#ifndef le16toh
#define le16toh(x) __builtin_bswap16(x)
#define htole16(x) __builtin_bswap16(x)
#endif

#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))

#define BIT(nr)        (1ull << (nr))
#define MIN2(x, y)     (((x) < (y)) ? (x) : (y))
#define MAX2(x, y)     (((x) > (y)) ? (x) : (y))
#define ROUNDUP32(x)   (((u32)(x) + 0x1f) & ~0x1f)
#define ROUNDDOWN32(x) (((u32)(x) - 0x1f) & ~0x1f)

#define UNUSED(x)                 (void)(x)
#define MEMBER_SIZE(type, member) sizeof(((type *)0)->member)

static inline void reverse_memcpy(void *restrict dst, const void *restrict src, int size)
{
    u8 *d = dst;
    const u8 *s = src;
    for (int i = 0; i < size; i++)
        d[i] = s[size - 1 - i];
}

#endif
