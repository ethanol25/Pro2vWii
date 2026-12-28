#ifndef WUPC_BRIDGE_H
#define WUPC_BRIDGE_H

#include <stdbool.h>

#include "bloopair_compat.h"
#include "hci.h"
#include "types.h"

void wupc_bridge_init(void);
void wupc_bridge_reset_connections(void);
void wupc_bridge_remember_paired(const bdaddr_t *bdaddr);
void wupc_bridge_remember_paired_xbox(const bdaddr_t *bdaddr);

bool wupc_bridge_address_in_use(const bdaddr_t *bdaddr);
void wupc_bridge_prepare_virtual(u16 virt_handle);
void wupc_bridge_update_virtual(u16 virt_handle, const BloopairReportBuffer *report);
bool wupc_bridge_send_virtual_input(u16 virt_handle);
// remote without an extension
void wupc_bridge_set_sideways(u16 virt_handle, bool sideways, bool tell);
// needs a report every tick
bool wupc_bridge_shaking(u16 virt_handle);

// real wii u pro controllers
void wupc_bridge_handle_remote_name_event(hci_remote_name_req_compl_ep *event);
void wupc_bridge_handle_connection_complete(u16 virt_handle, const bdaddr_t *bdaddr, u8 status);
void wupc_bridge_handle_disconnection(u16 virt_handle);
void wupc_bridge_handle_acl_out(u16 virt_handle, hci_acldata_hdr_t *acl, bool *fwd_to_usb);
u32 wupc_bridge_handle_acl_in(u16 virt_handle, hci_acldata_hdr_t *acl, u32 total_size);

#endif
