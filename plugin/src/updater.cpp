#include "updater.h"
#include "log.h"
#include "release.h"

#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <curl/curl.h>
#include <mocha/mocha.h>
#include <notifications/notifications.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <malloc.h>
#include <strings.h>

bool gCheckUpdates = true;

namespace {

constexpr char kLatest[] = "https://api.github.com/repos/siahisaforker/Pro2vWii/releases/latest";
constexpr size_t kAnswerMax = 128 * 1024;
constexpr size_t kStack = 128 * 1024;
// wifi can come up after the menu
constexpr int kTries = 12;
constexpr int kTryWait = 50;

const char *gVersion = "";
bool gNotify = false;

alignas(16) OSThread gThread;
void *gStack = nullptr;
bool gRunning = false;
std::atomic<bool> gCancel{false};

// thread writes these, then sets the flag
Release gRelease;
std::atomic<bool> gChecked{false};
std::atomic<bool> gFound{false};
std::atomic<bool> gInstalled{false};
// survives an app switch
std::atomic<bool> gWanted{false};

void Say(const char *text, bool error = false)
{
    Log("%s\n", text);
    if (!gNotify)
        return;
    if (error)
        NotificationModule_AddErrorNotificationEx(text, 10.0f, 0.5f, {255, 255, 255, 255}, {237, 28, 36, 255},
                                                  nullptr, nullptr, true);
    else
        NotificationModule_AddInfoNotificationEx(text, 10.0f, {255, 255, 255, 255}, {100, 100, 100, 255},
                                                 nullptr, nullptr, true);
}

struct Download {
    std::string data;
    size_t max;
};

size_t OnData(char *data, size_t size, size_t count, void *context)
{
    auto &out = *static_cast<Download *>(context);
    if (gCancel || out.data.size() + size * count > out.max)
        return 0;
    out.data.append(data, size * count);
    return size * count;
}

int OnProgress(void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    return gCancel;
}

bool Get(const char *url, Download &out, long &status)
{
    status = 0;
    CURL *curl = curl_easy_init();
    if (!curl)
        return false;
    char agent[48];
    std::snprintf(agent, sizeof(agent), "Pro2vWii/%s", gVersion);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, agent);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    // under 1 kb/s for 15 s
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 15L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, OnData);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, OnProgress);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    const CURLcode result = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    if (result != CURLE_OK)
        Log("download failed, curl %d, http %ld\n", static_cast<int>(result), status);
    return result == CURLE_OK;
}

void Check()
{
    Download answer{{}, kAnswerMax};
    long status;
    for (int i = 1; !Get(kLatest, answer, status); ++i) {
        // github said no
        if (status || i == kTries)
            return;
        answer.data.clear();
        for (int wait = 0; wait < kTryWait; ++wait) {
            if (gCancel)
                return;
            OSSleepTicks(OSMillisecondsToTicks(100));
        }
    }
    Release release;
    if (!ParseRelease(answer.data, release)) {
        Log("release not understood\n");
        return;
    }
    gChecked = true;
    Log("newest is %s, this is %s\n", release.version.c_str(), gVersion);
    if (!IsNewer(release.version.c_str(), gVersion))
        return;
    gRelease = release;
    gFound = true;
    char text[128];
    std::snprintf(text, sizeof(text), "Pro2vWii %s is out. You can update in its plugin settings.",
                  release.version.c_str());
    Say(text);
}

// whatever the user named it
bool FindPlugin(std::string &path)
{
    char environment[256];
    if (Mocha_InitLibrary() != MOCHA_RESULT_SUCCESS)
        return false;
    const auto result = Mocha_GetEnvironmentPath(environment, sizeof(environment));
    Mocha_DeInitLibrary();
    if (result != MOCHA_RESULT_SUCCESS) {
        Log("no environment path, %d\n", static_cast<int>(result));
        return false;
    }
    // "fs:/vol/external01/wiiu/environments/aroma"
    const char *start = std::strncmp(environment, "fs:", 3) == 0 ? environment + 3 : environment;
    const std::string folder = std::string(start) + "/plugins";
    DIR *dir = opendir(folder.c_str());
    if (!dir) {
        Log("can't open %s\n", folder.c_str());
        return false;
    }
    int found = 0;
    while (const dirent *entry = readdir(dir)) {
        const size_t length = std::strlen(entry->d_name);
        if (length > 4 && strncasecmp(entry->d_name, "pro2vwii", 8) == 0 &&
            strcasecmp(entry->d_name + length - 4, ".wps") == 0) {
            path = folder + "/" + entry->d_name;
            ++found;
        }
    }
    closedir(dir);
    if (found != 1)
        Log("%d pro2vwii files in %s\n", found, folder.c_str());
    return found == 1;
}

bool SameOnSd(const std::string &path, const std::string &data)
{
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;
    static char part[16 * 1024];
    size_t at = 0, n;
    bool same = true;
    while (same && (n = std::fread(part, 1, sizeof(part), file)) > 0) {
        same = at + n <= data.size() && std::memcmp(part, data.data() + at, n) == 0;
        at += n;
    }
    std::fclose(file);
    return same && at == data.size();
}

// new file has to be complete first
bool Swap(const std::string &path, const std::string &data)
{
    const std::string fresh = path + ".new", old = path + ".old";
    FILE *file = std::fopen(fresh.c_str(), "wb");
    if (!file)
        return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), file) == data.size();
    ok = std::fclose(file) == 0 && ok;
    if (!ok || !SameOnSd(fresh, data)) {
        std::remove(fresh.c_str());
        return false;
    }
    std::remove(old.c_str());
    if (std::rename(path.c_str(), old.c_str()) != 0) {
        std::remove(fresh.c_str());
        return false;
    }
    if (std::rename(fresh.c_str(), path.c_str()) != 0) {
        std::rename(old.c_str(), path.c_str());
        std::remove(fresh.c_str());
        return false;
    }
    std::remove(old.c_str());
    return true;
}

void Install()
{
    std::string path;
    if (!FindPlugin(path)) {
        gWanted = false;
        Say("Pro2vWii couldn't find its own file, please update by hand.", true);
        return;
    }
    char text[128];
    std::snprintf(text, sizeof(text), "Downloading Pro2vWii %s...", gRelease.version.c_str());
    Say(text);

    Download file{{}, gRelease.size};
    file.data.reserve(gRelease.size);
    long status;
    const bool got = Get(gRelease.url.c_str(), file, status);
    // again in the next app
    if (gCancel)
        return;
    gWanted = false;
    if (!got || file.data.size() != gRelease.size ||
        Sha256(reinterpret_cast<const uint8_t *>(file.data.data()), file.data.size()) != gRelease.sha256) {
        Say("The Pro2vWii download failed, nothing was changed.", true);
        return;
    }
    if (!Swap(path, file.data)) {
        Say("Pro2vWii couldn't be updated, nothing was changed.", true);
        return;
    }
    gInstalled = true;
    std::snprintf(text, sizeof(text), "Pro2vWii %s is installed. Restart your Wii U to use it.",
                  gRelease.version.c_str());
    Say(text);
}

int ThreadMain(int, const char **)
{
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        Log("no curl module\n");
        if (gWanted.exchange(false))
            Say("Pro2vWii can't download, please update Aroma.", true);
        return 0;
    }
    if (gWanted)
        Install();
    else
        Check();
    curl_global_cleanup();
    return 0;
}

void Run()
{
    UpdaterStop();
    gStack = memalign(16, kStack);
    if (!gStack)
        return;
    gCancel = false;
    // behind everything the menu does
    if (!OSCreateThread(&gThread, ThreadMain, 0, nullptr, static_cast<uint8_t *>(gStack) + kStack, kStack, 20,
                        OS_THREAD_ATTRIB_AFFINITY_ANY)) {
        std::free(gStack);
        gStack = nullptr;
        return;
    }
    OSSetThreadName(&gThread, "Pro2vWii updater");
    gRunning = true;
    OSResumeThread(&gThread);
}

} // namespace

void UpdaterInit(const char *version)
{
    gVersion = version;
    gNotify = NotificationModule_InitLibrary() == NOTIFICATION_MODULE_RESULT_SUCCESS;
}

void UpdaterStart(bool inMenu)
{
    if (gWanted || (inMenu && gCheckUpdates && !gChecked))
        Run();
}

void UpdaterCancel()
{
    gCancel = true;
}

void UpdaterStop()
{
    if (!gRunning)
        return;
    gCancel = true;
    OSJoinThread(&gThread, nullptr);
    std::free(gStack);
    gStack = nullptr;
    gRunning = false;
}

const char *UpdaterNewVersion()
{
    return gFound ? gRelease.version.c_str() : nullptr;
}

bool UpdaterInstalled()
{
    return gInstalled;
}

void UpdaterInstall()
{
    if (!gFound || gInstalled || gWanted.exchange(true))
        return;
    Run();
}
