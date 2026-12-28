#include "pad_usb.h"

#include <string.h>

#include "ble_pads.h"
#include "bloopair_compat.h"
#include "classic_pads.h"
#include "driver.h"
#include "events.h"
#include "files.h"
#include "hci.h"
#include "pad_device.h"
#include "pro2_log.h"
#include "syscalls.h"
#include "usb.h"
#include "utils.h"
#include "vwii_virtual.h"

// our commands and packets to the bluetooth chip
// one of each at a time
static u8 s_ctrl_setup[6][32] ATTRIBUTE_ALIGN(32);
static u8 s_ctrl_data[64] ATTRIBUTE_ALIGN(32);
static ioctlv s_ctrl_vectors[7] ATTRIBUTE_ALIGN(32);
static ipcmessage s_ctrl_msg ATTRIBUTE_ALIGN(32);
static bool s_ctrl_busy;

static u8 s_acl_endpoint ATTRIBUTE_ALIGN(32) = EP_ACL_DATA_OUT;
static u16 s_acl_length ATTRIBUTE_ALIGN(32);
static u8 s_acl_data[128] ATTRIBUTE_ALIGN(32);
static ioctlv s_acl_vectors[3] ATTRIBUTE_ALIGN(32);
static ipcmessage s_acl_msg ATTRIBUTE_ALIGN(32);
static bool s_acl_busy;

static u32 s_usb_fd;
static bool s_ready;
static BloopairReportBuffer s_last_input[BLE_PADS_MAX];

// wii menu resets 4 times, up to 1.2 s apart
#ifdef PRO2VWII_VC
#define RESET_WAIT 30
#else
#define RESET_WAIT 200
#endif
static u16 s_reset_ticks;
static u16 s_quiet_ticks;
static bool s_start_wanted;
static bool s_started;

bool pad_usb_owns(const void *message)
{
    return message == &s_ctrl_msg || message == &s_acl_msg;
}

void pad_usb_reply(const void *message)
{
    if (message == &s_ctrl_msg)
        s_ctrl_busy = false;
    else if (message == &s_acl_msg)
        s_acl_busy = false;
}

#ifdef PRO2VWII_VC
bool pad_usb_started(void)
{
    return s_started;
}

bool pad_usb_start_wanted(void)
{
    return s_start_wanted;
}

u16 pad_usb_quiet_ticks(void)
{
    return s_quiet_ticks;
}
#endif

static bool send_command(u16 opcode, const u8 *params, u8 length)
{
    if (!s_ready || s_ctrl_busy || length > sizeof(s_ctrl_data) - 3)
        return false;
    s_ctrl_data[0] = (u8)opcode;
    s_ctrl_data[1] = (u8)(opcode >> 8);
    s_ctrl_data[2] = length;
    if (length)
        memcpy(s_ctrl_data + 3, params, length);

    *(u16 *)s_ctrl_setup[4] = htole16((u16)length + 3);
    s_ctrl_vectors[6].len = (u16)length + 3;
    s_ctrl_msg.fd = s_usb_fd;
    os_sync_after_write(s_ctrl_data, length + 3);
    os_sync_after_write(s_ctrl_setup, sizeof(s_ctrl_setup));
    os_sync_after_write(s_ctrl_vectors, sizeof(s_ctrl_vectors));
    s_ctrl_busy = true;
    if (os_message_queue_send(orig_msg_queueid, &s_ctrl_msg, IOS_MESSAGE_NOBLOCK) != IOS_OK) {
        s_ctrl_busy = false;
        return false;
    }
    return true;
}

static bool send_acl(u16 handle, u16 cid, const u8 *att, u16 length)
{
    if (!s_ready || s_acl_busy || length > sizeof(s_acl_data) - 8)
        return false;
    u16 acl_length = length + 4;
    *(u16 *)s_acl_data = htole16(0x2000 | (handle & 0x0fff));
    *(u16 *)(s_acl_data + 2) = htole16(acl_length);
    *(u16 *)(s_acl_data + 4) = htole16(length);
    *(u16 *)(s_acl_data + 6) = htole16(cid);
    memcpy(s_acl_data + 8, att, length);
    s_acl_length = acl_length + 4;
    s_acl_vectors[2].len = s_acl_length;
    s_acl_msg.fd = s_usb_fd;
    os_sync_after_write(s_acl_data, s_acl_length);
    os_sync_after_write(&s_acl_length, sizeof(s_acl_length));
    os_sync_after_write(s_acl_vectors, sizeof(s_acl_vectors));
    s_acl_busy = true;
    if (os_message_queue_send(orig_msg_queueid, &s_acl_msg, IOS_MESSAGE_NOBLOCK) != IOS_OK) {
        s_acl_busy = false;
        return false;
    }
    return true;
}

static void show_input(unsigned pad, const u8 *address, const BloopairReportBuffer *input)
{
    u32 map[BLOOPAIR_XBOX_BUTTONS];
    BloopairReportBuffer mapped = *input;
    if (files_button_map(address, map))
        bloopair_compat_remap(input, map, &mapped);
    vwii_virtual_set_input(pad, &mapped);
}

static void le_report(unsigned pad, const u8 *address, const u8 *packet, size_t length)
{
    BloopairReportBuffer *input = &s_last_input[pad];
    // le pads only need the type
    PadDevice device = {.type = classic_pads_type(address), .input = *input};
    if (!pad_device_input(&device, packet, length))
        return;
    *input = device.input;
    show_input(pad, address, input);
}

static void classic_report(const u8 *address, const BloopairReportBuffer *input)
{
    int pad = ble_pads_number(address);
    if (pad >= 0)
        show_input(pad, address, input);
}

static void classic_lost(const u8 *address)
{
    int pad = ble_pads_number(address);
    if (pad >= 0)
        vwii_virtual_disconnect(pad);
}

void pad_usb_init(void)
{
    const BlePadsCallbacks callbacks = {
        send_command, send_acl, le_report, vwii_virtual_disconnect,
        classic_pads_linked, vwii_virtual_rumble
    };
    const ClassicPadsCallbacks classic = {
        ble_pads_command, ble_pads_acl, ble_pads_number, classic_report, classic_lost,
        vwii_virtual_rumble
    };
    ble_pads_init(&callbacks);
    classic_pads_init(&classic);
    memset(s_last_input, 0, sizeof(s_last_input));
    vwii_virtual_init();

    memset(&s_ctrl_msg, 0, sizeof(s_ctrl_msg));
    s_ctrl_msg.command = IOS_IOCTLV;
    s_ctrl_msg.ioctlv.command = USBV0_IOCTLV_CTRLMSG;
    s_ctrl_msg.ioctlv.vector = s_ctrl_vectors;

    memset(&s_acl_msg, 0, sizeof(s_acl_msg));
    s_acl_msg.command = IOS_IOCTLV;
    s_acl_msg.ioctlv.command = USBV0_IOCTLV_BLKMSG;
    s_acl_msg.ioctlv.num_in = 2;
    s_acl_msg.ioctlv.num_io = 1;
    s_acl_msg.ioctlv.vector = s_acl_vectors;
    s_acl_vectors[0].data = &s_acl_endpoint;
    s_acl_vectors[0].len = 1;
    s_acl_vectors[1].data = &s_acl_length;
    s_acl_vectors[1].len = 2;
    s_acl_vectors[2].data = s_acl_data;
    s_acl_vectors[2].len = 0;
}

void pad_usb_watch_command(ipcmessage *request, ioctlv *vectors)
{
    if (request->ioctlv.num_in + request->ioctlv.num_io != 7 ||
        vectors[6].len < 3 || vectors[6].len > 128 ||
        !vectors[6].data || vectors[4].len < 2 || !vectors[4].data)
        return;

    for (int i = 0; i < 6; i++) {
        if (!vectors[i].data || vectors[i].len > sizeof(s_ctrl_setup[i]))
            return;
    }

    for (int i = 0; i < 6; i++) {
        memcpy(s_ctrl_setup[i], vectors[i].data, vectors[i].len);
        s_ctrl_vectors[i].data = s_ctrl_setup[i];
        s_ctrl_vectors[i].len = vectors[i].len;
    }
    s_ctrl_vectors[6].data = s_ctrl_data;
    s_ctrl_vectors[6].len = 0;
    s_ctrl_msg.ioctlv.num_in = request->ioctlv.num_in;
    s_ctrl_msg.ioctlv.num_io = request->ioctlv.num_io;
    s_usb_fd = request->fd;
    s_ready = true;
    u16 opcode = le16toh(*(u16 *)vectors[6].data);
    s_quiet_ticks = 0;
    if (opcode == HCI_CMD_RESET) {
        // chip forgets scan, mask, links
        ble_host_set_event_mask(NULL);
        ble_pads_reset();
        classic_pads_reset();
        s_started = false;
        vwii_virtual_init();
        s_start_wanted = false;
        s_reset_ticks = RESET_WAIT;
        log_time("reset\n");
    } else if (opcode == HCI_CMD_SET_EVENT_MASK && vectors[6].len >= 11) {
        u8 mask[8];
        memcpy(mask, (u8 *)vectors[6].data + 3, 8);
        ble_host_set_event_mask(mask);
        p2log("mask ");
        p2log_bytes(mask, 8);
        p2log("\n");
    } else if (opcode == HCI_CMD_WRITE_SCAN_ENABLE && !s_started)
        s_start_wanted = true;
}

// after 200 ms without wii commands
void pad_usb_try_start(void)
{
    if (s_reset_ticks) {
        s_reset_ticks--;
        return;
    }
    if (s_quiet_ticks < 20) {
        s_quiet_ticks++;
        return;
    }
    if (s_started ? !ble_pads_wants_start() : !s_start_wanted)
        return;
#ifdef PRO2VWII_VC
    if (!files_ready())
        return;
#endif
    // no file access while someone plays
    if (!ble_pads_any_linked() && !classic_pads_any_linked()) {
        files_load_pairings();
        files_load_pads();
    }
    const bool classic = classic_pads_has_bonds();
    // nobody to search for
    if ((classic && !ble_host_bond_address(0)) || ble_pads_start(classic)) {
        s_started = true;
        s_start_wanted = false;
    }
}
