#include "menu_find.h"

namespace {

struct Signature {
    uint32_t first;
    uint32_t linked;    // bit per word with an address in it
    uint32_t hash;
    uint32_t words;
};

constexpr Signature kSignatures[MENU_PLACES] = {
    {0x7c0802a6, 0x00000228, 0xa7ca74bf, 20},
    {0x7c0802a6, 0x00920000, 0x0dfba816, 32},
    {0x7c0802a6, 0x00028a90, 0x05cfe4d2, 24},
    {0x7c0802a6, 0x0001a400, 0xa38ab3df, 22},
    {0x7c0802a6, 0x00000440, 0x46e9f8fc, 17},
    {0x7c0802a6, 0x00000d20, 0x55bb3507, 17},
    {0x7c0802a6, 0x00116900, 0xf75240d4, 32},
    {0x7c0802a6, 0x00000000, 0x2ed1c8bf, 30},
    {0x7c0802a6, 0x45a48000, 0x528a2752, 32},
    {0x7c0802a6, 0x8b488000, 0xa48451b0, 32},
    {0x3d400000, 0x00000011, 0x6e857abb, 9},
    {0x3ce00000, 0x00000005, 0x8dcb2843, 15},
};

uint32_t WithoutAddress(uint32_t word)
{
    return word & (word >> 26 == 18 ? 0xfc000003 : 0xffff0000);
}

uint32_t Hash(const uint32_t *code, const Signature &s)
{
    uint32_t hash = 0x811c9dc5;
    for (uint32_t i = 0; i < s.words; ++i) {
        hash = (hash ^ (s.linked >> i & 1 ? WithoutAddress(code[i]) : code[i])) * 0x01000193;
        hash ^= hash >> 15;
    }
    return hash;
}

} // namespace

void FindMenuPlaces(const uint32_t *code, uint32_t words, int32_t found[MENU_PLACES])
{
    for (int i = 0; i < MENU_PLACES; ++i)
        found[i] = -1;
    for (uint32_t at = 0; at + 32 <= words; ++at) {
        const uint32_t word = code[at];
        // function start or lis
        if (word != 0x7c0802a6 && word >> 26 != 15)
            continue;
        for (int i = 0; i < MENU_PLACES; ++i) {
            const Signature &s = kSignatures[i];
            if ((s.linked & 1 ? WithoutAddress(word) : word) == s.first && Hash(code + at, s) == s.hash)
                found[i] = found[i] == -1 ? static_cast<int32_t>(at) : -2;
        }
    }
}
