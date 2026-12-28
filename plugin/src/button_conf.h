#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>

// "mapping" in Controller-*.conf, "a":[9] = xbox 9 presses pro a
inline bool ParseButtonConf(const char *text, uint32_t map[18])
{
    static const struct { const char *name; uint8_t bit; } names[] = {
        {"up", 0}, {"left", 1}, {"zr", 2}, {"x", 3}, {"a", 4}, {"y", 5}, {"b", 6}, {"zl", 7},
        {"reserved", 8}, {"r", 9}, {"plus", 10}, {"home", 11}, {"minus", 12}, {"l", 13},
        {"down", 14}, {"right", 15}, {"rstick", 16}, {"lstick", 17},
    };
    std::memset(map, 0, 18 * sizeof(uint32_t));
    const char *p = std::strstr(text, "\"mapping\"");
    if (!p || !(p = std::strchr(p, '{')))
        return false;
    const char *end = std::strchr(p, '}');
    if (!end)
        return false;
    bool any = false;
    while ((p = std::strchr(p, '"')) && p < end) {
        const char *key = ++p;
        p = std::strchr(p, '"');
        if (!p || p > end)
            return false;
        const size_t length = p - key;
        const char *open = std::strchr(p, '[');
        const char *close = open ? std::strchr(open, ']') : nullptr;
        if (!close || close > end)
            return false;
        int bit = -1;
        for (const auto &n : names) {
            if (std::strlen(n.name) == length && !std::strncmp(n.name, key, length))
                bit = n.bit;
        }
        for (const char *v = open + 1; bit >= 0 && v < close;) {
            char *next;
            const long from = std::strtol(v, &next, 10);
            if (next == v || next > close)
                break;
            if (from >= 0 && from < 18) {
                map[from] |= 1u << bit;
                any = true;
            }
            v = next;
            while (v < close && (*v == ',' || *v == ' ' || *v == '\n' || *v == '\r' || *v == '\t'))
                ++v;
        }
        p = close + 1;
    }
    return any;
}
