#include "events.h"

#include "ble_pads.h"
#include "classic_pads.h"
#include "driver.h"
#include "hci.h"
#include "pad_usb.h"
#include "pro2_log.h"
#include "syscalls.h"
#include "usb.h"
#include "vc.h"

// 10 ms units
void log_time(const char *tag)
{
    p2log_hex(g_ticks, 4);
    p2log(" ");
    p2log(tag);
}

// wii commands, no buffer credits
void events_host_command(const u8 *cmd, u32 size)
{
    static u8 count;
    u32 n = cmd[2];
    u16 opcode = (u16)(cmd[0] | cmd[1] << 8);
    if (count >= 200 || opcode == HCI_CMD_HOST_NUM_COMPL_PKTS)
        return;
    count++;
    if (n > size - 3)
        n = size - 3;
    log_time("H");
    p2log_hex(opcode, 4);
    p2log(" ");
    p2log_bytes(cmd + 3, n < 12 ? n : 12);
    p2log("\n");
}

void log_packet(const char *tag, const u8 *data, s32 size, s32 max)
{
    log_time(tag);
    p2log_bytes(data, size < max ? (u32)size : (u32)max);
    p2log("\n");
}

void events_from_chip(const u8 *ev, s32 size)
{
    // connects + everything until the pad runs
    static u8 extra;
    if ((ev[0] == 0x3e && size >= 3 && (ev[2] == 0x01 || ev[2] == 0x03 || ev[2] == 0x0a)) ||
        ev[0] == 0x08 || ev[0] == 0x05 || ev[0] == 0x30 ||
        (ble_pads_active() && ble_pads_active()->handle && extra < 150 && ++extra) ||
        // our own address, chip version
        (ev[0] == 0x0e && size >= 12 && (ev[3] == 0x09 || ev[3] == 0x01) && ev[4] == 0x10))
        log_packet("L", ev, size, 14);
#ifdef PRO2VWII_VC
    // wii's own setup
    if (vc_count_event() < 60 && !pad_usb_started())
        log_packet("V", ev, size, 8);
#endif
}

void events_acl_from_chip(const u8 *in, s32 size)
{
    static u8 count;
    // no input reports
    if (count >= 80 || !ble_pads_any_linked() || (size >= 9 && in[6] == 4 && in[8] == 0x1b))
        return;
    count++;
    log_packet("A", in, size, 20);
}

static void ble_log_state(void)
{
    static int last[BLE_PADS_MAX] = {-1, -1, -1, -1};
    static int flushes;
    for (int i = 0; i < BLE_PADS_MAX; ++i) {
        const BleHost *host = ble_pads_host(i);
        if ((int)host->state == last[i])
            continue;
        // unused ones stay quiet
        if (last[i] < 0 && host->state == BLE_HOST_IDLE)
            continue;
        last[i] = (int)host->state;
        log_time("ble");
        p2log_hex(i + 1, 1);
        p2log(" ");
        p2log_hex(host->state, 2);
        p2log(" ");
        p2log_bytes(host->peer_address, 6);
        if (host->state == BLE_HOST_FAILED) {
            p2log(" op ");
            p2log_hex(host->fail_opcode, 4);
            p2log(" st ");
            p2log_hex(host->fail_status, 2);
        }
        p2log("\n");
        if ((host->state == BLE_HOST_READY || host->state == BLE_HOST_FAILED ||
             host->state == BLE_HOST_SECURITY_REQUIRED) && flushes < 12) {
            flushes++;
            p2log_flush();
        }
    }
}

static void classic_log_state(void)
{
    static u8 last[CLASSIC_PADS_MAX];
    static u8 count;
    for (unsigned i = 0; i < CLASSIC_PADS_MAX; ++i) {
        ClassicPadInfo info;
        classic_pads_info(i, &info);
        if (info.state == last[i] || count >= 100)
            continue;
        last[i] = info.state;
        count++;
        log_time("pad");
        p2log_hex(i + 1, 1);
        p2log(" ");
        p2log_hex(info.state, 1);
        p2log(" ");
        p2log_bytes(info.address, 6);
        p2log(" type ");
        p2log_hex(info.type, 1);
        p2log(" st ");
        p2log_hex(info.fail_status, 2);
        p2log("\n");
        if (info.state == CLASSIC_READY || info.state == CLASSIC_FREE)
            p2log_flush();
    }
}

// search without a result
static void ble_log_periodic(void)
{
    static u16 ticks;
    static u8 flushes;
    static u32 last_adv;
    if (++ticks < 1000)
        return;
    ticks = 0;
    if (flushes >= 12)
        return;
    const BleHost *host = ble_pads_active();
    if (host && host->adv_count != last_adv) {
        last_adv = host->adv_count;
        p2log("adv ");
        p2log_hex(last_adv, 8);
        p2log("\n");
    }
    if (p2log_dirty()) {
        flushes++;
        p2log_flush();
    }
}

void events_tick(void)
{
    ble_log_state();
    classic_log_state();
    ble_log_periodic();
}

#ifdef PRO2VWII_VC
// opens, closes and the rare calls
void events_vc_request(const ipcmessage *msg)
{
    static u8 count;
    const bool io = msg->command == IOS_IOCTLV;
    if (count >= 60 || (io && msg->ioctlv.command <= USBV0_IOCTLV_INTRMSG))
        return;
    count++;
    log_time("M");
    p2log_hex(msg->command, 2);
    p2log(" ");
    p2log_hex(msg->fd, 8);
    p2log(" ");
    p2log_hex(io || msg->command == IOS_IOCTL ? msg->ioctlv.command : 0, 4);
    p2log("\n");
}
#endif
