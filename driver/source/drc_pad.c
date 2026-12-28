#include "drc_pad.h"

#include "files.h"
#include "pro2_log.h"
#include "vwii_virtual.h"

#include <string.h>

// ticks are 10 ms
#define LOST_TICKS   300
#define RESEND_TICKS 50

static volatile uint8_t s_state[DRC_STATE_SIZE];
static volatile uint8_t s_fresh;
static uint16_t s_lost;
static uint16_t s_resend;
static bool s_joined;
static BloopairReportBuffer s_last;

static int16_t Stick(uint8_t raw)
{
    // nintendo's range, full at 85 of 128
    int32_t value = ((int32_t)raw - 128) * 1140 / 85;
    if (value > 1140)
        value = 1140;
    if (value < -1140)
        value = -1140;
    return (int16_t)value;
}

bool drc_pad_decode(const uint8_t state[DRC_STATE_SIZE], BloopairReportBuffer *out)
{
    // bits of byte 2 and 3, low to high
    static const uint8_t pro[16] = {
        BLOOPAIR_PRO_BUTTON_DOWN, BLOOPAIR_PRO_BUTTON_UP,
        BLOOPAIR_PRO_BUTTON_RIGHT, BLOOPAIR_PRO_BUTTON_LEFT,
        BLOOPAIR_PRO_BUTTON_Y, BLOOPAIR_PRO_BUTTON_X,
        BLOOPAIR_PRO_BUTTON_B, BLOOPAIR_PRO_BUTTON_A,
        0xff, BLOOPAIR_PRO_BUTTON_HOME,
        BLOOPAIR_PRO_BUTTON_MINUS, BLOOPAIR_PRO_BUTTON_PLUS,
        BLOOPAIR_PRO_TRIGGER_R, BLOOPAIR_PRO_TRIGGER_L,
        BLOOPAIR_PRO_TRIGGER_ZR, BLOOPAIR_PRO_TRIGGER_ZL,
    };
    memset(out, 0, sizeof(*out));
    // no gamepad
    if (state[8] & 0x10)
        return false;
    const uint32_t bits = state[2] | (uint32_t)state[3] << 8;
    for (int i = 0; i < 16; ++i) {
        if ((bits >> i & 1) && pro[i] != 0xff)
            out->buttons |= BTN(pro[i]);
    }
    out->left_stick_x = Stick(state[4]);
    out->left_stick_y = Stick(state[5]);
    out->right_stick_x = Stick(state[6]);
    out->right_stick_y = Stick(state[7]);
    return true;
}

void drc_pad_sample(int result, const uint8_t state[DRC_STATE_SIZE])
{
    if (result != 0)
        return;
    for (int i = 0; i < DRC_STATE_SIZE; ++i)
        s_state[i] = state[i];
    s_fresh = 1;
}

void drc_pad_tick(void)
{
    static bool logged;
    uint8_t state[DRC_STATE_SIZE];
    BloopairReportBuffer now;
    bool valid = false;

    if (s_fresh) {
        s_fresh = 0;
        for (int i = 0; i < DRC_STATE_SIZE; ++i)
            state[i] = s_state[i];
        valid = drc_pad_decode(state, &now);
        if (!logged) {
            logged = true;
            p2log("gamepad ");
            p2log_bytes(state, DRC_STATE_SIZE);
            p2log("\n");
        }
    }
    if (!valid) {
        if (s_joined && ++s_lost >= LOST_TICKS) {
            p2log("gamepad gone\n");
            s_joined = false;
            vwii_virtual_disconnect(VWII_VIRTUAL_GAMEPAD);
        }
        return;
    }
    s_lost = 0;
    if (!s_joined) {
        // joins on first use
        if (!now.buttons)
            return;
        p2log("gamepad joins\n");
        // needs a registered remote
        files_load_pairings();
        s_joined = true;
        s_resend = 0;
    }
    if (s_resend && --s_resend && memcmp(&now, &s_last, sizeof(now)) == 0)
        return;
    s_resend = RESEND_TICKS;
    s_last = now;
    vwii_virtual_set_input(VWII_VIRTUAL_GAMEPAD, &now);
}
