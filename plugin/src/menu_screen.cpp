#include "menu_screen.h"
#include "dialog_pad.h"
#include "log.h"
#include "menu_find.h"

#include <coreinit/memorymap.h>
#include <coreinit/time.h>
#include <coreinit/title.h>
#include <function_patcher/function_patching.h>
#include <padscore/wpad.h>
#include <vpad/input.h>

// "select a display option"
// replaces the menu's own question
int32_t gScreen = SCREEN_ASK;
bool gFastHand = true;

namespace {

// jpn, usa, eur
constexpr uint64_t kMenus[] = {0x0005001010040000ull, 0x0005001010040100ull, 0x0005001010040200ull};

bool gSearched = false;
int gTries = 0;
constexpr int kMaxTries = 300;
uint32_t gPlaces[MENU_PLACES] = {};

// both sides of the caller, the code is 6.5 mb
constexpr uint32_t kSearch = 0x700000;
constexpr uint32_t kPage = 0x1000;
constexpr uint32_t kCodeStart = 0x02000000;
constexpr uint32_t kCodeEnd = 0x10000000;

// pro hand: position += stick * half screen height * speed
struct HandSpeed {
    MenuPlace place;    // lis rN, speed@ha
    uint32_t low;       // lfs f0, speed@l(rN)
};
// general, home screen
constexpr HandSpeed kHands[] = {
    {MENU_HAND, 0x10},
    {MENU_HAND_HOME, 0x08},
};
constexpr float kHandStock = 1.0f / 30.0f;
// same speed as dialog_pad.cpp
constexpr float kHandSpeed = 1.6f * 16.0f / 9.0f / 60.0f;

float *gHandValues[2] = {};

bool gPatcher = false;
PatchedFunctionHandle gHandles[5] = {};
int gHandleCount = 0;

bool Mapped(uint32_t address)
{
    return OSEffectiveToPhysical(address) != 0;
}

template <typename Function>
Function *Menu(MenuPlace place)
{
    return reinterpret_cast<Function *>(gPlaces[place]);
}

float HandValue()
{
    return gFastHand ? kHandSpeed : kHandStock;
}

// only this code reads the constants
void SpeedUpHands()
{
    int found = 0;
    for (const HandSpeed &hand : kHands) {
        const uint32_t at = gPlaces[hand.place];
        if (!at)
            continue;
        const uint32_t high = *reinterpret_cast<const uint32_t *>(at);
        const uint32_t low = *reinterpret_cast<const uint32_t *>(at + hand.low);
        const uint32_t address = (high << 16) + static_cast<int16_t>(low);
        auto speed = reinterpret_cast<float *>(address);
        if ((address & 3) || !Mapped(address)) {
            Log("menu hand speed not at %08x\n", static_cast<unsigned>(address));
            continue;
        }
        const float was = *speed;
        if (was > kHandStock * 0.5f && was < kHandStock * 1.01f) {
            *speed = HandValue();
            gHandValues[found++] = speed;
        }
        Log("menu hand at %08x: %d -> %d\n", static_cast<unsigned>(address),
            static_cast<int>(was * 10000.0f), static_cast<int>(*speed * 10000.0f));
    }
}

// zl still opens the screen
bool WantsToChoose()
{
    VPADStatus drc = {};
    VPADReadError error = VPAD_READ_UNINITIALIZED;
    if (VPADRead(VPAD_CHAN_0, &drc, 1, &error) > 0 && error == VPAD_READ_SUCCESS &&
        (drc.hold & VPAD_BUTTON_ZL))
        return true;
    return HeldProButtons() & WPAD_PRO_TRIGGER_ZL;
}

DECL_FUNCTION(void, MenuAsksForScreen, uint8_t *self)
{
    // 0x30 = wii vc title
    const int vc = self[0x30];
    if (gScreen <= SCREEN_ASK || gScreen >= SCREEN_COUNT || WantsToChoose() ||
        Menu<int()>(MENU_NO_TV_MODE)() != 0) {
        Log("menu asks for the screen, vc %d\n", vc);
        real_MenuAsksForScreen(self);
        return;
    }

    int32_t type = gScreen;
    if (!Menu<int(uint8_t *, int32_t *)>(MENU_SET_SCREEN)(self, &type)) {
        Log("menu refused screen %d\n", static_cast<int>(gScreen));
        int32_t reason = 1;
        Menu<void(uint8_t *, int32_t *)>(MENU_LEAVE)(self, &reason);
        return;
    }
    Log("screen skipped, type %d, vc %d\n", static_cast<int>(gScreen), vc);
    Menu<void(uint8_t *)>(gScreen == SCREEN_BOTH ? MENU_LAUNCH : MENU_CHECK_TV)(self);
}

#define SCREEN_FRAME(name)              \
    DECL_FUNCTION(void, name, void *screen) \
    {                                   \
        DialogPadSeen();                \
        real_##name(screen);            \
    }

// "supports the gamepad" question works with pros on its own
SCREEN_FRAME(SelectFrame)
SCREEN_FRAME(GamePadOnlyFrame)
SCREEN_FRAME(HdmiErrorFrame)
SCREEN_FRAME(HaiErrorFrame)

#define MENU_PATCH(name, place)                                                                \
    REPLACE_FUNCTION_VIA_ADDRESS_FOR_PROCESS(name, OSEffectiveToPhysical(gPlaces[place]),     \
                                             gPlaces[place], FP_TARGET_PROCESS_WII_U_MENU)

void HookScreen()
{
    function_replacement_data_t patches[] = {
        MENU_PATCH(MenuAsksForScreen, MENU_ASK),
        MENU_PATCH(SelectFrame, MENU_SELECT),
        MENU_PATCH(GamePadOnlyFrame, MENU_GAMEPAD_ONLY),
        MENU_PATCH(HdmiErrorFrame, MENU_HDMI_ERROR),
        MENU_PATCH(HaiErrorFrame, MENU_HAI_ERROR),
    };
    for (auto &patch : patches) {
        bool active = false;
        const FunctionPatcherStatus status =
            FunctionPatcher_AddFunctionPatch(&patch, &gHandles[gHandleCount], &active);
        if (status != FUNCTION_PATCHER_RESULT_SUCCESS || !active) {
            Log("menu patch %d: %s, active %d\n", gHandleCount, FunctionPatcher_GetStatusStr(status),
                active ? 1 : 0);
            if (status == FUNCTION_PATCHER_RESULT_SUCCESS)
                ++gHandleCount;
            // all or none
            MenuScreenEnd();
            return;
        }
        ++gHandleCount;
    }
    Log("wii mode screen hooked\n");
}

void Search(uint32_t caller)
{
    uint32_t start = caller & ~(kPage - 1), end = start + kPage;
    while (start - kPage >= kCodeStart && caller - start < kSearch && Mapped(start - kPage))
        start -= kPage;
    while (end < kCodeEnd && end - caller < kSearch && Mapped(end))
        end += kPage;

    int32_t found[MENU_PLACES];
    const OSTime began = OSGetTime();
    FindMenuPlaces(reinterpret_cast<const uint32_t *>(start), (end - start) / 4, found);
    bool all = true;
    for (int i = 0; i < MENU_PLACES; ++i) {
        gPlaces[i] = found[i] < 0 ? 0 : start + found[i] * 4;
        if (found[i] < 0) {
            Log("menu place %d: %s\n", i, found[i] == -1 ? "not found" : "found twice");
            all = all && i >= MENU_HAND;
        }
    }
    Log("menu %08x: searched %08x-%08x in %d ms, screen %s\n", static_cast<unsigned>(OSGetTitleID()),
        static_cast<unsigned>(start), static_cast<unsigned>(end),
        static_cast<int>(OSTicksToMilliseconds(OSGetTime() - began)), all ? "known" : "unknown");
    SpeedUpHands();
    if (all)
        HookScreen();
}

} // namespace

bool InWiiUMenu()
{
    for (uint64_t menu : kMenus) {
        if (OSGetTitleID() == menu)
            return true;
    }
    return false;
}

void MenuScreenInit()
{
    gPatcher = FunctionPatcher_InitLibrary() == FUNCTION_PATCHER_RESULT_SUCCESS;
    if (!gPatcher)
        Log("no function patcher\n");
}

void SetFastHand(bool fast)
{
    gFastHand = fast;
    for (float *value : gHandValues) {
        if (value)
            *value = HandValue();
    }
}

void MenuScreenStart()
{
    for (float *&value : gHandValues)
        value = nullptr;
    gSearched = false;
    gTries = 0;
}

// KPADReadEx's caller is in the menu's code
void MenuScreenFind(const void *frame)
{
    if (gSearched || gTries >= kMaxTries || !gPatcher || gHandleCount || !InWiiUMenu())
        return;
    ++gTries;

    auto sp = reinterpret_cast<const uint32_t *>(frame);
    for (int i = 0; i < 8; ++i) {
        sp = reinterpret_cast<const uint32_t *>(sp[0]);
        if (!sp || !Mapped(reinterpret_cast<uint32_t>(sp)))
            break;
        const uint32_t caller = sp[1];
        if (caller >= kCodeStart && caller < kCodeEnd && !(caller & 3) && Mapped(caller)) {
            gSearched = true;
            Search(caller);
            return;
        }
    }
    if (gTries == kMaxTries)
        Log("menu code not found\n");
}

void MenuScreenEnd()
{
    while (gHandleCount > 0)
        FunctionPatcher_RemoveFunctionPatch(gHandles[--gHandleCount]);
}
