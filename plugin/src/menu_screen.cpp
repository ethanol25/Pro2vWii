#include "menu_screen.h"
#include "dialog_pad.h"
#include "log.h"

#include <coreinit/memorymap.h>
#include <coreinit/title.h>
#include <function_patcher/function_patching.h>
#include <padscore/wpad.h>
#include <vpad/input.h>

// "select a display option", us menu (men.rpx 0005001010040100)
// replaces the menu's own question
int32_t gScreen = SCREEN_ASK;
bool gKnowsScreen = false;
bool gFastHand = true;

namespace {

constexpr uint64_t kMenuUs = 0x0005001010040100ull;

// men.rpx addresses, shifted at runtime
uint32_t gShift = 0;
bool gFound = false;
int gTries = 0;
constexpr int kMaxTries = 300;

// right after the menu's only KPADReadEx call
constexpr uint32_t kReadReturn = 0x024300e4;
constexpr uint32_t kReadReturnWord = 0x907d0f00;

constexpr uint32_t kNoTvMode = 0x0222020c;   // int ()
constexpr uint32_t kSetScreen = 0x0224cf24;  // bool (self, int *type)
constexpr uint32_t kLeave = 0x0224cfa4;      // void (self, int *reason), 1 = cancel
constexpr uint32_t kLaunch = 0x0224d110;     // void (self)
constexpr uint32_t kCheckTv = 0x0224d184;    // void (self), launches when the tv is fine
constexpr uint32_t kAsk = 0x0224d208;        // void (self)
// per frame, screen + popups
constexpr uint32_t kSelect = 0x022166c4;
constexpr uint32_t kGamePadOnly = 0x02216a70;
constexpr uint32_t kHdmiError = 0x02216bd4;
constexpr uint32_t kHaiError = 0x02216e00;
constexpr uint32_t kRetry = 0x02217074;

// pro hand: position += stick * half screen height * speed
struct HandSpeed {
    uint32_t high;      // lis rN, speed@ha
    uint32_t low;       // lfs f0, speed@l(rN)
    uint32_t move;      // fmuls with it
    uint32_t moveWord;
};
// general, home screen
constexpr HandSpeed kHands[] = {
    {0x02039adc, 0x02039aec, 0x02039afc, 0xed8a0032},
    {0x022008b8, 0x022008c0, 0x022008f0, 0xed0c0032},
};
constexpr float kHandStock = 1.0f / 30.0f;
// same speed as dialog_pad.cpp
constexpr float kHandSpeed = 1.6f * 16.0f / 9.0f / 60.0f;

float *gHandValues[2] = {};

struct Guard {
    uint32_t address;
    uint32_t word;
};

constexpr Guard kGuards[] = {
    {kNoTvMode, 0x7c0802a6},      {kNoTvMode + 4, 0x9421fff0},  {kNoTvMode + 0x18, 0x2c0c0000},
    {kSetScreen, 0x7c0802a6},     {kSetScreen + 0xc, 0x7c9f2378}, {kSetScreen + 0x18, 0x801f0000},
    {kLeave, 0x7c0802a6},         {kLeave + 0xc, 0x7c7e1b78},
    {kLaunch, 0x7c0802a6},        {kLaunch + 0x14, 0x801f002c}, {kLaunch + 0x18, 0x2c000002},
    {kCheckTv, 0x7c0802a6},       {kCheckTv + 0x18, 0x4bfffe69}, {kCheckTv + 0x1c, 0x2c030000},
    {kAsk, 0x7c0802a6},           {kAsk + 4, 0x9421ffe8},       {kAsk + 0x14, 0x4bfd2ff1},
    {kAsk + 0x18, 0x2c030000},    {kAsk + 0x1c, 0x40820028},
    {kSelect, 0x7c0802a6},        {kSelect + 0x4, 0x9421ffe8},  {kSelect + 0x14, 0x801f0018},
    {kGamePadOnly, 0x7c0802a6},   {kGamePadOnly + 0x4, 0x9421ffd8}, {kGamePadOnly + 0x18, 0x801f0018},
    {kHdmiError, 0x7c0802a6},     {kHdmiError + 0x4, 0x9421ffe8}, {kHdmiError + 0x14, 0x819f0018},
    {kHaiError, 0x7c0802a6},      {kHaiError + 0x4, 0x9421ffe8},  {kHaiError + 0x14, 0x819f0018},
    {kRetry, 0x7c0802a6},         {kRetry + 0x4, 0x9421fff0},   {kRetry + 0x14, 0x819f0018},
};

bool gPatcher = false;
PatchedFunctionHandle gHandles[6] = {};
int gHandleCount = 0;

uint32_t At(uint32_t address)
{
    return address + gShift;
}

// 0 = not mapped
uint32_t Word(uint32_t address)
{
    return OSEffectiveToPhysical(address) ? *reinterpret_cast<const uint32_t *>(address) : 0;
}

bool MatchesAt(uint32_t shift)
{
    for (const Guard &g : kGuards) {
        const uint32_t word = Word(g.address + shift);
        if (word != g.word) {
            Log("menu shift %x: %08x has %08x, wanted %08x\n", static_cast<unsigned>(shift),
                static_cast<unsigned>(g.address), static_cast<unsigned>(word),
                static_cast<unsigned>(g.word));
            return false;
        }
    }
    return true;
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
        const uint32_t high = Word(At(hand.high));
        const uint32_t low = Word(At(hand.low));
        const bool known = (high & 0xfc1f0000) == 0x3c000000 && (low & 0xffe00000) == 0xc0000000 &&
                           ((high >> 21) & 31) == ((low >> 16) & 31) &&
                           Word(At(hand.move)) == hand.moveWord;
        if (!known) {
            Log("menu hand code differs, %08x %08x\n", static_cast<unsigned>(high),
                static_cast<unsigned>(low));
            continue;
        }
        const uint32_t address = (high << 16) + static_cast<int16_t>(low);
        auto speed = reinterpret_cast<float *>(address);
        if ((address & 3) || !OSEffectiveToPhysical(address)) {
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
    if (gScreen <= SCREEN_ASK || gScreen >= SCREEN_COUNT || self[0x30] != 0 || WantsToChoose() ||
        reinterpret_cast<int (*)()>(At(kNoTvMode))() != 0) {
        real_MenuAsksForScreen(self);
        return;
    }

    int32_t type = gScreen;
    if (!reinterpret_cast<int (*)(uint8_t *, int32_t *)>(At(kSetScreen))(self, &type)) {
        Log("menu refused screen %d\n", static_cast<int>(gScreen));
        int32_t reason = 1;
        reinterpret_cast<void (*)(uint8_t *, int32_t *)>(At(kLeave))(self, &reason);
        return;
    }
    Log("screen skipped, type %d\n", static_cast<int>(gScreen));
    reinterpret_cast<void (*)(uint8_t *)>(At(gScreen == SCREEN_BOTH ? kLaunch : kCheckTv))(self);
}

#define SCREEN_FRAME(name)              \
    DECL_FUNCTION(void, name, void *screen) \
    {                                   \
        DialogPadSeen();                \
        real_##name(screen);            \
    }

SCREEN_FRAME(SelectFrame)
SCREEN_FRAME(GamePadOnlyFrame)
SCREEN_FRAME(HdmiErrorFrame)
SCREEN_FRAME(HaiErrorFrame)
SCREEN_FRAME(RetryFrame)

#define MENU_PATCH(name, address)                                                      \
    REPLACE_FUNCTION_VIA_ADDRESS_FOR_PROCESS(name, OSEffectiveToPhysical(At(address)),    \
                                             At(address), FP_TARGET_PROCESS_WII_U_MENU)

void HookScreen()
{
    function_replacement_data_t patches[] = {
        MENU_PATCH(MenuAsksForScreen, kAsk),
        MENU_PATCH(SelectFrame, kSelect),
        MENU_PATCH(GamePadOnlyFrame, kGamePadOnly),
        MENU_PATCH(HdmiErrorFrame, kHdmiError),
        MENU_PATCH(HaiErrorFrame, kHaiError),
        MENU_PATCH(RetryFrame, kRetry),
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
    gKnowsScreen = true;
    Log("wii mode screen hooked, shift %x\n", static_cast<unsigned>(gShift));
}

} // namespace

void MenuScreenInit()
{
    gPatcher = FunctionPatcher_InitLibrary() == FUNCTION_PATCHER_RESULT_SUCCESS;
    if (!gPatcher)
        Log("no function patcher\n");
}

void SetFastHand(bool fast)
{
    gFastHand = fast;
    if (OSGetTitleID() != kMenuUs)
        return;
    for (float *value : gHandValues) {
        if (value)
            *value = HandValue();
    }
}

void MenuScreenStart()
{
    for (float *&value : gHandValues)
        value = nullptr;
    gFound = false;
    gTries = 0;
}

// looks for the menu in KPADReadEx's callers
void MenuScreenFind(const void *frame)
{
    if (gFound || gTries >= kMaxTries || !gPatcher || gHandleCount || OSGetTitleID() != kMenuUs)
        return;
    ++gTries;

    uint32_t callers[8] = {};
    auto sp = reinterpret_cast<const uint32_t *>(frame);
    for (uint32_t &caller : callers) {
        sp = reinterpret_cast<const uint32_t *>(sp[0]);
        if (!sp || !OSEffectiveToPhysical(reinterpret_cast<uint32_t>(sp)))
            break;
        caller = sp[1];
        if ((caller & 3) || Word(caller) != kReadReturnWord)
            continue;
        gFound = true;
        gShift = caller - kReadReturn;
        SpeedUpHands();
        if (MatchesAt(gShift))
            HookScreen();
        return;
    }
    if (gTries == kMaxTries) {
        Log("menu code not found, callers");
        for (uint32_t caller : callers)
            Log(" %08x", static_cast<unsigned>(caller));
        Log("\n");
    }
}

void MenuScreenEnd()
{
    gKnowsScreen = false;
    while (gHandleCount > 0)
        FunctionPatcher_RemoveFunctionPatch(gHandles[--gHandleCount]);
}
