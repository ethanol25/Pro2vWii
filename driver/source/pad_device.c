#include "pad_device.h"
#include "bloopair_compat.h"
#include <string.h>

// layouts and setup order from bloopair

typedef struct {
    uint8_t offset;
    uint8_t mask;
    uint8_t to;
} Bit;

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define ANSWER_TICKS 50
#define MAX_TRIES    5
#define RUMBLE_GAP   2
// some stop on their own
#define RUMBLE_AGAIN 100
// about 70%, bloopair uses less
#define XBOX_RUMBLE  70
#define SONY_RUMBLE  180

#define A     BLOOPAIR_PRO_BUTTON_A
#define B     BLOOPAIR_PRO_BUTTON_B
#define X     BLOOPAIR_PRO_BUTTON_X
#define Y     BLOOPAIR_PRO_BUTTON_Y
#define L     BLOOPAIR_PRO_TRIGGER_L
#define R     BLOOPAIR_PRO_TRIGGER_R
#define ZL    BLOOPAIR_PRO_TRIGGER_ZL
#define ZR    BLOOPAIR_PRO_TRIGGER_ZR
#define UP    BLOOPAIR_PRO_BUTTON_UP
#define DOWN  BLOOPAIR_PRO_BUTTON_DOWN
#define LEFT  BLOOPAIR_PRO_BUTTON_LEFT
#define RIGHT BLOOPAIR_PRO_BUTTON_RIGHT
#define PLUS  BLOOPAIR_PRO_BUTTON_PLUS
#define MINUS BLOOPAIR_PRO_BUTTON_MINUS
#define HOME  BLOOPAIR_PRO_BUTTON_HOME
#define LS    BLOOPAIR_PRO_BUTTON_STICK_L
#define RS    BLOOPAIR_PRO_BUTTON_STICK_R
#define EXTRA BLOOPAIR_PRO_RESERVED

// from the first dpad byte
static const Bit s_sony[] = {
    {0, 0x10, Y}, {0, 0x20, B}, {0, 0x40, A}, {0, 0x80, X},
    {1, 0x01, L}, {1, 0x02, R}, {1, 0x04, ZL}, {1, 0x08, ZR},
    {1, 0x10, MINUS}, {1, 0x20, PLUS}, {1, 0x40, LS}, {1, 0x80, RS},
    {2, 0x01, HOME}, {2, 0x02, EXTRA},
};

static const Bit s_stadia[] = {
    {2, 0x80, RS}, {2, 0x40, MINUS}, {2, 0x20, PLUS}, {2, 0x10, HOME},
    {2, 0x08, ZR}, {2, 0x04, ZL}, {2, 0x01, EXTRA},
    {3, 0x40, B}, {3, 0x20, A}, {3, 0x10, Y}, {3, 0x08, X},
    {3, 0x04, L}, {3, 0x02, R}, {3, 0x01, LS},
};

static const Bit s_switch[] = {
    {3, 0x80, ZR}, {3, 0x40, R}, {3, 0x20, L}, {3, 0x10, R},
    {3, 0x08, A}, {3, 0x04, B}, {3, 0x02, X}, {3, 0x01, Y},
    {4, 0x20, EXTRA}, {4, 0x10, HOME}, {4, 0x08, LS}, {4, 0x04, RS},
    {4, 0x02, PLUS}, {4, 0x01, MINUS},
    {5, 0x80, ZL}, {5, 0x40, L}, {5, 0x20, L}, {5, 0x10, R},
    {5, 0x08, LEFT}, {5, 0x04, RIGHT}, {5, 0x02, UP}, {5, 0x01, DOWN},
};

// held sideways
static const Bit s_joycon_left[] = {
    {4, 0x01, MINUS}, {4, 0x20, HOME},
    {5, 0x01, A}, {5, 0x02, Y}, {5, 0x04, X}, {5, 0x08, B},
    {5, 0x10, R}, {5, 0x20, L},
};

static const Bit s_joycon_right[] = {
    {3, 0x01, X}, {3, 0x02, A}, {3, 0x04, Y}, {3, 0x08, B},
    {3, 0x10, R}, {3, 0x20, L}, {4, 0x02, PLUS}, {4, 0x10, HOME},
};

// c buttons go on the right stick
static const Bit s_n64[] = {
    {3, 0x04, B}, {3, 0x08, A}, {3, 0x40, R}, {4, 0x02, PLUS},
    {4, 0x08, ZR}, {4, 0x10, HOME}, {4, 0x20, EXTRA},
    {5, 0x01, DOWN}, {5, 0x02, UP}, {5, 0x04, RIGHT}, {5, 0x08, LEFT},
    {5, 0x40, L}, {5, 0x80, ZL},
};

static const Bit s_switch_basic[] = {
    {1, 0x80, ZR}, {1, 0x40, ZL}, {1, 0x20, R}, {1, 0x10, L},
    {1, 0x08, X}, {1, 0x04, Y}, {1, 0x02, A}, {1, 0x01, B},
    {2, 0x20, EXTRA}, {2, 0x10, HOME}, {2, 0x08, RS}, {2, 0x04, LS},
    {2, 0x02, PLUS}, {2, 0x01, MINUS},
};

static uint32_t map_bits(const uint8_t *report, const Bit *bits, unsigned count)
{
    uint32_t buttons = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (report[bits[i].offset] & bits[i].mask)
            buttons |= BTN(bits[i].to);
    }
    return buttons;
}

// 0 = up, clockwise
static uint32_t map_dpad(uint8_t value)
{
    uint32_t buttons = 0;
    if (value > 7)
        return 0;
    if (value == 7 || value <= 1)
        buttons |= BTN(UP);
    if (value >= 1 && value <= 3)
        buttons |= BTN(RIGHT);
    if (value >= 3 && value <= 5)
        buttons |= BTN(DOWN);
    if (value >= 5)
        buttons |= BTN(LEFT);
    return buttons;
}

static int16_t limit(int32_t value)
{
    return (int16_t)(value > 1140 ? 1140 : value < -1140 ? -1140 : value);
}

static int16_t axis8(uint8_t raw)
{
    return limit(((int32_t)raw - 128) * 2280 / 256);
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

// x right, y up
static void sticks8(BloopairReportBuffer *out, const uint8_t *p)
{
    out->left_stick_x = axis8(p[0]);
    out->left_stick_y = -axis8(p[1]);
    out->right_stick_x = axis8(p[2]);
    out->right_stick_y = -axis8(p[3]);
}

enum {
    JOYCON_LEFT = 1,
    JOYCON_RIGHT = 2,
    SWITCH_PRO = 3,
    TP_JOYCON_LEFT = 4,
    TP_JOYCON_RIGHT = 5,
    SWITCH_N64 = 12,
};

enum {
    SWITCH_ASK_MODEL,
    SWITCH_LEDS,
    SWITCH_USER_AXES,
    SWITCH_FACTORY_AXES,
    SWITCH_FULL_REPORTS,
    SWITCH_VIBRATION,
};

#define USER_AXES    0x8010u
#define FACTORY_AXES 0x603du

static void go(PadDevice *pad, uint8_t step)
{
    pad->step = step;
    pad->tries = 0;
    pad->wait = 0;
}

static bool is_left(const PadDevice *pad)
{
    return pad->model == JOYCON_LEFT || pad->model == TP_JOYCON_LEFT;
}

static bool is_right(const PadDevice *pad)
{
    return pad->model == JOYCON_RIGHT || pad->model == TP_JOYCON_RIGHT;
}

static int16_t calibrated(const PadAxis *axis, int32_t raw)
{
    int32_t range = raw > axis->center ? axis->max : axis->min;
    if (range <= 0)
        return 0;
    return limit((raw - axis->center) * 1140 / range);
}

static uint16_t axis_x(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] & 0x0f) << 8);
}

static uint16_t axis_y(const uint8_t *p)
{
    return (uint16_t)(p[1] >> 4 | p[2] << 4);
}

// 0xfff = not stored
static void set_axis(PadAxis *axis, uint16_t min, uint16_t center, uint16_t max)
{
    axis->center = center == 0xfff ? 2048 : center;
    axis->min = min == 0xfff || !min ? 1434 : min;
    axis->max = max == 0xfff || !max ? 1434 : max;
}

static void set_axes(PadDevice *pad, bool right, const uint8_t *p)
{
    // left: max center min, right: center min max
    const uint8_t *max = right ? p + 6 : p, *center = right ? p : p + 3;
    const uint8_t *min = right ? p + 3 : p + 6;
    PadAxis *axis = pad->axes + (right ? 2 : 0);
    set_axis(&axis[0], axis_x(min), axis_x(center), axis_x(max));
    set_axis(&axis[1], axis_y(min), axis_y(center), axis_y(max));
    pad->calibrated |= right ? 2 : 1;
}

static void switch_answer(PadDevice *pad, const uint8_t *report, size_t size)
{
    const uint8_t command = report[14];
    if (pad->step == PAD_STEP_DONE)
        return;
    if (!(report[13] & 0x80)) {
        // basic reports still work
        pad->step = PAD_STEP_DONE;
        return;
    }
    if (command == 0x02 && pad->step == SWITCH_ASK_MODEL && size >= 18) {
        pad->model = report[17];
        go(pad, SWITCH_LEDS);
    } else if (command == 0x30 && pad->step == SWITCH_LEDS) {
        const uint8_t m = pad->model;
        // others don't like it
        go(pad, m == JOYCON_LEFT || m == JOYCON_RIGHT || m == SWITCH_PRO || m == SWITCH_N64 ?
               SWITCH_USER_AXES : SWITCH_VIBRATION);
    } else if (command == 0x10 && size >= 20) {
        const uint16_t address = rd16(report + 15);
        const uint8_t *data = report + 20;
        if (address == USER_AXES && pad->step == SWITCH_USER_AXES && size >= 20 + 22) {
            if (rd16(data) == 0xa1b2)
                set_axes(pad, false, data + 2);
            if (rd16(data + 11) == 0xa1b2)
                set_axes(pad, true, data + 13);
            go(pad, pad->calibrated == 3 ? SWITCH_FULL_REPORTS : SWITCH_FACTORY_AXES);
        } else if (address == FACTORY_AXES && pad->step == SWITCH_FACTORY_AXES &&
                   size >= 20 + 18) {
            if (!(pad->calibrated & 1))
                set_axes(pad, false, data);
            if (!(pad->calibrated & 2))
                set_axes(pad, true, data + 9);
            go(pad, SWITCH_FULL_REPORTS);
        }
    } else if (command == 0x03 && pad->step == SWITCH_FULL_REPORTS)
        go(pad, SWITCH_VIBRATION);
    else if (command == 0x48)
        pad->step = PAD_STEP_DONE;
}

static bool switch_full(PadDevice *pad, const uint8_t *report, size_t size)
{
    BloopairReportBuffer *out = &pad->input;
    if (size < 12)
        return false;
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    if (!is_right(pad)) {
        lx = calibrated(&pad->axes[0], axis_x(report + 6));
        ly = calibrated(&pad->axes[1], axis_y(report + 6));
    }
    if (!is_left(pad) && pad->model != SWITCH_N64) {
        rx = calibrated(&pad->axes[2], axis_x(report + 9));
        ry = calibrated(&pad->axes[3], axis_y(report + 9));
    }
    memset(out, 0, sizeof(*out));
    if (is_left(pad) || is_right(pad)) {
        const bool left = is_left(pad);
        // quarter turn, stick = dpad
        const int16_t x = left ? -ly : ry, y = left ? lx : -rx;
        out->buttons = left ? map_bits(report, s_joycon_left, COUNT(s_joycon_left)) :
                              map_bits(report, s_joycon_right, COUNT(s_joycon_right));
        if (x > 570)
            out->buttons |= BTN(RIGHT);
        if (x < -570)
            out->buttons |= BTN(LEFT);
        if (y > 570)
            out->buttons |= BTN(UP);
        if (y < -570)
            out->buttons |= BTN(DOWN);
        return true;
    }
    out->left_stick_x = lx;
    out->left_stick_y = ly;
    if (pad->model == SWITCH_N64) {
        out->buttons = map_bits(report, s_n64, COUNT(s_n64));
        out->right_stick_x = (report[4] & 0x01 ? 1140 : 0) - (report[3] & 0x02 ? 1140 : 0);
        out->right_stick_y = (report[3] & 0x01 ? 1140 : 0) - (report[3] & 0x80 ? 1140 : 0);
        return true;
    }
    out->right_stick_x = rx;
    out->right_stick_y = ry;
    out->buttons = map_bits(report, s_switch, COUNT(s_switch));
    return true;
}

static int16_t basic_axis(const uint8_t *p)
{
    // the pads never reach the end
    return limit(((int32_t)rd16(p) - 0x8000) * 1140 / 26214);
}

static bool switch_input(PadDevice *pad, const uint8_t *report, size_t size)
{
    BloopairReportBuffer *out = &pad->input;
    if (report[0] == 0x21 && size >= 15) {
        const bool ready = pad->step == PAD_STEP_DONE && pad->calibrated;
        switch_answer(pad, report, size);
        return ready && switch_full(pad, report, size);
    }
    if (report[0] == 0x30)
        return switch_full(pad, report, size);
    if (report[0] != 0x3f || size < 12)
        return false;
    // sticks are garbage in the first one
    if (!pad->skipped) {
        pad->skipped = true;
        return false;
    }
    out->buttons = map_bits(report, s_switch_basic, COUNT(s_switch_basic)) |
        map_dpad(report[3] & 0x0f);
    out->left_stick_x = basic_axis(report + 4);
    out->left_stick_y = -basic_axis(report + 6);
    out->right_stick_x = basic_axis(report + 8);
    out->right_stick_y = -basic_axis(report + 10);
    return true;
}

enum {
    PRO_PLAIN_1,
    PRO_PLAIN_2,
    PRO_LEDS,
    PRO_REPORTS,
};

static int16_t pro_axis(const uint8_t *p)
{
    return limit((int32_t)(rd16(p) & 0x0fff) - 0x800);
}

static bool pro_input(PadDevice *pad, const uint8_t *report, size_t size)
{
    BloopairReportBuffer *out = &pad->input;
    if (report[0] == 0x20) {
        // quiet until it gets a mode again
        if (pad->step == PAD_STEP_DONE)
            go(pad, PRO_PLAIN_1);
        return false;
    }
    if (report[0] == 0x22 && size >= 5) {
        // the others get none
        if (pad->step < PRO_LEDS && pad->wait && report[3] == 0x16)
            go(pad, pad->step + 1);
        return false;
    }
    if (report[0] != 0x3d || size < 12 || pad->step < PRO_REPORTS)
        return false;
    const uint8_t *p = report + 1;
    out->left_stick_x = pro_axis(p);
    out->right_stick_x = pro_axis(p + 2);
    out->left_stick_y = pro_axis(p + 4);
    out->right_stick_y = pro_axis(p + 6);
    // low active, same order as ours
    out->buttons = (uint16_t)~(p[8] << 8 | p[9]) & 0xfeffu;
    out->buttons |= (uint32_t)(~p[10] & 3) << 16;
    return true;
}

bool pad_device_input(PadDevice *pad, const uint8_t *report, size_t size)
{
    BloopairReportBuffer *out = &pad->input;
    if (!size)
        return false;
    switch (pad->type) {
    case PAD_XBOX_SERIES:
        return bloopair_compat_decode_xbox_series(report, size, out);
    case PAD_XBOX_ONE:
        if (!bloopair_compat_decode_xbox_series(report, size, out))
            return false;
        // view sits on the share bit there
        if (out->buttons & BTN(EXTRA))
            out->buttons = (out->buttons & ~BTN(EXTRA)) | BTN(MINUS);
        return true;
    case PAD_DUALSHOCK4:
    case PAD_DUALSENSE: {
        unsigned sticks = 1, buttons = 5;
        if (report[0] == 0x11 && pad->type == PAD_DUALSHOCK4) {
            sticks = 3;
            buttons = 7;
        } else if (report[0] == 0x31 && pad->type == PAD_DUALSENSE) {
            sticks = 2;
            buttons = 9;
        } else if (report[0] != 0x01)
            return false;
        if (size < buttons + 3)
            return false;
        sticks8(out, report + sticks);
        out->buttons = map_bits(report + buttons, s_sony, COUNT(s_sony)) |
            map_dpad(report[buttons] & 0x0f);
        return true;
    }
    case PAD_SWITCH:
        return switch_input(pad, report, size);
    case PAD_STADIA:
        if (report[0] != 0x03 || size < 8)
            return false;
        sticks8(out, report + 4);
        out->buttons = map_bits(report, s_stadia, COUNT(s_stadia)) | map_dpad(report[1] & 0x0f);
        return true;
    case PAD_WIIU_PRO:
        return pro_input(pad, report, size);
    default:
        return false;
    }
}

void pad_device_init(PadDevice *pad, uint8_t type, uint8_t player)
{
    memset(pad, 0, sizeof(*pad));
    pad->type = type;
    pad->player = player & 3;
    if (type != PAD_DUALSHOCK4 && type != PAD_DUALSENSE && type != PAD_SWITCH &&
        type != PAD_WIIU_PRO)
        pad->step = PAD_STEP_DONE;
    for (int i = 0; i < 4; ++i)
        set_axis(&pad->axes[i], 0xfff, 0xfff, 0xfff);
}

static uint32_t crc32(uint32_t crc, const uint8_t *p, size_t size)
{
    while (size--) {
        crc ^= *p++;
        for (int i = 0; i < 8; ++i)
            crc = crc >> 1 ^ (crc & 1 ? 0xedb88320u : 0);
    }
    return crc;
}

// lamp color + full reports
static size_t sony_output(PadDevice *pad, uint8_t *report)
{
    static const uint8_t colors[4][3] = {
        {0x00, 0x00, 0x40}, {0x40, 0x00, 0x00}, {0x00, 0x40, 0x00}, {0x20, 0x00, 0x20}
    };
    static const uint8_t leds[4] = {0x01, 0x02, 0x08, 0x10};
    static const uint8_t seed = 0xa2;
    if (pad->type == PAD_DUALSHOCK4) {
        report[0] = 0x11;
        report[1] = 0xca;
        report[3] = 0x03;
        report[6] = report[7] = pad->rumble ? SONY_RUMBLE : 0;
        memcpy(report + 8, colors[pad->player], 3);
    } else {
        report[0] = 0x31;
        report[1] = (uint8_t)(pad->counter << 4);
        report[2] = 0x10;
        report[3] = 0x03;
        report[4] = 0x14;
        report[5] = report[6] = pad->rumble ? SONY_RUMBLE : 0;
        report[41] = 0x04;
        report[44] = 0x02;
        report[46] = leds[pad->player];
        memcpy(report + 47, colors[pad->player], 3);
    }
    uint32_t crc = ~crc32(crc32(0xffffffffu, &seed, 1), report, 74);
    for (int i = 0; i < 4; ++i)
        report[74 + i] = (uint8_t)(crc >> (8 * i));
    return 78;
}

void pad_xbox_rumble(uint8_t out[8], bool on)
{
    // main motors, 2.5 s, repeated
    static const uint8_t report[8] = {0x03, 0, 0, XBOX_RUMBLE, XBOX_RUMBLE, 0xff, 0, 0xeb};
    memcpy(out, report, 8);
    if (!on)
        out[3] = out[4] = 0;
}

static size_t switch_output(PadDevice *pad, uint8_t *report)
{
    size_t size = 11;
    report[0] = 0x01;
    report[1] = pad->counter & 0x0f;
    switch (pad->step) {
    case SWITCH_ASK_MODEL:
        report[10] = 0x02;
        break;
    case SWITCH_LEDS:
        report[10] = 0x30;
        // the right one counts from the other side
        report[11] = is_right(pad) ? 8 >> pad->player : 1 << pad->player;
        size = 12;
        break;
    case SWITCH_USER_AXES:
    case SWITCH_FACTORY_AXES: {
        const bool user = pad->step == SWITCH_USER_AXES;
        const uint16_t address = user ? USER_AXES : FACTORY_AXES;
        report[10] = 0x10;
        report[11] = (uint8_t)address;
        report[12] = (uint8_t)(address >> 8);
        report[15] = user ? 22 : 18;
        size = 16;
        break;
    }
    case SWITCH_VIBRATION:
        report[10] = 0x48;
        report[11] = 1;
        size = 12;
        break;
    case PAD_STEP_DONE: {
        static const uint8_t motor[2][4] = {{0x00, 0x01, 0x40, 0x40}, {0x74, 0xc8, 0x3d, 0x72}};
        report[0] = 0x10;
        memcpy(report + 2, motor[pad->rumble], 4);
        memcpy(report + 6, motor[pad->rumble], 4);
        size = 10;
        break;
    }
    default:
        report[10] = 0x03;
        report[11] = 0x30;
        size = 12;
        break;
    }
    return size;
}

static size_t pro_output(PadDevice *pad, uint8_t *report)
{
    switch (pad->step) {
    case PRO_PLAIN_1:
    case PRO_PLAIN_2: {
        // turns the scrambling off
        const bool first = pad->step == PRO_PLAIN_1;
        report[0] = 0x16;
        report[1] = 0x04 | pad->rumble;
        report[2] = 0xa4;
        report[4] = first ? 0xf0 : 0xfb;
        report[5] = 1;
        report[6] = first ? 0x55 : 0x00;
        return 22;
    }
    case PRO_LEDS:
    case PAD_STEP_DONE:
        report[0] = 0x11;
        report[1] = 0x10 << pad->player | pad->rumble;
        return 2;
    default:
        report[0] = 0x12;
        report[1] = 0x04 | pad->rumble;
        report[2] = 0x3d;
        return 3;
    }
}

size_t pad_device_output(PadDevice *pad, uint8_t report[PAD_OUTPUT_MAX])
{
    if (pad->step == PAD_STEP_DONE) {
        if (pad->rumble_age < RUMBLE_AGAIN)
            pad->rumble_age++;
        if (pad->rumble_age < (pad->rumble != pad->rumbling ? RUMBLE_GAP : RUMBLE_AGAIN) ||
            (!pad->rumble && !pad->rumbling))
            return 0;
    } else if (pad->wait) {
        if (--pad->wait)
            return 0;
        if (++pad->tries >= MAX_TRIES) {
            // goes on without the answer
            if (pad->type == PAD_SWITCH)
                go(pad, pad->step == SWITCH_VIBRATION || pad->step < SWITCH_USER_AXES ?
                       PAD_STEP_DONE : pad->step + 1);
            else
                go(pad, pad->step + 1);
            if (pad->step == PAD_STEP_DONE)
                return 0;
        }
    }
    memset(report, 0, PAD_OUTPUT_MAX);
    if (pad->type == PAD_SWITCH)
        return switch_output(pad, report);
    if (pad->type == PAD_WIIU_PRO)
        return pro_output(pad, report);
    if (pad->type == PAD_XBOX_ONE) {
        report[0] = 0x03;
        pad_xbox_rumble(report + 1, pad->rumble);
        return 9;
    }
    return sony_output(pad, report);
}

void pad_device_sent(PadDevice *pad)
{
    pad->counter++;
    // every report except switch setup
    if (pad->step == PAD_STEP_DONE || pad->type != PAD_SWITCH) {
        pad->rumbling = pad->rumble;
        pad->rumble_age = 0;
    }
    if (pad->step == PAD_STEP_DONE)
        return;
    // nobody answers these
    if (pad->type == PAD_DUALSHOCK4 || pad->type == PAD_DUALSENSE ||
        (pad->type == PAD_WIIU_PRO && pad->step == PRO_REPORTS))
        pad->step = PAD_STEP_DONE;
    else if (pad->type == PAD_WIIU_PRO && pad->step == PRO_LEDS)
        go(pad, PRO_REPORTS);
    else
        pad->wait = ANSWER_TICKS;
}
