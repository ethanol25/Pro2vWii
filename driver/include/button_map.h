#ifndef BUTTON_MAPPING_H
#define BUTTON_MAPPING_H

#include "utils.h"
#include "wiimote.h"

/* Classic controller */
enum bm_classic_analog_axis_e {
    BM_CLASSIC_ANALOG_AXIS_LEFT_X = 1,
    BM_CLASSIC_ANALOG_AXIS_LEFT_Y,
    BM_CLASSIC_ANALOG_AXIS_RIGHT_X,
    BM_CLASSIC_ANALOG_AXIS_RIGHT_Y,
    BM_CLASSIC_ANALOG_AXIS__NUM = BM_CLASSIC_ANALOG_AXIS_RIGHT_Y
};

static inline void bm_classic_format(struct wiimote_extension_data_format_classic_t *out,
                                     u16 buttons,
                                     u8 analog_axis[static BM_CLASSIC_ANALOG_AXIS__NUM])
{
    u8 lx = analog_axis[BM_CLASSIC_ANALOG_AXIS_LEFT_X - 1] >> 2;
    u8 ly = analog_axis[BM_CLASSIC_ANALOG_AXIS_LEFT_Y - 1] >> 2;
    u8 rx = analog_axis[BM_CLASSIC_ANALOG_AXIS_RIGHT_X - 1] >> 3;
    u8 ry = analog_axis[BM_CLASSIC_ANALOG_AXIS_RIGHT_Y - 1] >> 3;
    u8 lt = (buttons & CLASSIC_CTRL_BUTTON_FULL_L) ? 31 : 0;
    u8 rt = (buttons & CLASSIC_CTRL_BUTTON_FULL_R) ? 31 : 0;

    out->rx3 = (rx >> 3) & 3;
    out->lx = lx & 0x3F;
    out->rx2 = (rx >> 1) & 3;
    out->ly = ly & 0x3F;
    out->rx1 = rx & 1;
    out->lt2 = (lt >> 3) & 3;
    out->ry = ry & 0x1F;
    out->lt1 = lt & 0x7;
    out->rt = rt & 0x1F;
    out->bt.hex = (~buttons) & CLASSIC_CTRL_BUTTON_ALL;
}

#endif
