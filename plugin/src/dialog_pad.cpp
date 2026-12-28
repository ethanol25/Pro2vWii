#include "dialog_pad.h"
#include "log.h"
#include "menu_screen.h"

#include <coreinit/time.h>
#include <padscore/kpad.h>
#include <padscore/wpad.h>
#include <wups.h>

#include <cstring>
#include <initializer_list>

// "select a display option" ignores pros
// pro pad = pointing wii remote, left stick or d-pad moves the hand
namespace {

struct Pad {
    int32_t probe;
    int32_t probeType;
    int32_t format;
    uint8_t type;
    int8_t error;
    uint32_t good;
    uint32_t seen;
    uint32_t sent;
    uint32_t blocked;
    float x;
    float y;
    OSTime moveTime;
    uint32_t core;
    uint32_t last;
    uint32_t moved;
    uint32_t raw;
};

bool gArmed = false;
bool gFirstSent = false;
OSTime gOpened = 0;
OSTime gSeen = 0;
OSTime gInput = 0;
bool gBack = false;

// every button change
struct Change {
    uint32_t ms;
    uint32_t buttons;
    int16_t x;
    int16_t y;
    uint8_t chan;
};
Change gChanges[32];
uint32_t gChangeCount = 0;

uint32_t Elapsed()
{
    return static_cast<uint32_t>(OSTicksToMilliseconds(OSGetTime() - gOpened));
}
Pad gPads[4];

constexpr int kStick = 400;

// raw stick, full is about 1140
constexpr int kDead = 150;
constexpr float kFull = 1100.0f;
// 1 = half a screen per second
constexpr float kSpeed = 1.6f;
constexpr float kTall = 16.0f / 9.0f;
// 1/30 of half the height per frame
constexpr float kSpeedStock = 60.0f / 30.0f / kTall;
constexpr float kEdge = 0.98f;

struct Map {
    uint32_t pro;
    uint32_t core;
};

constexpr Map kCoreMap[] = {
    {WPAD_PRO_BUTTON_A, WPAD_BUTTON_A},         {WPAD_PRO_BUTTON_B, WPAD_BUTTON_B},
    {WPAD_PRO_BUTTON_PLUS, WPAD_BUTTON_PLUS},   {WPAD_PRO_BUTTON_MINUS, WPAD_BUTTON_MINUS},
};

float Axis(int raw)
{
    if (raw > -kDead && raw < kDead)
        return 0.0f;
    const float value = (raw > 0 ? raw - kDead : raw + kDead) / (kFull - kDead);
    return value > 1.0f ? 1.0f : value < -1.0f ? -1.0f : value;
}

float Clamp(float value)
{
    return value > kEdge ? kEdge : value < -kEdge ? -kEdge : value;
}

// pointer y goes down
void MoveHand(Pad &pad, float x, float y)
{
    const OSTime now = OSGetTime();
    int64_t us = pad.moveTime ? OSTicksToMicroseconds(now - pad.moveTime) : 0;
    pad.moveTime = now;
    if (us > 50000)
        us = 50000;
    const float step = (gFastHand ? kSpeed : kSpeedStock) * static_cast<float>(us) / 1000000.0f;
    pad.x = Clamp(pad.x + x * step);
    pad.y = Clamp(pad.y - y * step * kTall);
}

struct Stick {
    float x;
    float y;
};

bool ReadPro(int chan, uint32_t &buttons, Stick *stick = nullptr)
{
    Pad &pad = gPads[chan];
    // bigger than any status format
    alignas(8) uint8_t raw[128] = {};
    raw[0x28] = 253;
    raw[0x29] = static_cast<uint8_t>(-1);
    WPADRead(static_cast<WPADChan>(chan), reinterpret_cast<WPADStatus *>(raw));
    pad.type = raw[0x28];
    pad.error = static_cast<int8_t>(raw[0x29]);
    if (pad.type != WPAD_EXT_PRO_CONTROLLER || pad.error != 0)
        return false;

    WPADStatusProController pro;
    std::memcpy(&pro, raw, sizeof(pro));
    buttons = pro.buttons & 0xffff;
    if (stick) {
        stick->x = Axis(pro.leftStick.x);
        stick->y = Axis(pro.leftStick.y);
        // d-pad at half speed
        if (buttons & WPAD_PRO_BUTTON_LEFT) stick->x = -0.5f;
        if (buttons & WPAD_PRO_BUTTON_RIGHT) stick->x = 0.5f;
        if (buttons & WPAD_PRO_BUTTON_UP) stick->y = 0.5f;
        if (buttons & WPAD_PRO_BUTTON_DOWN) stick->y = -0.5f;
    }
    if (pro.leftStick.x < -kStick) buttons |= WPAD_PRO_BUTTON_LEFT;
    if (pro.leftStick.x > kStick) buttons |= WPAD_PRO_BUTTON_RIGHT;
    if (pro.leftStick.y > kStick) buttons |= WPAD_PRO_BUTTON_UP;
    if (pro.leftStick.y < -kStick) buttons |= WPAD_PRO_BUTTON_DOWN;
    // no wobble = old sample
    const uint32_t sample = pro.buttons ^ static_cast<uint32_t>(pro.leftStick.x * 31 + pro.leftStick.y) ^
                            (static_cast<uint32_t>(pro.rightStick.x * 31 + pro.rightStick.y) << 16);
    if (sample != pad.raw)
        ++pad.moved;
    pad.raw = sample;
    if (buttons != pad.last || !pad.good) {
        if (gChangeCount < 32)
            gChanges[gChangeCount] = {Elapsed(), buttons, static_cast<int16_t>(pro.leftStick.x),
                                      static_cast<int16_t>(pro.leftStick.y), static_cast<uint8_t>(chan)};
        ++gChangeCount;
    }
    pad.last = buttons;
    ++pad.good;
    pad.seen |= buttons;
    return true;
}

void Report(const char *why)
{
    Log("dialog pad: %s, %u ms\n", why, static_cast<unsigned>(Elapsed()));
    for (int chan = 0; chan < 4; ++chan) {
        const Pad &p = gPads[chan];
        if (p.probe == -1 && p.type == 253)
            continue;
        Log("  pad %d: probe %d type %d, raw type %u err %d fmt %d, good %u, moved %u, seen %05x, sent %u, "
            "hand %d %d\n",
            chan, static_cast<int>(p.probe), static_cast<int>(p.probeType), p.type, p.error,
            static_cast<int>(p.format), static_cast<unsigned>(p.good), static_cast<unsigned>(p.moved),
            static_cast<unsigned>(p.seen), static_cast<unsigned>(p.sent),
            static_cast<int>(p.x * 100), static_cast<int>(p.y * 100));
    }
}

void Probe()
{
    for (int chan = 0; chan < 4; ++chan) {
        WPADExtensionType type = static_cast<WPADExtensionType>(253);
        gPads[chan].probe = WPADProbe(static_cast<WPADChan>(chan), &type);
        gPads[chan].probeType = type;
        gPads[chan].format = WPADGetDataFormat(static_cast<WPADChan>(chan));
    }
}

void Arm()
{
    std::memset(gPads, 0, sizeof(gPads));
    gFirstSent = false;
    gChangeCount = 0;
    gOpened = gInput = OSGetTime();
    gBack = false;
    for (int chan = 0; chan < 4; ++chan) {
        // skip the press that opened it
        uint32_t buttons = 0;
        if (ReadPro(chan, buttons))
            gPads[chan].blocked = buttons;
    }
    Probe();
    Report("dialog open");
    gArmed = true;
}

void SetEdges(uint32_t now, uint32_t &last, uint32_t &hold, uint32_t &trigger, uint32_t &release)
{
    hold = now;
    trigger = now & ~last;
    release = last & ~now;
    last = now;
}

} // namespace

void DialogPadStop(const char *why)
{
    if (!gArmed)
        return;
    gArmed = false;
    Probe();
    Report(why);
    for (uint32_t i = 0; i < gChangeCount && i < 32; ++i) {
        const Change &c = gChanges[i];
        Log("  %u ms pad %u: %05x stick %d %d\n", static_cast<unsigned>(c.ms), c.chan,
            static_cast<unsigned>(c.buttons), c.x, c.y);
    }
    if (gChangeCount > 32)
        Log("  %u changes in all\n", static_cast<unsigned>(gChangeCount));
}

void DialogPadSeen()
{
    gSeen = OSGetTime();
    if (!gArmed)
        Arm();
}

uint32_t HeldProButtons()
{
    uint32_t held = 0;
    for (int chan = 0; chan < 4; ++chan) {
        uint32_t buttons = 0;
        if (ReadPro(chan, buttons))
            held |= buttons;
    }
    return held;
}

extern "C" int32_t CMPTAcctSetDrcCtrlEnabled(int32_t enable);

// 0 when the wii mode dialog opens
DECL_FUNCTION(int32_t, CMPTAcctSetDrcCtrlEnabled, int32_t enable)
{
    const int32_t result = real_CMPTAcctSetDrcCtrlEnabled(enable);
    if (enable != 0 && !gKnowsScreen)
        DialogPadStop("gamepad back on");
    // known menu tells us itself
    if (enable == 0 && !gArmed && !gKnowsScreen)
        Arm();
    return result;
}

namespace {

// furthest pro stick in the menu, 1/100
int gStickMax = 0;

void WatchStick(const KPADStatus &s)
{
    if (s.extensionType != WPAD_EXT_PRO_CONTROLLER || s.error != KPAD_ERROR_OK)
        return;
    const float x = s.pro.leftStick.x, y = s.pro.leftStick.y;
    for (float v : {x, -x, y, -y}) {
        if (v < 100.0f && v * 100.0f > gStickMax)
            gStickMax = static_cast<int>(v * 100.0f);
    }
}

} // namespace

void LogStickMax()
{
    if (gStickMax)
        Log("menu stick max %d\n", gStickMax);
    gStickMax = 0;
}

DECL_FUNCTION(uint32_t, KPADReadEx, KPADChan chan, KPADStatus *data, uint32_t size, KPADError *error)
{
    MenuScreenFind(__builtin_frame_address(0));
    uint32_t count = real_KPADReadEx(chan, data, size, error);
    if (gArmed && gKnowsScreen && OSTicksToMilliseconds(OSGetTime() - gSeen) > 250)
        DialogPadStop("closed");
    if (!gArmed && data && size && count && count <= size)
        WatchStick(data[0]);
    if (!gArmed || !data || size == 0 || chan < 0 || chan > 3)
        return count;

    uint32_t buttons = 0;
    Stick stick = {};
    if (!ReadPro(chan, buttons, &stick))
        return count;

    Pad &pad = gPads[chan];
    pad.blocked &= buttons;
    buttons &= ~pad.blocked;
    MoveHand(pad, stick.x, stick.y);

    if (buttons || stick.x != 0.0f || stick.y != 0.0f)
        gInput = OSGetTime();
    // no close event
    if (!gKnowsScreen) {
        const bool b = (buttons & WPAD_PRO_BUTTON_B) != 0;
        if ((gBack && !b) || OSTicksToMilliseconds(OSGetTime() - gInput) > 30000) {
            DialogPadStop("let go");
            return count;
        }
        gBack = b;
    }

    if (count == 0 || count > size)
        count = 1;
    if (error)
        *error = KPAD_ERROR_OK;

    for (uint32_t i = 0; i < count; ++i) {
        KPADStatus &s = data[i];
        std::memset(&s, 0, sizeof(s));
        s.acc.y = -1.0f;
        s.accMagnitude = 1.0f;
        s.pos.x = pad.x;
        s.pos.y = pad.y;
        s.angle.x = 1.0f;
        s.down.x = 1.0f;
        s.dist = 1.5f;
        s.extensionType = WPAD_EXT_CORE;
        s.error = KPAD_ERROR_OK;
        s.posValid = 2;
        s.format = WPAD_FMT_CORE_ACC_DPD;
    }

    uint32_t core = 0;
    for (const Map &m : kCoreMap) {
        if (buttons & m.pro)
            core |= m.core;
    }
    SetEdges(core, pad.core, data[0].hold, data[0].trigger, data[0].release);
    for (uint32_t i = 1; i < count; ++i)
        data[i].hold = data[0].hold;
    if (data[0].trigger) {
        ++pad.sent;
        if (!gFirstSent) {
            gFirstSent = true;
            Probe();
            Report("first press");
        }
    }
    return count;
}

DECL_FUNCTION(int32_t, WPADProbe, WPADChan chan, WPADExtensionType *type)
{
    const int32_t result = real_WPADProbe(chan, type);
    // core = no stick data
    if (gArmed && result == 0 && type && *type == WPAD_EXT_PRO_CONTROLLER)
        *type = WPAD_EXT_CLASSIC;
    return result;
}

WUPS_MUST_REPLACE_FOR_PROCESS(WPADProbe, WUPS_LOADER_LIBRARY_PADSCORE, WPADProbe,
                              WUPS_FP_TARGET_PROCESS_WII_U_MENU);
WUPS_MUST_REPLACE_FOR_PROCESS(CMPTAcctSetDrcCtrlEnabled, WUPS_LOADER_LIBRARY_NN_CMPT,
                              CMPTAcctSetDrcCtrlEnabled, WUPS_FP_TARGET_PROCESS_WII_U_MENU);
WUPS_MUST_REPLACE_FOR_PROCESS(KPADReadEx, WUPS_LOADER_LIBRARY_PADSCORE, KPADReadEx,
                              WUPS_FP_TARGET_PROCESS_WII_U_MENU);
