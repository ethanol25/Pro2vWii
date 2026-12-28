#ifndef PRO2VWII_CLASSIC_PADS_H
#define PRO2VWII_CLASSIC_PADS_H

#include "pad_device.h"

// regular bluetooth pads, they call us
#define CLASSIC_PADS_MAX  4
#define CLASSIC_BONDS_MAX 10

typedef struct {
    // false = busy, retry next tick
    bool (*command)(uint16_t opcode, const uint8_t *data, uint8_t length);
    bool (*acl)(uint16_t handle, uint16_t cid, const uint8_t *data, uint16_t length);
    // 0-3, -1 = all taken
    int (*number)(const uint8_t address[6]);
    void (*report)(const uint8_t address[6], const BloopairReportBuffer *input);
    void (*lost)(const uint8_t address[6]);
    // should it shake, NULL = never
    bool (*rumble)(unsigned pad);
} ClassicPadsCallbacks;

typedef enum {
    CLASSIC_FREE,
    CLASSIC_ACCEPTING,
    CLASSIC_SECURING,
    CLASSIC_CHANNELS,
    CLASSIC_READY,
    CLASSIC_CLOSING,
} ClassicState;

typedef struct {
    ClassicState state;
    uint16_t handle;
    uint8_t type;
    uint8_t address[6];
    uint8_t fail_status;
} ClassicPadInfo;

void classic_pads_init(const ClassicPadsCallbacks *callbacks);
// chip was reset, bonds stay
void classic_pads_reset(void);
void classic_pads_clear_bonds(void);
// addr in hci order, NULL key = the chip has it
bool classic_pads_add_bond(const uint8_t address[6], uint8_t type, const uint8_t key[16]);
bool classic_pads_has_bonds(void);
// any bond file entry, le pads too
uint8_t classic_pads_type(const uint8_t address[6]);
bool classic_pads_linked(const uint8_t address[6]);
bool classic_pads_any_linked(void);
// every 10 ms
void classic_pads_tick(void);
bool classic_pads_hci_event(uint8_t *event, size_t size);
bool classic_pads_acl_input(const uint8_t *packet, size_t size);
void classic_pads_info(unsigned index, ClassicPadInfo *info);

#endif
