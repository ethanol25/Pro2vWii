#include "dialog_pad.h"
#include "launch.h"
#include "log.h"
#include "menu_screen.h"

#include <coreinit/debug.h>
#include <wups.h>
#include <wups/config/WUPSConfigItemBoolean.h>
#include <wups/config/WUPSConfigItemMultipleValues.h>

WUPS_PLUGIN_NAME("Pro2vWii");
WUPS_PLUGIN_DESCRIPTION("Bloopair controllers in Wii mode");
WUPS_PLUGIN_VERSION("v0.8.2");
WUPS_PLUGIN_AUTHOR("hyperway");
WUPS_PLUGIN_LICENSE("GPLv3");

WUPS_USE_WUT_DEVOPTAB();
WUPS_USE_STORAGE("pro2vwii");

namespace {

// 0 = off, 5 = on, old test steps
constexpr char kModeKey[] = "mode";
constexpr int32_t kModeOn = 5;
bool gEnabled = true;

void OnEnabledChanged(ConfigItemBoolean *, bool value)
{
    gEnabled = value;
    WUPSStorageAPI_StoreS32(nullptr, kModeKey, value ? kModeOn : 0);
}

void OnScreenChanged(ConfigItemMultipleValues *, uint32_t value)
{
    if (value >= SCREEN_COUNT)
        return;
    gScreen = static_cast<int32_t>(value);
    WUPSStorageAPI_StoreS32(nullptr, "screen", gScreen);
}

void OnFastHandChanged(ConfigItemBoolean *, bool value)
{
    SetFastHand(value);
    WUPSStorageAPI_StoreS32(nullptr, "fastHand", value);
}

WUPSConfigAPICallbackStatus MenuOpen(WUPSConfigCategoryHandle root)
{
    if (WUPSConfigItemBoolean_AddToCategoryEx(root, kModeKey, "Controllers in Wii mode", true, gEnabled,
                                              OnEnabledChanged, "On", "Off") != WUPSCONFIG_API_RESULT_SUCCESS)
        return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;

    ConfigItemMultipleValuesPair screens[SCREEN_COUNT] = {
        {SCREEN_ASK, "Ask"},
        {SCREEN_TV, "TV"},
        {SCREEN_GAMEPAD, "GamePad"},
        {SCREEN_BOTH, "Both"},
    };
    if (WUPSConfigItemMultipleValues_AddToCategory(root, "screen", "Wii Mode screen", SCREEN_ASK,
                                                   gScreen, screens, SCREEN_COUNT, OnScreenChanged) != WUPSCONFIG_API_RESULT_SUCCESS)
        return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;

    if (WUPSConfigItemBoolean_AddToCategoryEx(root, "fastHand", "Pro Controller speed", true, gFastHand,
                                              OnFastHandChanged, "Fast", "Normal") != WUPSCONFIG_API_RESULT_SUCCESS)
        return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;

    return WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS;
}

void MenuClosed()
{
    WUPSStorageAPI_SaveStorage(false);
}

} // namespace

INITIALIZE_PLUGIN()
{
    int32_t stored = kModeOn;
    if (WUPSStorageAPI_GetS32(nullptr, kModeKey, &stored) == WUPS_STORAGE_ERROR_SUCCESS)
        gEnabled = stored != 0;

    stored = SCREEN_ASK;
    if (WUPSStorageAPI_GetS32(nullptr, "screen", &stored) == WUPS_STORAGE_ERROR_SUCCESS &&
        stored >= 0 && stored < SCREEN_COUNT)
        gScreen = stored;

    stored = 1;
    if (WUPSStorageAPI_GetS32(nullptr, "fastHand", &stored) == WUPS_STORAGE_ERROR_SUCCESS)
        gFastHand = stored != 0;
    MenuScreenInit();

    WUPSConfigAPIOptionsV1 options = {.name = "Pro2vWii"};
    WUPSConfigAPI_Init(options, MenuOpen, MenuClosed);
    OSReport("Pro2vWii: plugin loaded, %s\n", gEnabled ? "on" : "off");
}

ON_APPLICATION_START()
{
    CopyVwiiLog();
    MenuScreenStart();
}

ON_APPLICATION_ENDS()
{
    LogStickMax();
    MenuScreenEnd();
}

ON_APPLICATION_REQUESTS_EXIT()
{
    DialogPadStop("menu closing");
}

// not in wut headers
extern "C" int32_t MCP_LaunchCompat(int32_t handle, void *confBuffer, uint32_t confBufferSize,
                                    void *imgsBuffer, uint32_t imgsBufferSize);

// takes the 132 byte launch info
extern "C" int32_t MCP_CompatExPrepareLaunch(int32_t handle, const void *info, void *buffer,
                                             uint32_t size);
extern "C" int32_t MCP_CompatExLaunch(int32_t handle, void *buffer, uint32_t size);

// on = our c2w, off = nintendo's
template <typename Launch>
static int32_t LaunchWii(const char *what, Launch launch)
{
    DialogPadStop("launching");
    Log("%s launch, %s\n", what, gEnabled ? "on" : "off");

    bool armed = false;
    if (gEnabled && !ArmLaunch(armed))
        return -1;
    const int32_t result = launch();
    Log("%s launch returned %d, armed %d\n", what, static_cast<int>(result), armed ? 1 : 0);

    // still in cafe, undo
    if (armed && result < 0)
        DisarmLaunch();
    return result;
}

// wii mode
DECL_FUNCTION(int32_t, MCP_LaunchCompat, int32_t handle, void *confBuffer, uint32_t confBufferSize,
              void *imgsBuffer, uint32_t imgsBufferSize)
{
    return LaunchWii("wii", [&] {
        return real_MCP_LaunchCompat(handle, confBuffer, confBufferSize, imgsBuffer, imgsBufferSize);
    });
}

WUPS_MUST_REPLACE(MCP_LaunchCompat, WUPS_LOADER_LIBRARY_COREINIT, MCP_LaunchCompat);

// wii vc, saves the remote list
DECL_FUNCTION(int32_t, MCP_CompatExPrepareLaunch, int32_t handle, const void *info, void *buffer,
              uint32_t size)
{
    const bool armed = gEnabled && ArmRemotes();
    const int32_t result = real_MCP_CompatExPrepareLaunch(handle, info, buffer, size);
    if (armed)
        DisarmLaunch();
    Log("vc prepare returned %d\n", static_cast<int>(result));
    return result;
}

WUPS_MUST_REPLACE(MCP_CompatExPrepareLaunch, WUPS_LOADER_LIBRARY_COREINIT,
                  MCP_CompatExPrepareLaunch);

DECL_FUNCTION(int32_t, MCP_CompatExLaunch, int32_t handle, void *buffer, uint32_t size)
{
    return LaunchWii("vc", [&] { return real_MCP_CompatExLaunch(handle, buffer, size); });
}

WUPS_MUST_REPLACE(MCP_CompatExLaunch, WUPS_LOADER_LIBRARY_COREINIT, MCP_CompatExLaunch);
