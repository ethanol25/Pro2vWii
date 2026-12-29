#include "release.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr char kDownloads[] = "https://github.com/siahisaforker/Pro2vWii/releases/download/";
constexpr char kFile[] = "/pro2vwii.wps";
constexpr size_t kMaxSize = 8 * 1024 * 1024;

// value behind "key":, empty = not there
// quotes inside texts are escaped, no false hits
std::string Value(const std::string &json, size_t key)
{
    size_t at = json.find(':', key);
    if (at == std::string::npos)
        return {};
    at = json.find_first_not_of(" \t\r\n", at + 1);
    if (at == std::string::npos)
        return {};
    const bool quoted = json[at] == '"';
    const size_t end = quoted ? json.find('"', ++at) : json.find_first_of(",}] \t\r\n", at);
    return end == std::string::npos ? std::string() : json.substr(at, end - at);
}

struct Version {
    unsigned number[3];
    // 0 = beta or so
    unsigned final;
    unsigned beta;
};

bool ReadVersion(const char *text, Version &out)
{
    out = {};
    int used = 0;
    if (std::sscanf(text, "v%u.%u.%u%n", &out.number[0], &out.number[1], &out.number[2], &used) != 3)
        return false;
    text += used;
    if (*text && *text != '-')
        return false;
    out.final = !*text;
    text += std::strcspn(text, "0123456789");
    out.beta = static_cast<unsigned>(std::strtoul(text, nullptr, 10));
    return true;
}

uint32_t Turn(uint32_t x, int n)
{
    return x >> n | x << (32 - n);
}

constexpr uint32_t kRounds[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

void Block(uint32_t h[8], const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; ++i, p += 4)
        w[i] = static_cast<uint32_t>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3];
    for (int i = 16; i < 64; ++i) {
        const uint32_t a = w[i - 15], b = w[i - 2];
        w[i] = w[i - 16] + w[i - 7] + (Turn(a, 7) ^ Turn(a, 18) ^ a >> 3) + (Turn(b, 17) ^ Turn(b, 19) ^ b >> 10);
    }
    uint32_t s[8];
    std::memcpy(s, h, sizeof(s));
    for (int i = 0; i < 64; ++i) {
        const uint32_t t1 = s[7] + (Turn(s[4], 6) ^ Turn(s[4], 11) ^ Turn(s[4], 25)) +
                            ((s[4] & s[5]) ^ (~s[4] & s[6])) + kRounds[i] + w[i];
        const uint32_t t2 = (Turn(s[0], 2) ^ Turn(s[0], 13) ^ Turn(s[0], 22)) +
                            ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
        std::memmove(s + 1, s, 7 * sizeof(s[0]));
        s[0] = t1 + t2;
        s[4] += t1;
    }
    for (int i = 0; i < 8; ++i)
        h[i] += s[i];
}

} // namespace

bool ParseRelease(const std::string &json, Release &out)
{
    out = {};
    const size_t tag = json.find("\"tag_name\"");
    if (tag == std::string::npos)
        return false;
    out.version = Value(json, tag);
    Version version;
    if (!ReadVersion(out.version.c_str(), version))
        return false;

    // one block per file, the url comes last
    size_t start = json.find("\"assets\"");
    while (start != std::string::npos) {
        const size_t link = json.find("\"browser_download_url\"", start);
        if (link == std::string::npos)
            return false;
        const std::string url = Value(json, link);
        if (url == kDownloads + out.version + kFile) {
            const size_t size = json.rfind("\"size\"", link), digest = json.rfind("\"digest\"", link);
            if (size == std::string::npos || size < start || digest == std::string::npos || digest < start)
                return false;
            const std::string hash = Value(json, digest);
            out.url = url;
            out.size = std::strtoul(Value(json, size).c_str(), nullptr, 10);
            if (hash.compare(0, 7, "sha256:") != 0 || hash.size() != 7 + 64 || !out.size || out.size > kMaxSize)
                return false;
            out.sha256 = hash.substr(7);
            return true;
        }
        start = link + 1;
    }
    return false;
}

bool IsNewer(const char *version, const char *than)
{
    Version a, b;
    if (!ReadVersion(version, a) || !ReadVersion(than, b))
        return false;
    for (int i = 0; i < 3; ++i) {
        if (a.number[i] != b.number[i])
            return a.number[i] > b.number[i];
    }
    return a.final != b.final ? a.final > b.final : a.beta > b.beta;
}

std::string Sha256(const uint8_t *data, size_t size)
{
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    size_t at = 0;
    for (; at + 64 <= size; at += 64)
        Block(h, data + at);
    uint8_t last[128] = {};
    const size_t rest = size - at, end = rest < 56 ? 64 : 128;
    if (rest)
        std::memcpy(last, data + at, rest);
    last[rest] = 0x80;
    for (int i = 0; i < 8; ++i)
        last[end - 1 - i] = static_cast<uint8_t>(static_cast<uint64_t>(size) * 8 >> (8 * i));
    Block(h, last);
    if (end == 128)
        Block(h, last + 64);
    char text[65];
    for (int i = 0; i < 8; ++i)
        std::snprintf(text + 8 * i, 9, "%08x", static_cast<unsigned>(h[i]));
    return text;
}
