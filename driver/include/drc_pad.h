#ifndef PRO2VWII_DRC_PAD_H
#define PRO2VWII_DRC_PAD_H

#include "bloopair_compat.h"

// wii vc only, gamepad state from the wii u
#define DRC_STATE_SIZE 9

bool drc_pad_decode(const uint8_t state[DRC_STATE_SIZE], BloopairReportBuffer *out);
// nintendo's reader calls this every 5 ms, 0 = new state
void drc_pad_sample(int result, const uint8_t state[DRC_STATE_SIZE]);
// every 10 ms, usb thread
void drc_pad_tick(void);

#endif
