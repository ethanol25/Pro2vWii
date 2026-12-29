#include <string.h>

#include "ble_pads.h"
#include "classic_pads.h"
#include "driver.h"
#include "drc_pad.h"
#include "events.h"
#include "files.h"
#include "hci.h"
#include "hci_state.h"
#include "injmessage.h"
#include "ipc.h"
#include "pad_usb.h"
#include "pro2_log.h"
#include "reload.h"
#include "syscalls.h"
#include "usb.h"
#include "utils.h"
#include "vc.h"
#include "vwii_virtual.h"
#include "wupc_bridge.h"

// hooks in nintendo's bluetooth usb module (oh1)
// every message between the wii and the chip

// IOS_RegisterResourceManager of the module
#ifdef PRO2VWII_VC
#define OH1_REGISTER 0x138b738c
// auto power down, every 5 s
#define OH1_APD_TICK 0xaaaaaaaa
#else
#define OH1_REGISTER 0x138b3714
#endif
#define OH1_TIMER 0xcafef00d

#define READ_SIZE 4096

int orig_msg_queueid;
u16 g_ticks;

// the wii's empty buffers wait here
// filled with real or made up data
typedef struct {
    // spare data, spare buffers
    void *ready_data[16];
    ipcmessage *wanted_data[16];
    int ready;
    int wanted;
    unsigned waiting;
    // our read is with the module
    bool out;
    u8 endpoint;
    u16 length ATTRIBUTE_ALIGN(32);
    ioctlv vectors[3] ATTRIBUTE_ALIGN(32);
    // unaligned reads fault
    ipcmessage msg ATTRIBUTE_ALIGN(32);
    u8 data[READ_SIZE] ATTRIBUTE_ALIGN(32);
} Pipe;

static Pipe s_events;
static Pipe s_acl;
static int s_tick_message;

#ifdef PRO2VWII_VC
bool usb_event_read_out(void)
{
    return s_events.out;
}

bool usb_acl_read_out(void)
{
    return s_acl.out;
}
#endif

static int pipe_init(Pipe *pipe, u32 command, u8 endpoint, int depth)
{
    pipe->ready = os_message_queue_create(pipe->ready_data, depth);
    if (pipe->ready < 0)
        return pipe->ready;
    pipe->wanted = os_message_queue_create(pipe->wanted_data, depth);
    if (pipe->wanted < 0)
        return pipe->wanted;

    pipe->endpoint = endpoint;
    pipe->vectors[0].data = &pipe->endpoint;
    pipe->vectors[0].len = sizeof(pipe->endpoint);
    pipe->vectors[1].data = &pipe->length;
    pipe->vectors[1].len = sizeof(pipe->length);
    pipe->vectors[2].data = pipe->data;
    pipe->vectors[2].len = sizeof(pipe->data);
    pipe->msg.command = IOS_IOCTLV;
    pipe->msg.ioctlv.command = command;
    pipe->msg.ioctlv.num_in = 2;
    pipe->msg.ioctlv.num_io = 1;
    pipe->msg.ioctlv.vector = pipe->vectors;
    return IOS_OK;
}

// queues only work in their own thread
static void start_once(void)
{
    static bool done;
    if (done)
        return;
    if (pipe_init(&s_events, USBV0_IOCTLV_INTRMSG, EP_HCI_EVENT, 8) < 0 ||
        pipe_init(&s_acl, USBV0_IOCTLV_BLKMSG, EP_ACL_DATA_IN, 16) < 0)
        return;

    injmessage_init_heap();
    hci_state_reset();
    pad_usb_init();
#ifdef PRO2VWII_VC
    files_start();
#endif
    os_create_timer(10000, 10000, orig_msg_queueid, (u32)&s_tick_message);
    done = true;
}

// fills a wii buffer and returns it
static int fill(ipcmessage *buffer, void *ready)
{
    const ioctlv *to = &buffer->ioctlv.vector[2];
    const bool injected = is_message_injected(ready);
    const void *data;
    int size;

    if (injected) {
        data = ((injmessage *)ready)->data;
        size = ((injmessage *)ready)->size;
    } else {
        // below 0 = error
        data = ((ipcmessage *)ready)->ioctlv.vector[2].data;
        size = ((ipcmessage *)ready)->result;
    }
    if (size > (int)to->len) {
        size = IOS_EINVAL;
    } else if (size > 0) {
        memcpy(to->data, data, size);
        os_sync_after_write(to->data, size);
    }
    if (injected)
        injmessage_free(ready);
    return os_message_queue_ack(buffer, size);
}

// true = send our own read now
static bool pipe_wants(Pipe *pipe, ipcmessage *buffer, u16 size, int *ret)
{
    void *ready;

    if (os_message_queue_receive(pipe->ready, &ready, IOS_MESSAGE_NOBLOCK) == IOS_OK) {
        --pipe->waiting;
        *ret = fill(buffer, ready);
        return false;
    }
    *ret = os_message_queue_send(pipe->wanted, buffer, IOS_MESSAGE_NOBLOCK);
    if (*ret != IOS_OK || pipe->out)
        return false;

    if (size > READ_SIZE)
        size = READ_SIZE;
    pipe->length = size;
    pipe->vectors[2].len = size;
    pipe->msg.fd = buffer->fd;
    os_sync_before_read(pipe->data, size);
    pipe->out = true;
    return true;
}

static int pipe_give(Pipe *pipe, void *ready)
{
    ipcmessage *buffer;

    if (os_message_queue_receive(pipe->wanted, &buffer, IOS_MESSAGE_NOBLOCK) == IOS_OK)
        return fill(buffer, ready);
    const int ret = os_message_queue_send(pipe->ready, ready, IOS_MESSAGE_NOBLOCK);
    if (ret == IOS_OK)
        ++pipe->waiting;
    return ret;
}

// ours, read again
static bool pipe_read_again(Pipe *pipe)
{
    pipe->out = os_message_queue_send(orig_msg_queueid, &pipe->msg, IOS_MESSAGE_NOBLOCK) == IOS_OK;
    return pipe->out;
}

static int inject(Pipe *pipe, void *msg)
{
    const int ret = pipe_give(pipe, msg);
    if (ret != IOS_OK && is_message_injected(msg))
        injmessage_free(msg);
    return ret;
}

int inject_event_message(void *msg)
{
    return inject(&s_events, msg);
}

// the wii took them all
bool events_delivered(void)
{
    return s_events.waiting == 0;
}

// rest is for setup answers
bool acl_has_room(void)
{
    return s_acl.waiting < 4;
}

int inject_acl_message(void *msg)
{
    return inject(&s_acl, msg);
}

// writes for the old wii chip
static bool swallow_chip_write(const u8 *cmd)
{
    static const u8 ok = 0;
    const u16 opcode = (u16)(cmd[0] | cmd[1] << 8);
    if (opcode != 0xfc4c && opcode != 0xfc4f)
        return false;
    p2log("dropped\n");
    inject_hci_event_command_compl(opcode, &ok, 1);
    return true;
}

// false = we answered it
static bool wii_command(ipcmessage *msg, ioctlv *vector)
{
    const u16 size = le16toh(*(u16 *)vector[4].data);
    u8 *cmd = vector[6].data;
    bool forward = true;

    if (size < sizeof(hci_cmd_hdr_t) || size > vector[6].len)
        return true;
    // le events have to stay on
    if (size >= 11 && le16toh(*(u16 *)cmd) == HCI_CMD_SET_EVENT_MASK && cmd[2] == 8) {
        cmd[10] |= 0x20;
        os_sync_after_write(cmd, size);
    }
    events_host_command(cmd, size);
    if (size >= sizeof(hci_cmd_hdr_t) + cmd[2] &&
        (swallow_chip_write(cmd) || vwii_virtual_hci_command((hci_cmd_hdr_t *)cmd)))
        forward = false;
    else
        hci_state_handle_hci_cmd_from_host(cmd, size);
    if (forward)
        pad_usb_watch_command(msg, vector);
    return forward;
}

static bool wii_acl(const ioctlv *vector)
{
    const u16 size = *(u16 *)vector[1].data;
    hci_acldata_hdr_t *acl = vector[2].data;
    bool forward = true;

    if (size < sizeof(*acl) || size > vector[2].len)
        return true;
    if (le16toh(acl->length) <= size - sizeof(*acl) &&
        vwii_virtual_acl_output(HCI_CON_HANDLE(le16toh(acl->con_handle)), acl))
        return false;
    hci_state_handle_acl_data_out_request_from_host(acl, size, &forward);
    return forward;
}

// request for the module, NULL = none
static ipcmessage *wii_request(ipcmessage *msg, int *ret)
{
    ioctlv *vector = msg->ioctlv.vector;
    const u32 in = msg->ioctlv.num_in, io = msg->ioctlv.num_io, cmd = msg->ioctlv.command;
    const bool command = cmd == USBV0_IOCTLV_CTRLMSG;

    if (msg->command != IOS_IOCTLV)
        return msg;
    *ret = 0;
    if (!vector || in > 16 || io > 16 || in + io > 16 || cmd > USBV0_IOCTLV_INTRMSG)
        return msg;
    for (u32 i = 0; i < in + io; ++i) {
        if (vector[i].len && !vector[i].data)
            return msg;
    }
    if (command ? in + io < 7 || vector[1].len < 1 || vector[4].len < 2 || vector[6].len < 3
                : in + io < 3 || vector[0].len < 1 || vector[1].len < 2)
        return msg;
    // kernel cleared the cache already

    if (command) {
        if (*(u8 *)vector[1].data != EP_HCI_CTRL || wii_command(msg, vector))
            return msg;
        *ret = os_message_queue_ack(msg, le16toh(*(u16 *)vector[4].data));
        return NULL;
    }

    const u8 endpoint = *(u8 *)vector[0].data;
    const u16 size = *(u16 *)vector[1].data;
    if (cmd == USBV0_IOCTLV_BLKMSG && endpoint == EP_ACL_DATA_OUT) {
        if (wii_acl(vector))
            return msg;
        *ret = os_message_queue_ack(msg, size);
        return NULL;
    }
    Pipe *pipe = cmd == USBV0_IOCTLV_BLKMSG && endpoint == EP_ACL_DATA_IN ? &s_acl
               : cmd == USBV0_IOCTLV_INTRMSG && endpoint == EP_HCI_EVENT  ? &s_events : NULL;
    if (!pipe)
        return msg;
    return pipe_wants(pipe, msg, size, ret) ? &pipe->msg : NULL;
}

static void tick(void)
{
    g_ticks++;
    pad_usb_try_start();
    ble_pads_tick();
    classic_pads_tick();
#ifdef PRO2VWII_VC
    drc_pad_tick();
    vc_tick();
#endif
    vwii_virtual_tick();
    events_tick();
}

// straight to the module
static bool for_module(u32 message)
{
#ifdef PRO2VWII_VC
    // small ones = gamepad mode
    if (message == OH1_APD_TICK || message < 0x100)
        return true;
#endif
    return message == OH1_TIMER || message == (u32)&s_events.msg || message == (u32)&s_acl.msg ||
           pad_usb_owns((void *)message);
}

__attribute__((used)) int OH1_IOS_ReceiveMessage_hook(int queueid, ipcmessage **ret_msg, u32 flags)
{
    int ret;
    u32 message;

    if (queueid != orig_msg_queueid)
        return os_message_queue_receive(queueid, (void *)ret_msg, flags);

    start_once();
    while ((ret = os_message_queue_receive(queueid, &message, flags)) == IOS_OK) {
        if (message == (u32)&s_tick_message) {
            tick();
            continue;
        }
        if (for_module(message)) {
            *ret_msg = (ipcmessage *)message;
            break;
        }
#ifdef PRO2VWII_VC
        vc_count_message();
        events_vc_request((ipcmessage *)message);
#endif
        *ret_msg = wii_request((ipcmessage *)message, &ret);
        if (*ret_msg)
            break;
    }
    return ret;
}

// true = one of ours
static bool chip_event(u8 *event, int *size)
{
    events_from_chip(event, *size);

    const BleHost *searching = ble_pads_active();
    const bool scanning = searching && searching->state == BLE_HOST_SCANNING;
    const bool ours = ble_pads_hci_event(event, *size) || classic_pads_hci_event(event, *size);
    // how the pad calls
    if (scanning && searching->state == BLE_HOST_SCAN_DISABLE)
        log_packet("V", event, *size, 24);
    if (ours && pipe_read_again(&s_events))
        return true;

    if (event[0] == HCI_EVENT_NUM_COMPL_PKTS && *size >= 3 && event[1] + 2 <= *size) {
        *size = event[1] + 2;
        os_sync_after_write(event, *size);
    }
    hci_state_handle_hci_event_from_controller(event, *size);
    return false;
}

static bool chip_acl(u8 *packet, int *size)
{
    events_acl_from_chip(packet, *size);
    if ((ble_pads_acl_input(packet, *size) || classic_pads_acl_input(packet, *size)) &&
        pipe_read_again(&s_acl))
        return true;
    *size = hci_state_handle_acl_data_in_response_from_controller(packet, *size);
    return false;
}

// the module is done with a message
__attribute__((used)) int OH1_IOS_ResourceReply_hook(ipcmessage *msg, int size)
{
    if (pad_usb_owns(msg)) {
        pad_usb_reply(msg);
        return IOS_OK;
    }
    Pipe *pipe = msg == &s_events.msg ? &s_events : msg == &s_acl.msg ? &s_acl : NULL;
    if (!pipe)
        return os_message_queue_ack(msg, size);

    pipe->out = false;
    if (size > 0 && (pipe == &s_events ? chip_event(pipe->data, &size) : chip_acl(pipe->data, &size)))
        return IOS_OK;
    msg->result = size;
    return pipe_give(pipe, msg);
}

// replaces IOS_RegisterResourceManager
__attribute__((used)) s32 pro2vwii_oh1_bootstrap(const char *name, s32 queue)
{
    static bool ran;
    const s32 ret = ((s32 (*)(const char *, s32))(OH1_REGISTER | 1))(name, queue);
    if (ret < 0 || ran)
        return ret;

    ran = true;
    orig_msg_queueid = queue;
#ifdef PRO2VWII_VC
    p2log_boot(vc_boots());
    p2log("pro2vwii vc boot ");
    p2log_hex(vc_boots(), 2);
    p2log("\n");
#else
    p2log_boot(reload_count());
    p2log("pro2vwii boot ");
    p2log_hex(reload_count(), 2);
    p2log("\n");
#endif
    wupc_bridge_init();
    return ret;
}
