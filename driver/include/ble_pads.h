#ifndef PRO2VWII_BLE_PADS_H
#define PRO2VWII_BLE_PADS_H
#include "ble_host.h"

#define BLE_PADS_MAX 4

// pad = 0-3, kept until the module reloads
typedef struct {
    // false = busy, retry next tick
    bool (*command)(uint16_t opcode, const uint8_t *data, uint8_t length);
    bool (*acl)(uint16_t handle, uint16_t cid, const uint8_t *data, uint16_t length);
    void (*report)(unsigned pad, const uint8_t address[6], const uint8_t *data, size_t length);
    void (*lost)(unsigned pad);
    // pads that don't live here, NULL = none
    bool (*other_linked)(const uint8_t address[6]);
    // should it shake, NULL = never
    bool (*rumble)(unsigned pad);
} BlePadsCallbacks;

void ble_pads_init(const BlePadsCallbacks *callbacks);
// chip was reset
void ble_pads_reset(void);
// another search is due
bool ble_pads_wants_start(void);
// light = leave air time for others
bool ble_pads_start(bool light);
bool ble_pads_any_linked(void);
// 0-3 for any address, -1 = all taken
int ble_pads_number(const uint8_t address[6]);
// for the regular bluetooth pads, false = busy
bool ble_pads_command(uint16_t opcode, const uint8_t *data, uint8_t length);
bool ble_pads_acl(uint16_t handle, uint16_t cid, const uint8_t *data, uint16_t length);
// every 10 ms
void ble_pads_tick(void);
bool ble_pads_hci_event(uint8_t *event, size_t size);
bool ble_pads_acl_input(const uint8_t *packet, size_t size);
// the one searching or connecting, NULL when none
const BleHost *ble_pads_active(void);
const BleHost *ble_pads_host(unsigned index);

#endif
