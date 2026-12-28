#ifndef PRO2VWII_VWII_VIRTUAL_H
#define PRO2VWII_VWII_VIRTUAL_H

#include "bloopair_compat.h"
#include "hci.h"
#include <stdbool.h>
#include <stdint.h>

// 4 ble pads, then the gamepad (wii vc)
#define VWII_VIRTUAL_GAMEPAD   4
#define VWII_VIRTUAL_MAX       5
#define VWII_VIRTUAL_ADDRESSES 10
// fake remotes, plugin/iosu/remotes.S
#define VWII_VIRTUAL_FAKES     4

void vwii_virtual_init(void);
// registered remotes, pads borrow them
void vwii_virtual_clear_addresses(void);
void vwii_virtual_add_address(const bdaddr_t *address);
void vwii_virtual_set_input(unsigned pad, const BloopairReportBuffer *report);
#ifdef PRO2VWII_VC
// true once after new input
bool vwii_virtual_take_activity(void);
extern uint32_t vwii_virtual_rumbles, vwii_virtual_sounds;
#endif
// the game wants this pad to shake
bool vwii_virtual_rumble(unsigned pad);
void vwii_virtual_tick(void);
void vwii_virtual_disconnect(unsigned pad);
bool vwii_virtual_hci_command(const hci_cmd_hdr_t *command);
bool vwii_virtual_acl_output(uint16_t handle, const hci_acldata_hdr_t *packet);

#endif
