#include "log.h"

#include <coreinit/debug.h>
#include <mocha/mocha.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <sys/stat.h>

namespace {

constexpr char kLogPath[] = "/vol/external01/wiiu/pro2vwii.log";
constexpr long kLogMax = 64 * 1024;

} // namespace

// reopened for every line
void Log(const char *fmt, ...)
{
    char line[256];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);

    OSReport("Pro2vWii: %s", line);

    struct stat info{};
    const char *how = (stat(kLogPath, &info) == 0 && info.st_size > kLogMax) ? "w" : "a";
    FILE *file = std::fopen(kLogPath, how);
    if (!file)
        return;
    std::fputs(line, file);
    std::fclose(file);
}

void CopyVwiiLog()
{
    static bool done = false;
    if (done)
        return;
    done = true;

    if (Mocha_InitLibrary() != MOCHA_RESULT_SUCCESS)
        return;
    const auto mounted = Mocha_MountFS("p2cmpt", nullptr, "/vol/storage_slccmpt01");
    if (mounted == MOCHA_RESULT_SUCCESS) {
        FILE *in = std::fopen("p2cmpt:/shared2/pro2vwii.log", "rb");
        if (!in)
            Log("no vwii log, errno %d\n", errno);
        if (in) {
            size_t total = 0;
            FILE *out = std::fopen("/vol/external01/wiiu/pro2vwii-vwii.log", "wb");
            if (out) {
                char buffer[512];
                size_t n;
                while ((n = std::fread(buffer, 1, sizeof(buffer), in)) > 0)
                    total += std::fwrite(buffer, 1, n, out);
                std::fclose(out);
            }
            std::fclose(in);
            Log("vwii log copied, %u bytes\n", static_cast<unsigned>(total));
        }
        Mocha_UnmountFS("p2cmpt");
    } else {
        Log("vwii nand mount failed %d\n", static_cast<int>(mounted));
    }
    Mocha_DeInitLibrary();
}
