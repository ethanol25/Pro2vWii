#include <stdbool.h>
#include <string.h>

#include "hci.h"
#include "hci_state.h"
#include "vwii_virtual.h"
#include "syscalls.h"
#include "utils.h"
#include "wupc_bridge.h"
#include "pro2_log.h"

#define MAX_HCI_CONNECTIONS 32

/* Snooped HCI state (requested by SW BT stack) */
static u8 hci_unit_class[HCI_CLASS_SIZE];
static u8 hci_page_scan_enable;
static u8 hci_read_stored_link_key_read_all;
/* Other variables */
static u16 last_hci_virt_con_handle;

/* Simulated HCI state */
static struct {
    bool valid;
    u16 virt; /* The one we return to the BT SW stack */
    u16 phys; /* The one the BT dongle uses */
} hci_virt_con_handle_map_table[MAX_HCI_CONNECTIONS];

void hci_state_reset()
{
    for (int i = 0; i < ARRAY_SIZE(hci_virt_con_handle_map_table); i++)
        hci_virt_con_handle_map_table[i].valid = false;

    memset(hci_unit_class, 0, sizeof(hci_unit_class));
    hci_page_scan_enable = 0;
    hci_read_stored_link_key_read_all = 0;

    last_hci_virt_con_handle = 0;
    wupc_bridge_reset_connections();
}

u16 hci_con_handle_virt_alloc(void)
{
    u16 ret = last_hci_virt_con_handle;
    /* XXX: We can have collisions after it wraps around! */
    last_hci_virt_con_handle = (last_hci_virt_con_handle + 1) & 0x0EFF;
    return ret;
}

bool hci_can_request_connection(void)
{
    /* If page scan is disabled the controller will not see connection requests. */
    if (!(hci_page_scan_enable & HCI_PAGE_SCAN_ENABLE))
        return false;

    return true;
}

/* HCI connection handle virt<->phys mapping */

static bool hci_virt_con_handle_map(u16 phys, u16 virt)
{
    for (int i = 0; i < ARRAY_SIZE(hci_virt_con_handle_map_table); i++) {
        if (!hci_virt_con_handle_map_table[i].valid) {
            hci_virt_con_handle_map_table[i].virt = virt;
            hci_virt_con_handle_map_table[i].phys = phys;
            hci_virt_con_handle_map_table[i].valid = true;
            return true;
        }
    }
    return false;
}

static bool hci_virt_con_handle_unmap_virt(u16 virt)
{
    for (int i = 0; i < ARRAY_SIZE(hci_virt_con_handle_map_table); i++) {
        if (hci_virt_con_handle_map_table[i].valid &&
            hci_virt_con_handle_map_table[i].virt == virt) {
            hci_virt_con_handle_map_table[i].valid = false;
            return true;
        }
    }
    return false;
}

static bool hci_virt_con_handle_get_virt(u16 phys, u16 *virt)
{
    for (int i = 0; i < ARRAY_SIZE(hci_virt_con_handle_map_table); i++) {
        if (hci_virt_con_handle_map_table[i].valid &&
            hci_virt_con_handle_map_table[i].phys == phys) {
            *virt = hci_virt_con_handle_map_table[i].virt;
            return true;
        }
    }
    return false;
}

static bool hci_virt_con_handle_get_phys(u16 virt, u16 *phys)
{
    for (int i = 0; i < ARRAY_SIZE(hci_virt_con_handle_map_table); i++) {
        if (hci_virt_con_handle_map_table[i].valid &&
            hci_virt_con_handle_map_table[i].virt == virt) {
            *phys = hci_virt_con_handle_map_table[i].phys;
            return true;
        }
    }
    return false;
}

/* HCI handlers */

void hci_state_handle_hci_cmd_from_host(void *data, u32 length)
{
    hci_cmd_hdr_t *hdr = data;
    void *payload = (void *)((u8 *)hdr + sizeof(hci_cmd_hdr_t));
    u16 opcode = le16toh(hdr->opcode);
    u16 virt, phys = 0;

    // wii handle -> chip handle, first field
    u32 handle_size = 0;
#define TRANSLATE_CON_HANDLE(event, type)                                                          \
    case event: {                                                                                  \
        _Static_assert(__builtin_offsetof(type, con_handle) == 0, #type);                          \
        handle_size = sizeof(type);                                                                \
        break;                                                                                     \
    }

    switch (opcode) {
    case HCI_CMD_CREATE_CON:
        // no handle yet
        break;
        TRANSLATE_CON_HANDLE(HCI_CMD_DISCONNECT, hci_discon_cp)
    case HCI_CMD_WRITE_SCAN_ENABLE: {
        hci_write_scan_enable_cp *cp = payload;
        hci_page_scan_enable = cp->scan_enable;
        break;
    }
    case HCI_CMD_WRITE_UNIT_CLASS: {
        hci_write_unit_class_cp *cp = payload;
        hci_unit_class[0] = cp->uclass[0];
        hci_unit_class[1] = cp->uclass[1];
        hci_unit_class[2] = cp->uclass[2];
        break;
    }
        TRANSLATE_CON_HANDLE(HCI_CMD_ADD_SCO_CON, hci_add_sco_con_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_CHANGE_CON_PACKET_TYPE, hci_change_con_pkt_type_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_AUTH_REQ, hci_auth_req_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_SET_CON_ENCRYPTION, hci_set_con_encryption_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_CHANGE_CON_LINK_KEY, hci_change_con_link_key_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_REMOTE_FEATURES, hci_read_remote_features_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_REMOTE_EXTENDED_FEATURES,
                             hci_read_remote_extended_features_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_REMOTE_VER_INFO, hci_read_remote_ver_info_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_CLOCK_OFFSET, hci_read_clock_offset_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_LMP_HANDLE, hci_read_lmp_handle_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_SETUP_SCO_CON, hci_setup_sco_con_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_HOLD_MODE, hci_hold_mode_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_SNIFF_MODE, hci_sniff_mode_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_EXIT_SNIFF_MODE, hci_exit_sniff_mode_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_PARK_MODE, hci_park_mode_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_EXIT_PARK_MODE, hci_exit_park_mode_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_QOS_SETUP, hci_qos_setup_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_ROLE_DISCOVERY, hci_role_discovery_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_LINK_POLICY_SETTINGS, hci_read_link_policy_settings_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_WRITE_LINK_POLICY_SETTINGS, hci_write_link_policy_settings_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_FLOW_SPECIFICATION, hci_flow_specification_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_SNIFF_SUBRATING, hci_sniff_subrating_cp)
    case HCI_CMD_RESET:
        hci_state_reset();
        break;
        TRANSLATE_CON_HANDLE(HCI_CMD_FLUSH, hci_flush_cp)
    case HCI_CMD_READ_STORED_LINK_KEY: {
        hci_read_stored_link_key_cp *cp = payload;
        /* Save requested info to patch the corresponding Command Complete Event */
        hci_read_stored_link_key_read_all = cp->read_all;
        break;
    }
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_AUTO_FLUSH_TIMEOUT, hci_read_auto_flush_timeout_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_WRITE_AUTO_FLUSH_TIMEOUT, hci_write_auto_flush_timeout_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_XMIT_LEVEL, hci_read_xmit_level_cp)
    case HCI_CMD_HOST_NUM_COMPL_PKTS:
        break;
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_LINK_SUPERVISION_TIMEOUT,
                             hci_read_link_supervision_timeout_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_WRITE_LINK_SUPERVISION_TIMEOUT,
                             hci_write_link_supervision_timeout_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_REFRESH_ENCRYPTION_KEY, hci_refresh_encryption_key_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_ENHANCED_FLUSH, hci_enhanced_flush_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_FAILED_CONTACT_CNTR, hci_read_failed_contact_cntr_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_RESET_FAILED_CONTACT_CNTR, hci_reset_failed_contact_cntr_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_LINK_QUALITY, hci_read_link_quality_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_RSSI, hci_read_rssi_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_AFH_CHANNEL_MAP, hci_read_afh_channel_map_cp)
        TRANSLATE_CON_HANDLE(HCI_CMD_READ_CLOCK, hci_read_clock_cp)
    }
#undef TRANSLATE_CON_HANDLE

    if (!handle_size || hdr->length < handle_size)
        return;
    // odd address
    memcpy(&virt, payload, sizeof(virt));
    if (!hci_virt_con_handle_get_phys(le16toh(virt), &phys))
        return;
    phys = htole16(phys);
    memcpy(payload, &phys, sizeof(phys));
    os_sync_after_write(payload, sizeof(phys));
}

void hci_state_handle_hci_event_from_controller(void *data, u32 length)
{
    if (!data || length < sizeof(hci_event_hdr_t))
        return;
    const hci_event_hdr_t *header = data;
    if (header->length > length - sizeof(*header))
        return;
    bool ret;
    bool success;
    u16 phys, virt = 0;
    hci_event_hdr_t *hdr = data;
    void *payload = (void *)((u8 *)hdr + sizeof(hci_event_hdr_t));

    /* Here we just have to patch the HCI connection handles from physical to virtual,
     * and check for connection/disconnection events to create/remove the mappings.  */

    // skip the chatty ones
    static u8 logged;
    if (hdr->event != HCI_EVENT_NUM_COMPL_PKTS && hdr->event != HCI_EVENT_COMMAND_COMPL &&
        hdr->event != HCI_EVENT_COMMAND_STATUS && logged < 60) {
        logged++;
        p2log("E");
        p2log_hex(hdr->event, 2);
        p2log(" ");
        p2log_bytes(payload, hdr->length < 12 ? hdr->length : 12);
        p2log("\n");
    }

#define TRANSLATE_CON_HANDLE(event, type)                                                          \
    case event: {                                                                                  \
        if (hdr->length < sizeof(type)) break;                                                       \
        type *ep = (type *)payload;                                                                \
        phys = le16toh(ep->con_handle);                                                            \
        success = hci_virt_con_handle_get_virt(phys, &virt);                                       \
        if (!success) break;                                                                      \
        ep->con_handle = htole16(virt);                                                            \
        os_sync_after_write(&ep->con_handle, sizeof(ep->con_handle));                              \
        break;                                                                                     \
    }

    switch (hdr->event) {
    case HCI_EVENT_CON_COMPL: {
        if (hdr->length < sizeof(hci_con_compl_ep))
            break;
        hci_con_compl_ep *ep = payload;
        /* The BT controller sent us the *physical* HCI handle for the new connection.
         * Allocate a new virtual HCI handle and map it. */
        if (ep->status == 0) {
            /* Allocate a new virtual connection handle */
            virt = hci_con_handle_virt_alloc();
            /* Create the new connection handle mapping */
            ret = hci_virt_con_handle_map(le16toh(ep->con_handle), virt);
            if (!ret)
                break;
            wupc_bridge_handle_connection_complete(virt, &ep->bdaddr, ep->status);
            ep->con_handle = htole16(virt);
            os_sync_after_write(&ep->con_handle, sizeof(ep->con_handle));
        }
        p2log_flush();
        break;
    }
    case HCI_EVENT_DISCON_COMPL: {
        if (hdr->length < sizeof(hci_discon_compl_ep))
            break;
        hci_discon_compl_ep *ep = payload;
        p2log_flush();
        /* The BT controller sent us the *physical* HCI handle for the disconnection.
         * Unmap the virtual HCI handle associated to it. */
        if (ep->status == 0) {
            ret = hci_virt_con_handle_get_virt(le16toh(ep->con_handle), &virt);
            if (!ret)
                break;
            wupc_bridge_handle_disconnection(virt);
            /* Remove the connection handle mapping */
            ret = hci_virt_con_handle_unmap_virt(virt);
            if (!ret)
                break;
            ep->con_handle = htole16(virt);
            os_sync_after_write(&ep->con_handle, sizeof(ep->con_handle));
        }
        break;
    }
    case HCI_EVENT_REMOTE_NAME_REQ_COMPL: {
        if (hdr->length < sizeof(hci_remote_name_req_compl_ep))
            break;
        hci_remote_name_req_compl_ep *ep = payload;
        wupc_bridge_handle_remote_name_event(ep);
        os_sync_after_write(ep, sizeof(*ep));
        break;
    }
        TRANSLATE_CON_HANDLE(HCI_EVENT_AUTH_COMPL, hci_auth_compl_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_ENCRYPTION_CHANGE, hci_encryption_change_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_CHANGE_CON_LINK_KEY_COMPL, hci_change_con_link_key_compl_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_MASTER_LINK_KEY_COMPL, hci_master_link_key_compl_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_READ_REMOTE_FEATURES_COMPL,
                             hci_read_remote_features_compl_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_READ_REMOTE_VER_INFO_COMPL,
                             hci_read_remote_ver_info_compl_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_QOS_SETUP_COMPL, hci_qos_setup_compl_ep)
    case HCI_EVENT_COMMAND_COMPL: {
        if (hdr->length < sizeof(hci_command_compl_ep))
            break;
        hci_command_compl_ep *ep = payload;
        u16 opcode = le16toh(ep->opcode);
        if (opcode == HCI_CMD_READ_STORED_LINK_KEY &&
            hdr->length >= sizeof(*ep) + sizeof(hci_read_stored_link_key_rp)) {
            hci_read_stored_link_key_rp *rp = (void *)((u8 *)ep + sizeof(*ep));
            // keys of the fake remotes
            if (hci_read_stored_link_key_read_all) {
                rp->max_num_keys = htole16(le16toh(rp->max_num_keys) + VWII_VIRTUAL_FAKES);
                rp->num_keys_read = htole16(le16toh(rp->num_keys_read) + VWII_VIRTUAL_FAKES);
                os_sync_after_write(rp, sizeof(*rp));
            }
        }
        break;
    }
        TRANSLATE_CON_HANDLE(HCI_EVENT_FLUSH_OCCUR, hci_flush_occur_ep)
    case HCI_EVENT_NUM_COMPL_PKTS: {
        if (hdr->length < sizeof(hci_num_compl_pkts_ep))
            break;
        hci_num_compl_pkts_ep *ep = payload;
        hci_num_compl_pkts_info *info = (void *)((u8 *)ep + sizeof(*ep));
        if (ep->num_con_handles >
            (hdr->length - sizeof(*ep)) / sizeof(hci_num_compl_pkts_info))
            break;
        /* Translate all HCI Connection Handles */
        for (int i = 0; i < ep->num_con_handles; i++) {
            phys = le16toh(info[i].con_handle);
            success = hci_virt_con_handle_get_virt(phys, &virt);
            if (success)
                info[i].con_handle = htole16(virt);
        }
        os_sync_after_write(info, ep->num_con_handles * sizeof(hci_num_compl_pkts_info));
        break;
    }
        TRANSLATE_CON_HANDLE(HCI_EVENT_MODE_CHANGE, hci_mode_change_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_MAX_SLOT_CHANGE, hci_max_slot_change_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_READ_CLOCK_OFFSET_COMPL, hci_read_clock_offset_compl_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_CON_PKT_TYPE_CHANGED, hci_con_pkt_type_changed_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_QOS_VIOLATION, hci_qos_violation_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_FLOW_SPECIFICATION_COMPL, hci_flow_specification_compl_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_READ_REMOTE_EXTENDED_FEATURES,
                             hci_read_remote_extended_features_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_SCO_CON_COMPL, hci_sco_con_compl_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_SCO_CON_CHANGED, hci_sco_con_changed_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_SNIFF_SUBRATING, hci_sniff_subrating_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_ENCRYPTION_KEY_REFRESH, hci_encryption_key_refresh_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_LINK_SUPERVISION_TO_CHANGED,
                             hci_link_supervision_to_changed_ep)
        TRANSLATE_CON_HANDLE(HCI_EVENT_ENHANCED_FLUSH_COMPL, hci_enhanced_flush_compl_ep)
    }
#undef TRANSLATE_CON_HANDLE
}

u32 hci_state_handle_acl_data_in_response_from_controller(void *data, u32 length)
{
    if (!data || length < sizeof(hci_acldata_hdr_t))
        return length;
    const hci_acldata_hdr_t *packet = data;
    if (le16toh(packet->length) > length - sizeof(*packet))
        return length;
    bool ret;
    u16 virt = 0;
    hci_acldata_hdr_t *hdr = data;
    u16 handle_pb_bc = le16toh(hdr->con_handle);
    u16 phys = HCI_CON_HANDLE(handle_pb_bc);
    u16 pb = HCI_PB_FLAG(handle_pb_bc);
    u16 pc = HCI_BC_FLAG(handle_pb_bc);

    ret = hci_virt_con_handle_get_virt(phys, &virt);
    if (!ret)
        return 0;
    hdr->con_handle = htole16(HCI_MK_CON_HANDLE(virt, pb, pc));

    length = wupc_bridge_handle_acl_in(virt, hdr, length);
    if (length > 0)
        os_sync_after_write(hdr, length);
    return length;
}

void hci_state_handle_acl_data_out_request_from_host(void *data, u32 length, bool *fwd_to_usb)
{
    if (!data || !fwd_to_usb || length < sizeof(hci_acldata_hdr_t))
        return;
    const hci_acldata_hdr_t *packet = data;
    if (le16toh(packet->length) > length - sizeof(*packet))
        return;
    bool ret;
    u16 phys = 0;
    hci_acldata_hdr_t *hdr = data;
    u16 handle_pb_bc = le16toh(hdr->con_handle);
    u16 virt = HCI_CON_HANDLE(handle_pb_bc);
    u16 pb = HCI_PB_FLAG(handle_pb_bc);
    u16 pc = HCI_BC_FLAG(handle_pb_bc);

    wupc_bridge_handle_acl_out(virt, hdr, fwd_to_usb);
    if (!*fwd_to_usb)
        return;

    ret = hci_virt_con_handle_get_phys(virt, &phys);
    if (!ret) {
        *fwd_to_usb = false;
        return;
    }
    hdr->con_handle = htole16(HCI_MK_CON_HANDLE(phys, pb, pc));

    // the bridge edits the report too
    os_sync_after_write(hdr, sizeof(*hdr) + le16toh(hdr->length));
}
