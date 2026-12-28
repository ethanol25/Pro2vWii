#include <stdint.h>

// libgcc's take 550 bytes

// quotient in r0, rest in r1, big endian
static __attribute__((noinline)) uint64_t divide(uint32_t a, uint32_t b)
{
    uint32_t quotient = 0, rest = 0;
    for (int i = 0; i < 32; ++i) {
        const uint32_t top = rest >> 31;
        rest = rest << 1 | a >> 31;
        a <<= 1;
        quotient <<= 1;
        if (top || rest >= b) {
            rest -= b;
            quotient |= 1;
        }
    }
    return (uint64_t)quotient << 32 | rest;
}

#ifdef TEST_SMALL_DIV
#define NAME(x) small_##x
#else
#define NAME(x) __aeabi_##x
#endif

uint64_t NAME(uidivmod)(uint32_t a, uint32_t b)
{
    return divide(a, b);
}

uint64_t NAME(idivmod)(int32_t a, int32_t b)
{
    const uint64_t d = divide(a < 0 ? -(uint32_t)a : (uint32_t)a, b < 0 ? -(uint32_t)b : (uint32_t)b);
    uint32_t quotient = (uint32_t)(d >> 32), rest = (uint32_t)d;
    if ((a ^ b) < 0)
        quotient = -quotient;
    if (a < 0)
        rest = -rest;
    return (uint64_t)quotient << 32 | rest;
}

#ifndef TEST_SMALL_DIV
#pragma GCC diagnostic ignored "-Wattribute-alias"
// plain ones ignore r1
uint32_t __aeabi_uidiv(uint32_t a, uint32_t b) __attribute__((alias("__aeabi_uidivmod")));
int32_t __aeabi_idiv(int32_t a, int32_t b) __attribute__((alias("__aeabi_idivmod")));
#endif
