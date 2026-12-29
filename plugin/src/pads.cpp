#include "pads.h"
#include "button_conf.h"
#include "log.h"
#include "nand.h"

#include <mocha/mocha.h>

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

bool gClassicPro = true;

namespace {

int HexNibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool ReadButtonMap(const char *path, uint32_t map[18])
{
    FILE *file = std::fopen(path, "rb");
    if (!file)
        return false;
    static char text[4097];
    const size_t n = std::fread(text, 1, sizeof(text) - 1, file);
    std::fclose(file);
    text[n] = 0;
    return ParseButtonConf(text, map);
}

// numbers from driver/include/pad_device.h
enum PadType : uint8_t {
    PAD_XBOX_SERIES, PAD_XBOX_ONE, PAD_DUALSHOCK4, PAD_DUALSENSE, PAD_SWITCH, PAD_STADIA,
    PAD_WIIU_PRO, PAD_NONE = 0xff
};

// from a bloopair file: ver, magic, vid, pid
PadType TypeOfPad(const uint8_t *header)
{
    static constexpr struct { uint32_t id; PadType type; } kTypes[] = {
        {0x054c05c4, PAD_DUALSHOCK4}, {0x054c09cc, PAD_DUALSHOCK4}, {0x0f0d00f6, PAD_DUALSHOCK4},
        {0x1532100a, PAD_DUALSHOCK4}, {0x146b0d01, PAD_DUALSHOCK4},
        {0x054c0ce6, PAD_DUALSENSE}, {0x054c0df2, PAD_DUALSENSE},
        {0x057e2006, PAD_SWITCH}, {0x057e2007, PAD_SWITCH}, {0x057e2009, PAD_SWITCH},
        {0x057e2017, PAD_SWITCH}, {0x057e2019, PAD_SWITCH}, {0x057e201a, PAD_SWITCH},
        {0x045e02e0, PAD_XBOX_ONE}, {0x045e02fd, PAD_XBOX_ONE}, {0x045e0b00, PAD_XBOX_ONE},
        {0x045e0b05, PAD_XBOX_ONE}, {0x045e0b0a, PAD_XBOX_ONE},
        {0x18d19400, PAD_STADIA},
    };
    const uint32_t id = static_cast<uint32_t>(header[2]) << 24 | header[3] << 16 |
                        header[4] << 8 | header[5];
    // third party switch pads
    if (header[1] == 0xB2)
        return PAD_SWITCH;
    for (const auto &t : kTypes) {
        if (t.id == id)
            return t.type;
    }
    return PAD_NONE;
}

// P2D1 + 23 byte entries: addr as on air, type, key as on air (0 = none)
// P2D2 = classic controller, not pro
struct OtherPads {
    uint8_t data[4 + 10 * 23] = {'P', '2', 'D', static_cast<uint8_t>(gClassicPro ? '1' : '2')};
    size_t used = 4;

    void Add(const uint8_t *addr, PadType type, const uint8_t *key)
    {
        if (used + 23 > sizeof(data))
            return;
        uint8_t *e = data + used;
        for (int i = 0; i < 6; ++i)
            e[i] = addr[5 - i];
        e[6] = type;
        for (int i = 0; i < 16; ++i)
            e[7 + i] = key ? key[15 - i] : 0;
        used += 23;
    }
};

bool HasPadFile(const uint8_t *addr)
{
    char path[80];
    std::snprintf(path, sizeof(path), "/vol/external01/wiiu/bloopair/devices/%02X%02X%02X%02X%02X%02X.bin",
                  addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
    FILE *file = std::fopen(path, "rb");
    if (file)
        std::fclose(file);
    return file != nullptr;
}

// ios-pad's pairing table, its pad list is right behind
constexpr uint32_t kPairings = 0x121570e4;
constexpr size_t kInfos = 0x90;
constexpr size_t kInfoSize = 0x94;
constexpr size_t kList = 0x694;
constexpr size_t kEntrySize = 0x46;
constexpr size_t kPairingMax = 10;

// same byte order as bloopair's files
const uint8_t *KeyInTable(const uint8_t *table, const uint8_t *addr)
{
    static constexpr uint8_t kNone[16] = {};
    for (size_t i = 0; i < kPairingMax; ++i) {
        const uint8_t *info = table + kInfos + i * kInfoSize;
        if (std::memcmp(info + 0x40, addr, 6) == 0)
            return std::memcmp(info + 0x46, kNone, 16) != 0 ? info + 0x46 : nullptr;
    }
    return nullptr;
}

// wii u pro controllers + bloopair before 1.1.0, no files on the sd
template <typename AddLayout>
void AddFromConsole(OtherPads &pads, AddLayout addLayout)
{
    alignas(4) static uint8_t table[(kList + 1 + kPairingMax * kEntrySize + 3) & ~3u];
    for (size_t i = 0; i < sizeof(table); i += 4) {
        uint32_t word;
        if (Mocha_IOSUKernelRead32(kPairings + i, &word) != MOCHA_RESULT_SUCCESS) {
            Log("pairing table read failed\n");
            return;
        }
        std::memcpy(table + i, &word, 4);
    }
    const uint8_t *list = table + kList;
    if (list[0] > kPairingMax)
        return;
    for (size_t i = 0; i < list[0]; ++i) {
        const uint8_t *e = list + 1 + i * kEntrySize;
        const uint8_t magic = e[65];
        if (HasPadFile(e))
            continue;
        if (magic == 0xB1 || magic == 0xB2) {
            // same as a file's header
            const uint8_t header[6] = {0, magic, e[66], e[67], e[68], e[69]};
            const PadType type = TypeOfPad(header);
            const uint8_t *key = KeyInTable(table, e);
            if (type == PAD_NONE || type == PAD_STADIA) {
                Log("no support for %02x%02x:%02x%02x\n", e[66], e[67], e[68], e[69]);
                continue;
            }
            pads.Add(e, type, key);
            Log("old bloopair pad, type %u, key %d\n", static_cast<unsigned>(type), key ? 1 : 0);
            if (type == PAD_XBOX_ONE)
                addLayout(e, "Xbox-One");
            continue;
        }
        // bloopair's pads have the same name
        if (std::memcmp(e + 6, "Nintendo RVL-CNT-01-UC", 22) != 0 || magic == 0xB3 || magic == 0xB4)
            continue;
        pads.Add(e, PAD_WIIU_PRO, nullptr);
        Log("wii u pro controller\n");
    }
}

// wii side reads it as "other"
bool WriteShared(const char *path, const uint8_t *data, size_t size)
{
    FILE *file = std::fopen(path, "wb");
    if (!file)
        return false;
    const bool ok = std::fwrite(data, 1, size, file) == size;
    std::fclose(file);
    chmod(path, 0666);
    return ok;
}

} // namespace

// P2K1 + 33 byte entries, P2M1 + 78 byte entries, P2D1 + 23 byte entries
void StagePads()
{
    constexpr char kDevices[] = "/vol/external01/wiiu/bloopair/devices";
    uint8_t out[4 + 4 * 33];
    std::memcpy(out, "P2K1", 4);
    size_t used = 4;
    uint8_t maps[4 + 4 * 78];
    std::memcpy(maps, "P2M1", 4);
    size_t mapsUsed = 4;
    OtherPads others;

    // this pad's layout, then its kind's
    auto addLayout = [&](const uint8_t *addr, const char *kind) {
        char own[160], all[160];
        std::snprintf(own, sizeof(own), "/vol/external01/wiiu/bloopair/Controller-%02X%02X%02X%02X%02X%02X.conf",
                      addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
        std::snprintf(all, sizeof(all), "/vol/external01/wiiu/bloopair/Controller-%s.conf", kind);
        uint32_t map[18];
        if (mapsUsed + 78 > sizeof(maps) || !(ReadButtonMap(own, map) || ReadButtonMap(all, map)))
            return;
        for (int i = 0; i < 6; ++i)
            maps[mapsUsed + i] = addr[5 - i];
        std::memcpy(maps + mapsUsed + 6, map, sizeof(map));
        mapsUsed += 78;
        Log("button layout from bloopair\n");
    };

    DIR *dir = opendir(kDevices);
    if (!dir)
        Log("no bloopair devices dir\n");
    while (struct dirent *entry = dir ? readdir(dir) : nullptr) {
        const char *name = entry->d_name;
        if (std::strlen(name) != 16 || std::strcmp(name + 12, ".bin") != 0)
            continue;
        uint8_t addr[6];
        bool ok = true;
        for (int i = 0; i < 6 && ok; ++i) {
            int hi = HexNibble(name[i * 2]), lo = HexNibble(name[i * 2 + 1]);
            ok = hi >= 0 && lo >= 0;
            addr[i] = static_cast<uint8_t>((hi << 4) | lo);
        }
        if (!ok)
            continue;

        char path[128];
        std::snprintf(path, sizeof(path), "%s/%s", kDevices, name);
        FILE *file = std::fopen(path, "rb");
        if (!file)
            continue;
        uint8_t data[33];
        const size_t n = std::fread(data, 1, sizeof(data), file);
        std::fclose(file);
        if (n < 6 || data[0] != 0)
            continue;
        const PadType type = TypeOfPad(data);
        // b1, b2 = regular bluetooth
        if (n >= 22 && (data[1] == 0xB1 || data[1] == 0xB2)) {
            if (type == PAD_NONE || type == PAD_STADIA) {
                Log("no support for %s %02x%02x:%02x%02x\n", name, data[2], data[3], data[4], data[5]);
                continue;
            }
            others.Add(addr, type, data + 6);
            Log("key %s type %u\n", name, static_cast<unsigned>(type));
            if (type == PAD_XBOX_ONE)
                addLayout(addr, "Xbox-One");
            continue;
        }
        // b4 = ble
        if (n != sizeof(data) || data[1] != 0xB4 || used + 33 > sizeof(out))
            continue;

        uint8_t *e = out + used;
        for (int i = 0; i < 6; ++i)
            e[i] = addr[5 - i];
        e[6] = data[6];
        std::memcpy(e + 7, data + 7, 16);
        std::memcpy(e + 23, data + 23, 8);
        // stored be, air is le
        e[31] = data[32];
        e[32] = data[31];
        used += 33;
        Log("ble key %s\n", name);

        if (type == PAD_STADIA)
            others.Add(addr, type, nullptr);
        else
            addLayout(addr, "Xbox-Series");
    }
    if (dir)
        closedir(dir);
    AddFromConsole(others, addLayout);

    if (const auto mounted = MountWiiNand(); mounted != MOCHA_RESULT_SUCCESS) {
        Log("vwii nand mount failed %d\n", static_cast<int>(mounted));
        return;
    }
    const auto stage = [](const char *what, const char *path, const uint8_t *data, size_t size, size_t entry) {
        const bool ok = WriteShared(path, data, size);
        Log("staged %u %s%s\n", static_cast<unsigned>((size - 4) / entry), what, ok ? "" : ", write failed");
    };
    stage("ble keys", "p2cmpt:/shared2/p2vwii.keys", out, used, 33);
    stage("layouts", "p2cmpt:/shared2/p2vwii.map", maps, mapsUsed, 78);
    stage("other pads", "p2cmpt:/shared2/p2vwii.pads", others.data, others.used, 23);
    // leftover from v0.4.8
    std::remove("p2cmpt:/shared2/p2vwii.btfw");
    for (char n = '0'; n < '4'; ++n) {
        char path[] = "p2cmpt:/shared2/pro2vwii.vc0";
        path[sizeof(path) - 2] = n;
        std::remove(path);
    }
    Mocha_UnmountFS("p2cmpt");
}

// ios-pad's own bt address (6) + chip version (8)
void LogPadChip()
{
    uint32_t v[4] = {};
    bool ok = true;
    for (uint32_t i = 0; i < 4 && ok; ++i)
        ok = Mocha_IOSUKernelRead32(0x1214e564 + i * 4, &v[i]) == MOCHA_RESULT_SUCCESS;
    if (ok)
        Log("wii u bt %08x %08x %08x %08x\n", static_cast<unsigned>(v[0]),
            static_cast<unsigned>(v[1]), static_cast<unsigned>(v[2]), static_cast<unsigned>(v[3]));
}
