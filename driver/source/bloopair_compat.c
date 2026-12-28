#include "bloopair_compat.h"

static uint8_t analog8(int16_t value)
{
    int32_t scaled = 128 + ((int32_t)value * 128) / 1140;
    if (scaled < 0)
        return 0;
    if (scaled > 255)
        return 255;
    return (uint8_t)scaled;
}

void bloopair_compat_map_classic(const BloopairReportBuffer *input,
                                uint16_t *buttons, uint8_t axes[4])
{
    *buttons = (uint16_t)(input->buttons & 0xFEFFu);
    axes[0] = analog8(input->left_stick_x);
    axes[1] = analog8(input->left_stick_y);
    axes[2] = analog8(input->right_stick_x);
    axes[3] = analog8(input->right_stick_y);
}

void bloopair_compat_remap(const BloopairReportBuffer *input,
                           const uint32_t map[BLOOPAIR_XBOX_BUTTONS],
                           BloopairReportBuffer *output)
{
    // bloopair's XBOX_ order
    static const uint8_t decoded[BLOOPAIR_XBOX_BUTTONS] = {
        BLOOPAIR_PRO_BUTTON_UP, BLOOPAIR_PRO_BUTTON_DOWN,
        BLOOPAIR_PRO_BUTTON_LEFT, BLOOPAIR_PRO_BUTTON_RIGHT,
        BLOOPAIR_PRO_TRIGGER_R, BLOOPAIR_PRO_TRIGGER_L,
        BLOOPAIR_PRO_BUTTON_X, BLOOPAIR_PRO_BUTTON_Y,
        BLOOPAIR_PRO_BUTTON_A, BLOOPAIR_PRO_BUTTON_B,
        BLOOPAIR_PRO_BUTTON_STICK_R, BLOOPAIR_PRO_BUTTON_STICK_L,
        BLOOPAIR_PRO_BUTTON_HOME, BLOOPAIR_PRO_BUTTON_PLUS,
        BLOOPAIR_PRO_BUTTON_MINUS, BLOOPAIR_PRO_TRIGGER_ZR,
        BLOOPAIR_PRO_TRIGGER_ZL, BLOOPAIR_PRO_RESERVED,
    };
    uint32_t buttons = 0;
    for (int i = 0; i < BLOOPAIR_XBOX_BUTTONS; ++i) {
        if (input->buttons & BTN(decoded[i]))
            buttons |= map[i];
    }
    *output = *input;
    output->buttons = buttons;
}

static uint16_t read_le16(const uint8_t *data)
{
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

static int16_t xbox_axis(uint16_t raw)
{
    return (int16_t)(((int32_t)raw - 32768) * 2280 / 65536);
}

bool bloopair_compat_decode_xbox_series(const uint8_t *packet,
                                       size_t packet_size,
                                       BloopairReportBuffer *output)
{
    if (!packet || !output || !packet_size)
        return false;

    if (packet[0] == 0x02) {
        if (packet_size < 2)
            return false;
        if (packet[1] & 0x01)
            output->buttons |= BTN(BLOOPAIR_PRO_BUTTON_HOME);
        else
            output->buttons &= ~BTN(BLOOPAIR_PRO_BUTTON_HOME);
        return true;
    }

    if (packet[0] != 0x01 || packet_size < 16)
        return false;

    const uint8_t face = packet[14];
    const uint8_t system = packet[15];
    const uint8_t dpad = packet[13] & 0x0f;
    uint32_t buttons = output->buttons & BTN(BLOOPAIR_PRO_BUTTON_HOME);

    output->left_stick_x = xbox_axis(read_le16(packet + 1));
    output->left_stick_y = (int16_t)-xbox_axis(read_le16(packet + 3));
    output->right_stick_x = xbox_axis(read_le16(packet + 5));
    output->right_stick_y = (int16_t)-xbox_axis(read_le16(packet + 7));

    if (packet_size >= 17) {
        if (face & 0x01) buttons |= BTN(BLOOPAIR_PRO_BUTTON_B);
        if (face & 0x02) buttons |= BTN(BLOOPAIR_PRO_BUTTON_A);
        if (face & 0x08) buttons |= BTN(BLOOPAIR_PRO_BUTTON_Y);
        if (face & 0x10) buttons |= BTN(BLOOPAIR_PRO_BUTTON_X);
        if (face & 0x40) buttons |= BTN(BLOOPAIR_PRO_TRIGGER_L);
        if (face & 0x80) buttons |= BTN(BLOOPAIR_PRO_TRIGGER_R);
        if (system & 0x04) buttons |= BTN(BLOOPAIR_PRO_BUTTON_MINUS);
        if (system & 0x08) buttons |= BTN(BLOOPAIR_PRO_BUTTON_PLUS);
        if (system & 0x10)
            buttons |= BTN(BLOOPAIR_PRO_BUTTON_HOME);
        else
            buttons &= ~BTN(BLOOPAIR_PRO_BUTTON_HOME);
        if (system & 0x20) buttons |= BTN(BLOOPAIR_PRO_BUTTON_STICK_L);
        if (system & 0x40) buttons |= BTN(BLOOPAIR_PRO_BUTTON_STICK_R);
        if (packet[16] & 0x01) buttons |= BTN(BLOOPAIR_PRO_RESERVED); // share
    } else {
        if (face & 0x01) buttons |= BTN(BLOOPAIR_PRO_BUTTON_B);
        if (face & 0x02) buttons |= BTN(BLOOPAIR_PRO_BUTTON_A);
        if (face & 0x04) buttons |= BTN(BLOOPAIR_PRO_BUTTON_Y);
        if (face & 0x08) buttons |= BTN(BLOOPAIR_PRO_BUTTON_X);
        if (face & 0x10) buttons |= BTN(BLOOPAIR_PRO_TRIGGER_L);
        if (face & 0x20) buttons |= BTN(BLOOPAIR_PRO_TRIGGER_R);
        if (face & 0x40) buttons |= BTN(BLOOPAIR_PRO_BUTTON_MINUS);
        if (face & 0x80) buttons |= BTN(BLOOPAIR_PRO_BUTTON_PLUS);
        if (system & 0x01) buttons |= BTN(BLOOPAIR_PRO_BUTTON_STICK_L);
        if (system & 0x02) buttons |= BTN(BLOOPAIR_PRO_BUTTON_STICK_R);
    }
    if (read_le16(packet + 9)) buttons |= BTN(BLOOPAIR_PRO_TRIGGER_ZL);
    if (read_le16(packet + 11)) buttons |= BTN(BLOOPAIR_PRO_TRIGGER_ZR);

    if (dpad >= 1 && dpad <= 8) {
        if (dpad == 1 || dpad == 2 || dpad == 8)
            buttons |= BTN(BLOOPAIR_PRO_BUTTON_UP);
        if (dpad >= 2 && dpad <= 4)
            buttons |= BTN(BLOOPAIR_PRO_BUTTON_RIGHT);
        if (dpad >= 4 && dpad <= 6)
            buttons |= BTN(BLOOPAIR_PRO_BUTTON_DOWN);
        if (dpad >= 6 && dpad <= 8)
            buttons |= BTN(BLOOPAIR_PRO_BUTTON_LEFT);
    }

    output->buttons = buttons;
    return true;
}
