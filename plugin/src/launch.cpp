#include "launch.h"
#include "log.h"
#include "pads.h"

#include <mocha/mocha.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

#include <c2w_vc_img.h>
#include <c2w_wii_img.h>
#include <remotes_img.h>

namespace {

struct Image {
    const uint8_t *data;
    uint32_t size;
};

// sd may be gone at launch
constexpr char kDir[] = "p2mlc:/usr/pro2vwii";
constexpr char kCodeDir[] = "p2mlc:/usr/pro2vwii/code";
constexpr char kTempPath[] = "p2mlc:/usr/pro2vwii/code/c2w.tmp";
constexpr char kWiiPath[] = "p2mlc:/usr/pro2vwii/code/c2w.img";
constexpr char kVcPath[] = "p2mlc:/usr/pro2vwii/code/c2wvc.img";

// dead code, 0x05074a18 gets overwritten
constexpr uint32_t kMcpPathScratch = 0x05054D80;
constexpr uint32_t kMcpVcPathScratch = 0x05052A98;

struct Patch {
    uint32_t address;
    uint32_t expected;
    uint32_t replacement;
    // written by us
    bool ours = false;
};

// wii mode c2w in mcp's file table
// title 0 + name = full path
Patch gPathPatches[] = {
    {0x050089C0, 0x2902D129, 0x290246C0},
    {0x050623C0, 0x00050010, 0x00000000},
    {0x050623C4, 0x10004000, 0x00000000},
    {0x050623C8, 0x05062344, kMcpPathScratch},
};

// "/vol/storage_mlc01/usr/pro2vwii/code/c2w.img"
Patch gStringPatches[] = {
    {0x05054D80, 0xE352000C, 0x2F766F6C},
    {0x05054D84, 0xDA000002, 0x2F73746F},
    {0x05054D88, 0xE0430001, 0x72616765},
    {0x05054D8C, 0xE2100003, 0x5F6D6C63},
    {0x05054D90, 0x0A000006, 0x30312F75},
    {0x05054D94, 0xE4D30001, 0x73722F70},
    {0x05054D98, 0xE4D14001, 0x726F3276},
    {0x05054D9C, 0xE0500004, 0x7769692F},
    {0x05054DA0, 0x1A000001, 0x636F6465},
    {0x05054DA4, 0xE2522001, 0x2F633277},
    {0x05054DA8, 0x1AFFFFF9, 0x2E696D67},
    {0x05054DAC, 0xE8BD8070, 0x00000000},
};

// the wii vc row
Patch gVcPathPatches[] = {
    {0x05062450, 0x00050010, 0x00000000},
    {0x05062454, 0x10004001, 0x00000000},
    {0x05062458, 0x05062344, kMcpVcPathScratch},
};

// "/vol/storage_mlc01/usr/pro2vwii/code/c2wvc.img"
Patch gVcStringPatches[] = {
    {0x05052A98, 0xE24DD020, 0x2F766F6C},
    {0x05052A9C, 0xE1A06001, 0x2F73746F},
    {0x05052AA0, 0xE58D201C, 0x72616765},
    {0x05052AA4, 0xE59F5174, 0x5F6D6C63},
    {0x05052AA8, 0xE59F0174, 0x30312F75},
    {0x05052AAC, 0xE1A07004, 0x73722F70},
    {0x05052AB0, 0xE1A08004, 0x726F3276},
    {0x05052AB4, 0xE59F116C, 0x7769692F},
    {0x05052AB8, 0xE58D3018, 0x636F6465},
    {0x05052ABC, 0xE59F2168, 0x2F633277},
    {0x05052AC0, 0x0A00004B, 0x76632E69},
    {0x05052AC4, 0xEBFFFD8E, 0x6D670000},
};

// signature checks, off for the launch only
Patch gVerifyPatches[] = {
    {0x05054D6C, 0xE92D4070, 0xE3A00000},
    {0x05054D70, 0xE1A03000, 0xE12FFF1E},
    {0x05052A90, 0xE92D4FF0, 0xE3A00000},
    {0x05052A94, 0xE2504000, 0xE12FFF1E},
    {0x05014CAC, 0xB084B5F0, 0x20004770},
    {0x05052C44, 0xE92D4FF0, 0xE3A00000},
    {0x05052C48, 0xE3510000, 0xE12FFF1E},
    {0x0500A818, 0xF04EFCCA, 0x20002000},
    {0x040017E0, 0xEB004E3C, 0xE3A00000},
    {0x040019C4, 0xEB004DC3, 0xE3A00000},
    {0x04001BB0, 0xEB004D48, 0xE3A00000},
    {0x04001D40, 0xEB004CE4, 0xE3A00000},
};

// iosu/remotes.S, dead code in the last verify fn
constexpr uint32_t kMcpRemotes = 0x05052C4C;
Patch gRemoteCode[64];
// call that saves the remote list
Patch gRemoteHook[] = {
    {0x0503A020, 0x30B0F000, 0x30B0F018},
    {0x0503A024, 0xFDCFE003, 0xFE13E003},
};

bool gPatched = false;
// undo failed, no launch until a reboot
bool gUnknown = false;

template <size_t N>
bool CheckSet(const Patch (&patches)[N])
{
    for (const auto &patch : patches) {
        uint32_t value = 0;
        if (Mocha_IOSUKernelRead32(patch.address, &value) != MOCHA_RESULT_SUCCESS ||
            (value != patch.expected && value != patch.replacement)) {
            Log("iosu check %08x: %08x, wanted %08x\n",
                     patch.address, value, patch.expected);
            return false;
        }
    }
    return true;
}

template <size_t N>
bool ApplySet(Patch (&patches)[N])
{
    for (Patch &patch : patches) {
        if (!patch.address)
            break;
        uint32_t current = 0;
        if (Mocha_IOSUKernelRead32(patch.address, &current) != MOCHA_RESULT_SUCCESS) {
            Log("iosu read %08x failed\n", patch.address);
            return false;
        }
        if (current == patch.replacement) {
            patch.ours = false;
            Log("already patched %08x\n", patch.address);
            continue;
        }
        if (current != patch.expected) {
            Log("iosu changed %08x: %08x, wanted %08x\n",
                     patch.address, current, patch.expected);
            return false;
        }

        if (Mocha_IOSUKernelWrite32(patch.address, patch.replacement) != MOCHA_RESULT_SUCCESS) {
            Log("iosu write %08x failed\n", patch.address);
            return false;
        }

        patch.ours = true;
        uint32_t verify = 0;
        if (Mocha_IOSUKernelRead32(patch.address, &verify) != MOCHA_RESULT_SUCCESS ||
            verify != patch.replacement) {
            Log("iosu write %08x: %08x, wanted %08x\n",
                     patch.address, verify, patch.replacement);
            return false;
        }
    }
    return true;
}

template <size_t N>
bool RestoreSet(Patch (&patches)[N])
{
    bool restored = true;
    for (Patch &patch : patches) {
        if (!patch.ours)
            continue;
        uint32_t current = 0;
        if (Mocha_IOSUKernelRead32(patch.address, &current) != MOCHA_RESULT_SUCCESS) {
            Log("iosu undo read %08x failed\n", patch.address);
            restored = false;
            continue;
        }

        if (current == patch.expected)
            continue;
        // not ours anymore
        if (current != patch.replacement) {
            Log("not ours anymore %08x: %08x\n",
                     patch.address, current);
            restored = false;
            continue;
        }

        if (Mocha_IOSUKernelWrite32(patch.address, patch.expected) != MOCHA_RESULT_SUCCESS) {
            Log("iosu undo write %08x failed\n", patch.address);
            restored = false;
            continue;
        }

        uint32_t verify = 0;
        if (Mocha_IOSUKernelRead32(patch.address, &verify) != MOCHA_RESULT_SUCCESS ||
            verify != patch.expected) {
            Log("iosu undo %08x: still %08x\n",
                     patch.address, verify);
            restored = false;
            continue;
        }
        patch.ours = false;
    }
    return restored;
}

bool ReadRemoteCode()
{
    const uint32_t count = remotes_img_size / 4;
    if (count > sizeof(gRemoteCode) / sizeof(gRemoteCode[0]))
        return false;
    for (uint32_t i = 0; i < count; ++i) {
        Patch &patch = gRemoteCode[i];
        patch.address = kMcpRemotes + i * 4;
        std::memcpy(&patch.replacement, remotes_img + i * 4, 4);
        if (Mocha_IOSUKernelRead32(patch.address, &patch.expected) != MOCHA_RESULT_SUCCESS)
            return false;
    }
    return true;
}

bool RestoreAll()
{
    // reverse order
    const bool remotesRestored = RestoreSet(gRemoteHook) && RestoreSet(gRemoteCode);
    const bool vcRestored = RestoreSet(gVcPathPatches) &
                            RestoreSet(gVcStringPatches);
    const bool pathRestored = RestoreSet(gPathPatches);
    const bool stringRestored = RestoreSet(gStringPatches);
    const bool verifyRestored = RestoreSet(gVerifyPatches);
    return remotesRestored && vcRestored && pathRestored && stringRestored && verifyRestored;
}

bool EnsureDirectory(const char *path)
{
    if (mkdir(path, 0777) == 0)
        return true;

    struct stat info{};
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

bool FileMatches(const char *path, const Image &image)
{
    FILE *file = std::fopen(path, "rb");
    if (!file)
        return false;

    uint8_t buffer[0x400];
    size_t offset = 0;
    bool matches = true;
    while (offset < image.size) {
        size_t count = image.size - offset;
        if (count > sizeof(buffer))
            count = sizeof(buffer);
        if (std::fread(buffer, 1, count, file) != count ||
            std::memcmp(buffer, image.data + offset, count) != 0) {
            matches = false;
            break;
        }
        offset += count;
    }

    if (matches && std::fgetc(file) != EOF)
        matches = false;
    if (std::fclose(file) != 0)
        matches = false;
    return matches;
}

bool StageImage(const char *path, const Image &image)
{
    if (FileMatches(path, image))
        return true;

    if (!EnsureDirectory(kDir) || !EnsureDirectory(kCodeDir)) {
        Log("no c2w folders\n");
        return false;
    }

    std::remove(kTempPath);
    FILE *file = std::fopen(kTempPath, "wb");
    if (!file) {
        Log("can't open %s\n", kTempPath);
        return false;
    }

    const size_t written = std::fwrite(image.data, 1, image.size, file);
    bool writeOk = written == image.size && std::fflush(file) == 0;
    if (std::fclose(file) != 0)
        writeOk = false;

    if (!writeOk || !FileMatches(kTempPath, image)) {
        Log("c2w write failed, %u of %u bytes\n",
                 static_cast<unsigned>(written),
                 static_cast<unsigned>(image.size));
        std::remove(kTempPath);
        return false;
    }

    if (std::rename(kTempPath, path) != 0) {
        // fat rename doesn't replace
        std::remove(path);
        if (std::rename(kTempPath, path) != 0) {
            Log("c2w rename failed\n");
            std::remove(kTempPath);
            return false;
        }
    }

    if (!FileMatches(path, image)) {
        Log("c2w reads back wrong\n");
        std::remove(path);
        return false;
    }

    Log("staged %s, %u bytes\n", path, static_cast<unsigned>(image.size));
    return true;
}

bool Prepare()
{
    if (gUnknown) {
        Log("undo failed before, reboot first\n");
        return false;
    }
    if (Mocha_InitLibrary() != MOCHA_RESULT_SUCCESS) {
        Log("no mocha, stock vwii\n");
        return false;
    }

    bool staged = false;
    bool vc = false;
    if (Mocha_MountFS("p2mlc", nullptr, "/vol/storage_mlc01") == MOCHA_RESULT_SUCCESS) {
        staged = StageImage(kWiiPath, {c2w_wii_img, c2w_wii_img_size});
        vc = staged && StageImage(kVcPath, {c2w_vc_img, c2w_vc_img_size});
        Mocha_UnmountFS("p2mlc");
    } else {
        Log("mlc mount failed\n");
    }
    if (!staged) {
        Log("no c2w, stock vwii\n");
        Mocha_DeInitLibrary();
        return false;
    }

    if (!CheckSet(gPathPatches) || !CheckSet(gVerifyPatches) ||
        !CheckSet(gStringPatches) || !CheckSet(gRemoteHook) || !ReadRemoteCode()) {
        Log("unknown firmware, stock vwii\n");
        Mocha_DeInitLibrary();
        return false;
    }

    // wii mode works without vc
    if (vc && (!CheckSet(gVcPathPatches) || !CheckSet(gVcStringPatches)))
        vc = false;

    LogPadChip();
    StagePads();

    // verify first, the string lives in there
    bool ok = ApplySet(gVerifyPatches);
    if (ok)
        ok = ApplySet(gStringPatches);
    if (ok)
        ok = ApplySet(gPathPatches);
    if (ok)
        ok = ApplySet(gRemoteCode) && ApplySet(gRemoteHook);
    if (ok && vc)
        ok = ApplySet(gVcStringPatches) &&
             ApplySet(gVcPathPatches);

    if (!ok) {
        const bool rolledBack = RestoreAll();
        gPatched = !rolledBack;
        gUnknown = !rolledBack;
        if (rolledBack) {
            Log("patching failed, undone, stock vwii\n");
        } else {
            Log("patching and undo failed, reboot first\n");
        }
    } else {
        gPatched = true;
        Log("armed%s\n", vc ? ", vc too" : "");
    }

    Mocha_DeInitLibrary();
    return ok;
}

} // namespace

bool DisarmLaunch()
{
    if (!gPatched && !gUnknown)
        return true;
    if (Mocha_InitLibrary() != MOCHA_RESULT_SUCCESS) {
        gUnknown = true;
        Log("no mocha, can't undo\n");
        return false;
    }

    const bool restored = RestoreAll();
    Mocha_DeInitLibrary();
    if (restored) {
        gPatched = false;
        gUnknown = false;
        Log("patches undone\n");
    } else {
        gPatched = true;
        gUnknown = true;
        Log("undo failed, reboot first\n");
    }
    return restored;
}

bool ArmRemotes()
{
    if ((gUnknown || gPatched) && !DisarmLaunch())
        return false;
    if (Mocha_InitLibrary() != MOCHA_RESULT_SUCCESS)
        return false;

    bool ok = CheckSet(gVerifyPatches) && CheckSet(gRemoteHook) && ReadRemoteCode();
    if (ok) {
        ok = ApplySet(gVerifyPatches) && ApplySet(gRemoteCode) && ApplySet(gRemoteHook);
        gPatched = ok || !RestoreAll();
        gUnknown = !ok && gPatched;
    }
    Mocha_DeInitLibrary();
    if (!ok)
        Log("no fake remotes\n");
    return ok;
}

bool ArmLaunch(bool &armed)
{
    armed = false;
    if ((gUnknown || gPatched) && !DisarmLaunch()) {
        Log("not launching, old patches still in\n");
        return false;
    }
    armed = Prepare();
    if (gUnknown) {
        Log("not launching\n");
        return false;
    }
    return true;
}
