// raw lzma1, same settings as the makefile
#ifndef PRO2_LZMA_H
#define PRO2_LZMA_H

#ifndef PRO2_LZMA_LC
#define PRO2_LZMA_LC 1
#define PRO2_LZMA_LP 1
#define PRO2_LZMA_PB 1
#endif

// u16 each
enum {
    LZ_MATCH = 0,
    LZ_REP = LZ_MATCH + (12 << 4),
    LZ_REP0 = LZ_REP + 12,
    LZ_REP1 = LZ_REP0 + 12,
    LZ_REP2 = LZ_REP1 + 12,
    LZ_REP0_LONG = LZ_REP2 + 12,
    LZ_SLOT = LZ_REP0_LONG + (12 << 4),
    LZ_SPECIAL = LZ_SLOT + (4 << 6),
    LZ_ALIGN = LZ_SPECIAL + 128,
    // two choices, low, mid, high
    LZ_LEN = LZ_ALIGN + 16,
    LZ_LEN_SIZE = 2 + (16 << 3) * 2 + 256,
    LZ_REP_LEN = LZ_LEN + LZ_LEN_SIZE,
    LZ_LITERAL = LZ_REP_LEN + LZ_LEN_SIZE,
    LZ_PROBS = LZ_LITERAL + (0x300 << (PRO2_LZMA_LC + PRO2_LZMA_LP)),
};

struct lzma {
    const u8 *src, *end;
    u32 range, code;
    int bad;
};

static u32 lz_byte(struct lzma *z)
{
    if (z->src >= z->end) {
        z->bad = 1;
        return 0;
    }
    return *z->src++;
}

static void lz_fill(struct lzma *z)
{
    if (z->range < 1u << 24) {
        z->range <<= 8;
        z->code = z->code << 8 | lz_byte(z);
    }
}

static __attribute__((noinline)) u32 lz_bit(struct lzma *z, volatile u16 *p)
{
    u32 v = *p, bound;
    lz_fill(z);
    bound = (z->range >> 11) * v;
    if (z->code < bound) {
        z->range = bound;
        *p = (u16)(v + ((2048u - v) >> 5));
        return 0;
    }
    z->range -= bound;
    z->code -= bound;
    *p = (u16)(v - (v >> 5));
    return 1;
}

static u32 lz_tree(struct lzma *z, volatile u16 *p, u32 bits)
{
    u32 m = 1;
    for (u32 i = 0; i < bits; ++i)
        m = m << 1 | lz_bit(z, p + m);
    return m - (1u << bits);
}

static u32 lz_reverse(struct lzma *z, volatile u16 *p, u32 bits)
{
    u32 m = 1, out = 0;
    for (u32 i = 0; i < bits; ++i) {
        u32 b = lz_bit(z, p + m);
        m = m << 1 | b;
        out |= b << i;
    }
    return out;
}

static u32 lz_length(struct lzma *z, volatile u16 *p, u32 pos)
{
    if (!lz_bit(z, p))
        return 2 + lz_tree(z, p + 2 + (pos << 3), 3);
    if (!lz_bit(z, p + 1))
        return 10 + lz_tree(z, p + 2 + (16 << 3) + (pos << 3), 3);
    return 18 + lz_tree(z, p + 2 + (16 << 3) * 2, 8);
}

// 1 = all of dst written
static int lzma_unpack(volatile u8 *dst, u32 size, const u8 *src, u32 src_size, volatile u16 *p)
{
    struct lzma z = { src, src + src_size, 0xffffffffu, 0, 0 };
    u32 at = 0, state = 0, rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;

    for (u32 i = 0; i < LZ_PROBS; ++i)
        p[i] = 1024;
    for (u32 i = 0; i < 5; ++i)
        z.code = z.code << 8 | lz_byte(&z);

    while (at < size && !z.bad) {
        u32 pos = at & ((1u << PRO2_LZMA_PB) - 1), length;
        if (!lz_bit(&z, p + LZ_MATCH + (state << 4) + pos)) {
            u32 before = at ? dst[at - 1] : 0, m = 1;
            volatile u16 *lit = p + LZ_LITERAL + 0x300 *
                (((at & ((1u << PRO2_LZMA_LP) - 1)) << PRO2_LZMA_LC) + (before >> (8 - PRO2_LZMA_LC)));
            if (state >= 7) {
                u32 match = dst[at - rep0 - 1];
                do {
                    u32 b = match >> 7 & 1, got;
                    match <<= 1;
                    got = lz_bit(&z, lit + ((1 + b) << 8) + m);
                    m = m << 1 | got;
                    if (got != b)
                        break;
                } while (m < 0x100);
            }
            while (m < 0x100)
                m = m << 1 | lz_bit(&z, lit + m);
            dst[at++] = (u8)m;
            state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
            continue;
        }
        if (lz_bit(&z, p + LZ_REP + state)) {
            if (!lz_bit(&z, p + LZ_REP0 + state)) {
                if (!lz_bit(&z, p + LZ_REP0_LONG + (state << 4) + pos)) {
                    if (rep0 >= at)
                        return 0;
                    state = state < 7 ? 9 : 11;
                    dst[at] = dst[at - rep0 - 1];
                    ++at;
                    continue;
                }
            } else {
                u32 dist;
                if (!lz_bit(&z, p + LZ_REP1 + state))
                    dist = rep1;
                else {
                    if (!lz_bit(&z, p + LZ_REP2 + state))
                        dist = rep2;
                    else {
                        dist = rep3;
                        rep3 = rep2;
                    }
                    rep2 = rep1;
                }
                rep1 = rep0;
                rep0 = dist;
            }
            length = lz_length(&z, p + LZ_REP_LEN, pos);
            state = state < 7 ? 8 : 11;
        } else {
            u32 slot;
            rep3 = rep2;
            rep2 = rep1;
            rep1 = rep0;
            length = lz_length(&z, p + LZ_LEN, pos);
            state = state < 7 ? 7 : 10;
            slot = lz_tree(&z, p + LZ_SLOT + ((length < 6 ? length - 2 : 3) << 6), 6);
            rep0 = slot;
            if (slot >= 4) {
                u32 direct = (slot >> 1) - 1;
                rep0 = (2 | (slot & 1)) << direct;
                if (slot < 14)
                    rep0 += lz_reverse(&z, p + LZ_SPECIAL + rep0 - slot, direct);
                else {
                    u32 high = 0;
                    for (u32 i = direct - 4; i; --i) {
                        lz_fill(&z);
                        z.range >>= 1;
                        high <<= 1;
                        if (z.code >= z.range) {
                            z.code -= z.range;
                            high |= 1;
                        }
                    }
                    rep0 += (high << 4) + lz_reverse(&z, p + LZ_ALIGN, 4);
                }
            }
        }
        if (rep0 >= at || length > size - at)
            return 0;
        while (length--) {
            dst[at] = dst[at - rep0 - 1];
            ++at;
        }
    }
    return at == size && !z.bad;
}

#endif
