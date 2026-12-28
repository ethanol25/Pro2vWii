#ifndef PRO2VWII_PAD_DEVICE_H
#define PRO2VWII_PAD_DEVICE_H

#include <bloopair/controllers/common.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// same numbers in the plugin
typedef enum {
    PAD_XBOX_SERIES,
    PAD_XBOX_ONE,
    PAD_DUALSHOCK4,
    PAD_DUALSENSE,
    PAD_SWITCH,
    PAD_STADIA,
    PAD_WIIU_PRO,
    PAD_TYPES
} PadType;

#define PAD_OUTPUT_MAX 78

typedef struct {
    int16_t min, center, max;
} PadAxis;

typedef struct {
    uint8_t type;
    // what gets sent next, PAD_STEP_DONE = nothing
    uint8_t step;
    uint8_t tries;
    uint8_t wait;
    uint8_t counter;
    uint8_t player;
    // switch: device type from the pad itself
    uint8_t model;
    // 1 left, 2 right
    uint8_t calibrated;
    bool skipped;
    // wanted + sent
    bool rumble;
    bool rumbling;
    uint8_t rumble_age;
    PadAxis axes[4];
    BloopairReportBuffer input;
} PadDevice;

#define PAD_STEP_DONE 0xff

void pad_device_init(PadDevice *pad, uint8_t type, uint8_t player);
// report without the a1, true = input is new
bool pad_device_input(PadDevice *pad, const uint8_t *report, size_t size);
// every 10 ms, size of the next output report or 0
size_t pad_device_output(PadDevice *pad, uint8_t report[PAD_OUTPUT_MAX]);
// xbox output report 3, after the id
void pad_xbox_rumble(uint8_t out[8], bool on);
// it went out
void pad_device_sent(PadDevice *pad);

#endif
