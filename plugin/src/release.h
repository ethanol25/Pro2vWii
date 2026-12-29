#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

struct Release {
    std::string version;
    std::string url;
    // hex, lowercase
    std::string sha256;
    size_t size = 0;
};

// github's answer about the newest release
bool ParseRelease(const std::string &json, Release &out);

// v0.8.3-beta1 < v0.8.3 < v0.8.4
bool IsNewer(const char *version, const char *than);

std::string Sha256(const uint8_t *data, size_t size);
