#include "vwii_virtual.h"

#include "hci_state.h"
#include "injmessage.h"
#include "l2cap.h"
#include "pro2_log.h"
#include "syscalls.h"
#include "utils.h"
#include "wiimote.h"
#include "wupc_bridge.h"

#include <string.h>

typedef enum {
    VIRTUAL_DISCONNECTED,
    VIRTUAL_WAIT_ACCEPT,
    VIRTUAL_ACCEPTED,
    VIRTUAL_CONNECTING_CONTROL,
    VIRTUAL_CONNECTING_INTERRUPT,
    VIRTUAL_ACTIVE
} VirtualState;

typedef struct {
    uint16_t local_cid;
    uint16_t peer_cid;
    bool connection_accepted;
    bool config_accepted;
    bool peer_configured;
} VirtualChannel;

// ticks are 10 ms
#define ACCEPT_TICKS  500
#define CONNECT_TICKS 1000
#define RETRY_TICKS   300
#define REFUSED_TICKS 50
#define SWITCH_TICKS  100
// held for a second: classic controller <-> sideways remote
#define SWITCH_COMBO  (BTN(BLOOPAIR_PRO_TRIGGER_L) | BTN(BLOOPAIR_PRO_TRIGGER_R) | \
                       BTN(BLOOPAIR_PRO_BUTTON_MINUS))

typedef struct {
    bdaddr_t address;
    bool has_address;
    VirtualState state;
    uint16_t handle;
    VirtualChannel control;
    VirtualChannel interrupt;
    BloopairReportBuffer last_report;
    bool have_input;
    bool input_dirty;
    bool rumble;
    uint16_t state_ticks;
    uint16_t retry_ticks;
    uint16_t switch_ticks;
} Remote;

static Remote s_remotes[VWII_VIRTUAL_MAX];
// remotes the wii knows
static bdaddr_t s_registered[VWII_VIRTUAL_ADDRESSES];
static unsigned s_registered_count;
// bit per registered remote
static uint16_t s_refused;
static bool s_warned;
// survives a reconnect
static bool s_sideways[VWII_VIRTUAL_MAX];

static void Log(const Remote *remote, const char *text)
{
    p2log("pad ");
    p2log_hex((u32)(remote - s_remotes) + 1, 1);
    p2log(" ");
    p2log(text);
}

static Remote *ByAddress(const bdaddr_t *address)
{
    for (int i = 0; i < VWII_VIRTUAL_MAX; ++i) {
        Remote *remote = &s_remotes[i];
        if (!remote->has_address || bacmp(address, &remote->address) != 0)
            continue;
        // late answers too
        if (remote->state != VIRTUAL_DISCONNECTED || !wupc_bridge_address_in_use(address))
            return remote;
    }
    return NULL;
}

static Remote *ByHandle(uint16_t handle)
{
    for (int i = 0; i < VWII_VIRTUAL_MAX; ++i) {
        if (s_remotes[i].state >= VIRTUAL_ACCEPTED && s_remotes[i].handle == handle)
            return &s_remotes[i];
    }
    return NULL;
}

// keeps the address
static void Reset(Remote *remote)
{
    bdaddr_t address = remote->address;
    bool has_address = remote->has_address;
    memset(remote, 0, sizeof(*remote));
    remote->address = address;
    remote->has_address = has_address;
    remote->handle = 0xffff;
    remote->control.local_cid = 0x0040;
    remote->interrupt.local_cid = 0x0041;
}

void vwii_virtual_init(void)
{
    for (int i = 0; i < VWII_VIRTUAL_MAX; ++i)
        Reset(&s_remotes[i]);
}

void vwii_virtual_clear_addresses(void)
{
    s_registered_count = 0;
    s_refused = 0;
    s_warned = false;
}

void vwii_virtual_add_address(const bdaddr_t *address)
{
    if (s_registered_count < VWII_VIRTUAL_ADDRESSES)
        bacpy(&s_registered[s_registered_count++], address);
}

static Remote *HeldBy(const Remote *remote, const bdaddr_t *address)
{
    for (int i = 0; i < VWII_VIRTUAL_MAX; ++i) {
        Remote *other = &s_remotes[i];
        if (other != remote && other->has_address && bacmp(&other->address, address) == 0)
            return other;
    }
    return NULL;
}

static bool Registered(const bdaddr_t *address)
{
    for (unsigned i = 0; i < s_registered_count; ++i) {
        if (bacmp(&s_registered[i], address) == 0)
            return true;
    }
    return false;
}

// registered remotes only, borrowed from the end
static bool PickAddress(Remote *remote)
{
    static const bdaddr_t made_up = {.b = {0xfe, 0xed, 0xba, 0xdf, 0, 0xe0}};
    if (!s_registered_count) {
        if (remote != s_remotes)
            return false;
        bacpy(&remote->address, &made_up);
        remote->has_address = true;
        return true;
    }
    if (remote->has_address && Registered(&remote->address) &&
        !wupc_bridge_address_in_use(&remote->address))
        return true;
    remote->has_address = false;
    // free ones first, then switched off
    for (int pass = 0; pass < 2; ++pass) {
        for (unsigned i = s_registered_count; i-- > 0;) {
            Remote *holder = HeldBy(remote, &s_registered[i]);
            if ((s_refused >> i & 1) || wupc_bridge_address_in_use(&s_registered[i]) ||
                (holder && (!pass || holder->have_input)))
                continue;
            if (holder)
                holder->has_address = false;
            bacpy(&remote->address, &s_registered[i]);
            remote->has_address = true;
            return true;
        }
    }
    s_refused = 0;
    return false;
}

// one at a time
static bool SomeoneConnecting(void)
{
    for (int i = 0; i < VWII_VIRTUAL_MAX; ++i) {
        if (s_remotes[i].state != VIRTUAL_DISCONNECTED && s_remotes[i].state != VIRTUAL_ACTIVE)
            return true;
    }
    return false;
}

static void Disconnect(Remote *remote)
{
    if (remote->state >= VIRTUAL_ACCEPTED) {
        inject_hci_event_discon_compl(remote->handle, 0, 0x13);
        wupc_bridge_handle_disconnection(remote->handle);
    }
    Reset(remote);
}

void vwii_virtual_disconnect(unsigned pad)
{
    if (pad < VWII_VIRTUAL_MAX)
        Disconnect(&s_remotes[pad]);
}

// keeps the last input
static void Restart(Remote *remote, const char *why)
{
    BloopairReportBuffer report = remote->last_report;
    bool have = remote->have_input;
    Log(remote, why);
    Disconnect(remote);
    remote->last_report = report;
    remote->have_input = have;
    remote->retry_ticks = RETRY_TICKS;
}

// next one gets a try
static void Refused(Remote *remote)
{
    for (unsigned i = 0; i < s_registered_count; ++i) {
        if (bacmp(&s_registered[i], &remote->address) == 0)
            s_refused |= 1 << i;
    }
    Restart(remote, "wii refused channel\n");
    remote->has_address = false;
    remote->retry_ticks = REFUSED_TICKS;
}

#ifdef PRO2VWII_VC
static bool s_activity;

bool vwii_virtual_take_activity(void)
{
    const bool was = s_activity;
    s_activity = false;
    return was;
}

static bool Moved(int now, int before)
{
    return now - before > 100 || before - now > 100;
}
#endif

void vwii_virtual_set_input(unsigned pad, const BloopairReportBuffer *report)
{
    if (!report || pad >= VWII_VIRTUAL_MAX)
        return;
    Remote *remote = &s_remotes[pad];
#ifdef PRO2VWII_VC
    const BloopairReportBuffer *last = &remote->last_report;
    if (report->buttons != last->buttons || Moved(report->left_stick_x, last->left_stick_x) ||
        Moved(report->left_stick_y, last->left_stick_y) ||
        Moved(report->right_stick_x, last->right_stick_x) ||
        Moved(report->right_stick_y, last->right_stick_y))
        s_activity = true;
#endif
    remote->last_report = *report;
    remote->have_input = true;
    remote->input_dirty = true;
    if (remote->state == VIRTUAL_ACTIVE)
        wupc_bridge_update_virtual(remote->handle, &remote->last_report);
}

bool vwii_virtual_rumble(unsigned pad)
{
    return pad < VWII_VIRTUAL_MAX && s_remotes[pad].rumble;
}

static void ConnectChannel(Remote *remote, VirtualChannel *channel, uint16_t psm)
{
    if (inject_l2cap_connect_req(remote->handle, psm, channel->local_cid) != IOS_OK)
        return;
    if (channel == &remote->control)
        remote->state = VIRTUAL_CONNECTING_CONTROL;
    else
        remote->state = VIRTUAL_CONNECTING_INTERRUPT;
}

static void CheckSwitch(Remote *remote)
{
    if ((remote->last_report.buttons & SWITCH_COMBO) != SWITCH_COMBO) {
        remote->switch_ticks = 0;
        return;
    }
    if (remote->switch_ticks > SWITCH_TICKS || ++remote->switch_ticks <= SWITCH_TICKS)
        return;
    bool *sideways = &s_sideways[remote - s_remotes];
    *sideways = !*sideways;
    Log(remote, *sideways ? "sideways remote\n" : "classic\n");
    if (remote->state != VIRTUAL_ACTIVE)
        return;
    wupc_bridge_set_sideways(remote->handle, *sideways, true);
    wupc_bridge_update_virtual(remote->handle, &remote->last_report);
}

static void Tick(Remote *remote)
{
    if (!remote->have_input)
        return;
    CheckSwitch(remote);

    if (remote->retry_ticks) {
        --remote->retry_ticks;
        return;
    }
    if (remote->state == VIRTUAL_DISCONNECTED || remote->state == VIRTUAL_ACTIVE)
        remote->state_ticks = 0;
    else if (++remote->state_ticks >= (remote->state == VIRTUAL_WAIT_ACCEPT ? ACCEPT_TICKS : CONNECT_TICKS)) {
        Restart(remote, remote->state == VIRTUAL_WAIT_ACCEPT ? "wii no answer\n" : "wii setup timeout\n");
        return;
    }

    if (remote->state == VIRTUAL_DISCONNECTED) {
        if (!hci_can_request_connection() || SomeoneConnecting())
            return;
        if (!PickAddress(remote)) {
            if (!s_warned)
                Log(remote, "no free remote\n");
            s_warned = true;
            remote->retry_ticks = RETRY_TICKS;
            return;
        }
        if (inject_hci_event_con_req(&remote->address, WIIMOTE_HCI_CLASS_0,
                                     WIIMOTE_HCI_CLASS_1, WIIMOTE_HCI_CLASS_2,
                                     HCI_LINK_ACL) == IOS_OK) {
            Log(remote, "wii asked\n");
            remote->state = VIRTUAL_WAIT_ACCEPT;
        }
    } else if (remote->state == VIRTUAL_ACCEPTED && events_delivered()) {
        // the wii knows the handle now
        ConnectChannel(remote, &remote->control, L2CAP_PSM_HID_CNTL);
    } else if (remote->state == VIRTUAL_CONNECTING_CONTROL &&
               remote->control.connection_accepted && remote->control.config_accepted &&
               remote->control.peer_configured) {
        ConnectChannel(remote, &remote->interrupt, L2CAP_PSM_HID_INTR);
    } else if (remote->state == VIRTUAL_CONNECTING_INTERRUPT &&
               remote->interrupt.connection_accepted && remote->interrupt.config_accepted &&
               remote->interrupt.peer_configured) {
        remote->state = VIRTUAL_ACTIVE;
        Log(remote, "wii active\n");
        remote->input_dirty = true;
        wupc_bridge_update_virtual(remote->handle, &remote->last_report);
    } else if (remote->state == VIRTUAL_ACTIVE && remote->input_dirty && acl_has_room()) {
        if (wupc_bridge_send_virtual_input(remote->handle))
            remote->input_dirty = wupc_bridge_moving(remote->handle);
    }
}

void vwii_virtual_tick(void)
{
    // new first pad every round
    static uint8_t first;
    unsigned pad = first;

    if (++first == VWII_VIRTUAL_MAX)
        first = 0;
    for (int i = 0; i < VWII_VIRTUAL_MAX; ++i) {
        Tick(&s_remotes[pad]);
        if (++pad == VWII_VIRTUAL_MAX)
            pad = 0;
    }
}

static void StartVirtualConnection(Remote *remote, uint8_t role)
{
    if (remote->state != VIRTUAL_WAIT_ACCEPT)
        return;
    if (inject_hci_event_command_status(HCI_CMD_ACCEPT_CON) != IOS_OK)
        return;

    Log(remote, "wii accepted\n");
    remote->handle = hci_con_handle_virt_alloc();
    wupc_bridge_handle_connection_complete(remote->handle, &remote->address, 0);
    wupc_bridge_prepare_virtual(remote->handle);
    wupc_bridge_set_sideways(remote->handle, s_sideways[remote - s_remotes], false);
    if (role == HCI_ROLE_MASTER)
        inject_hci_event_role_change(&remote->address, HCI_ROLE_MASTER);
    inject_hci_event_con_compl(&remote->address, remote->handle, 0);
    remote->state = VIRTUAL_ACCEPTED;
}

static void HandleSignal(Remote *remote, uint8_t code, uint8_t ident,
                         const uint8_t *data, uint16_t size)
{
    if (code == L2CAP_CONNECT_RSP && size >= sizeof(l2cap_con_rsp_cp)) {
        const l2cap_con_rsp_cp *rsp = (const void *)data;
        uint16_t local_cid = le16toh(rsp->scid);
        VirtualChannel *channel = local_cid == remote->control.local_cid ? &remote->control
            : local_cid == remote->interrupt.local_cid ? &remote->interrupt : NULL;
        if (!channel)
            return;
        // pending, final answer follows
        if (le16toh(rsp->result) == 1)
            return;
        if (le16toh(rsp->result) != L2CAP_SUCCESS) {
            Refused(remote);
            return;
        }
        channel->peer_cid = le16toh(rsp->dcid);
        channel->connection_accepted = true;
        inject_l2cap_config_req(remote->handle, channel->peer_cid, WII_REQUEST_MTU,
                                L2CAP_FLUSH_TIMO_DEFAULT);
    } else if (code == L2CAP_CONFIG_REQ && size >= sizeof(l2cap_cfg_req_cp)) {
        const l2cap_cfg_req_cp *req = (const void *)data;
        uint16_t local_cid = le16toh(req->dcid);
        VirtualChannel *channel = local_cid == remote->control.local_cid ? &remote->control
            : local_cid == remote->interrupt.local_cid ? &remote->interrupt : NULL;
        if (!channel || !channel->connection_accepted)
            return;
        channel->peer_configured = true;
        inject_l2cap_config_rsp(remote->handle, channel->peer_cid, ident,
                                data + sizeof(*req), size - sizeof(*req));
    } else if (code == L2CAP_CONFIG_RSP && size >= sizeof(l2cap_cfg_rsp_cp)) {
        const l2cap_cfg_rsp_cp *rsp = (const void *)data;
        uint16_t local_cid = le16toh(rsp->scid);
        VirtualChannel *channel = local_cid == remote->control.local_cid ? &remote->control
            : local_cid == remote->interrupt.local_cid ? &remote->interrupt : NULL;
        if (channel && le16toh(rsp->result) == L2CAP_SUCCESS)
            channel->config_accepted = true;
    } else if (code == L2CAP_DISCONNECT_REQ) {
        Log(remote, "wii hung up\n");
        Disconnect(remote);
    }
}

#ifdef PRO2VWII_VC
uint32_t vwii_virtual_rumbles, vwii_virtual_sounds;

// what the game asks the remote for
static void LogOutput(const uint8_t *payload, uint16_t size)
{
    static uint8_t count;
    if (payload[1] == 0x10)
        vwii_virtual_rumbles++;
    else if (payload[1] == 0x18)
        vwii_virtual_sounds++;
    else if (count < 90) {
        count++;
        p2log("O");
        p2log_bytes(payload + 1, size > 9 ? 8 : size - 1);
        p2log("\n");
    }
}
#endif

bool vwii_virtual_acl_output(uint16_t handle, const hci_acldata_hdr_t *packet)
{
    Remote *remote = packet ? ByHandle(handle) : NULL;
    if (!remote)
        return false;

    uint16_t size = le16toh(packet->length);
    if (size < sizeof(l2cap_hdr_t))
        return true;
    // copy, edits in the game's buffer leave dirty cache lines
    static uint8_t copy[sizeof(hci_acldata_hdr_t) + 512] __attribute__((aligned(4)));
    if (size > sizeof(copy) - sizeof(*packet))
        return true;
    memcpy(copy, packet, sizeof(*packet) + size);
    packet = (const void *)copy;
    const l2cap_hdr_t *l2cap = (const void *)(packet + 1);
    uint16_t payload_size = le16toh(l2cap->length);
    if ((uint32_t)payload_size + sizeof(*l2cap) > size)
        return true;

    uint16_t cid = le16toh(l2cap->dcid);
    const uint8_t *payload = (const uint8_t *)(l2cap + 1);
    if (cid == L2CAP_SIGNAL_CID) {
        uint16_t remaining = payload_size;
        while (remaining >= sizeof(l2cap_cmd_hdr_t)) {
            const l2cap_cmd_hdr_t *hdr = (const void *)payload;
            uint16_t cmd_length = le16toh(hdr->length);
            if ((uint32_t)cmd_length + sizeof(*hdr) > remaining)
                break;
            HandleSignal(remote, hdr->code, hdr->ident, payload + sizeof(*hdr), cmd_length);
            payload += sizeof(*hdr) + cmd_length;
            remaining -= sizeof(*hdr) + cmd_length;
        }
        bool forward = true;
        wupc_bridge_handle_acl_out(handle, (hci_acldata_hdr_t *)packet, &forward);
    } else {
        bool forward = true;
        // first bit of every output report
        if (payload_size >= 3 && (payload[0] == 0xa2 || payload[0] == 0x52))
            remote->rumble = payload[2] & 1;
#ifdef PRO2VWII_VC
        if (payload_size >= 2 && payload[0] == 0xa2)
            LogOutput(payload, payload_size);
#endif
        wupc_bridge_handle_acl_out(handle, (hci_acldata_hdr_t *)packet, &forward);
        if (!forward)
            return true;
    }
    const uint16_t one = 1;
    inject_hci_event_num_compl_pkts(1, &handle, &one);
    return true;
}

bool vwii_virtual_hci_command(const hci_cmd_hdr_t *command)
{
    if (!command)
        return false;
    const uint16_t opcode = le16toh(command->opcode);
    const uint8_t *data = (const uint8_t *)(command + 1);
    // remotes without a key get refused
    if (opcode == HCI_CMD_READ_STORED_LINK_KEY &&
        command->length >= sizeof(hci_read_stored_link_key_cp) &&
        ((const hci_read_stored_link_key_cp *)data)->read_all) {
        static const bdaddr_t fakes[VWII_VIRTUAL_FAKES] = {
            {.b = {0xfe, 0xed, 0xba, 0xdf, 0, 0xd0}}, {.b = {0xfe, 0xed, 0xba, 0xdf, 0, 0xd1}},
            {.b = {0xfe, 0xed, 0xba, 0xdf, 0, 0xd2}}, {.b = {0xfe, 0xed, 0xba, 0xdf, 0, 0xd3}},
        };
        inject_hci_event_return_link_keys(fakes, VWII_VIRTUAL_FAKES);
        return false;
    }
    if (opcode == HCI_CMD_ACCEPT_CON && command->length >= sizeof(hci_accept_con_cp)) {
        const hci_accept_con_cp *request = (const void *)data;
        Remote *remote = ByAddress(&request->bdaddr);
        if (!remote)
            return false;
        StartVirtualConnection(remote, request->role);
        return true;
    }
    if (opcode == HCI_CMD_REJECT_CON && command->length >= sizeof(hci_reject_con_cp)) {
        const hci_reject_con_cp *request = (const void *)data;
        Remote *remote = ByAddress(&request->bdaddr);
        if (!remote)
            return false;
        inject_hci_event_command_status(opcode);
        Restart(remote, "wii rejected\n");
        return true;
    }
    if (opcode == HCI_CMD_REMOTE_NAME_REQ && command->length >= sizeof(hci_remote_name_req_cp)) {
        const hci_remote_name_req_cp *request = (const void *)data;
        Remote *remote = ByAddress(&request->bdaddr);
        if (!remote)
            return false;
        inject_hci_event_command_status(opcode);
        inject_hci_event_remote_name_req_compl(0, &remote->address, "Nintendo RVL-CNT-01");
        return true;
    }

    uint16_t handle = 0xffff;
    if (command->length >= 2) {
        memcpy(&handle, data, 2); // params sit at byte 3
        handle = le16toh(handle);
    }
    Remote *remote = ByHandle(handle);
    if (!remote)
        return false;

    switch (opcode) {
    case HCI_CMD_DISCONNECT:
        inject_hci_event_command_status(opcode);
        Disconnect(remote);
        return true;
    case HCI_CMD_CHANGE_CON_PACKET_TYPE: {
        if (command->length < sizeof(hci_change_con_pkt_type_cp))
            return true;
        const hci_change_con_pkt_type_cp *change = (const void *)data;
        inject_hci_event_command_status(opcode);
        inject_hci_event_con_pkt_type_changed(
            remote->handle, le16toh(change->pkt_type));
        return true;
    }
    case HCI_CMD_AUTH_REQ:
        inject_hci_event_command_status(opcode);
        inject_hci_event_auth_compl(0, remote->handle);
        return true;
    case HCI_CMD_READ_REMOTE_FEATURES:
        inject_hci_event_command_status(opcode);
        inject_hci_event_read_remote_features_compl(remote->handle, WIIMOTE_REMOTE_FEATURES);
        return true;
    case HCI_CMD_READ_REMOTE_VER_INFO:
        inject_hci_event_command_status(opcode);
        inject_hci_event_read_remote_ver_info_compl(
            remote->handle, WIIMOTE_LMP_VERSION, WIIMOTE_MANUFACTURER_ID,
            WIIMOTE_LMP_SUBVERSION);
        return true;
    case HCI_CMD_READ_CLOCK_OFFSET:
        inject_hci_event_command_status(opcode);
        inject_hci_event_read_clock_offset_compl(remote->handle, 0x3818);
        return true;
    case HCI_CMD_SNIFF_MODE:
        inject_hci_event_command_status(opcode);
        inject_hci_event_mode_change(remote->handle, 2, 0x0010);
        return true;
    case HCI_CMD_WRITE_LINK_SUPERVISION_TIMEOUT: {
        hci_write_link_supervision_timeout_rp reply;
        reply.status = 0;
        reply.con_handle = htole16(remote->handle);
        inject_hci_event_command_compl(opcode, &reply, sizeof(reply));
        return true;
    }
    case HCI_CMD_WRITE_LINK_POLICY_SETTINGS:
        inject_hci_event_command_status(opcode);
        return true;
    default:
        inject_hci_event_command_status(opcode);
        return true;
    }
}
