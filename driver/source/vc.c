#include "vc.h"

#include "drc_pad.h"
#include "driver.h"
#include "events.h"
#include "files.h"
#include "pad_usb.h"
#include "pro2_log.h"
#include "utils.h"
#include "vwii_virtual.h"

// the ios inside a wii vc title, nintendo's bluetooth module
#define DRC_CALLBACK 0x138bb068
#define DRC_STATE    0x138ba004
#define DRC_ON       0x138bd770
#define APD_ACTIVE   0x138bd570

extern u32 DRIVER_CODE[], __code_end[], __data_start[], __data_end[], __bss_end[];

static u16 s_events;
static u16 s_messages;

u16 vc_count_event(void)
{
    return s_events++;
}

void vc_count_message(void)
{
    s_messages++;
}

static void drc_callback(int result)
{
    drc_pad_sample(result, (const u8 *)DRC_STATE);
}

// checksum of our code
static u32 vc_code_sum(void)
{
    u32 sum = 0;
    for (const u32 *p = DRIVER_CODE; p < __code_end; ++p)
        sum = (sum << 1 | sum >> 31) ^ *p;
    return sum;
}

static bool vc_log_now(void)
{
    static const u16 at[] = {50, 150, 300, 400, 450, 500, 600, 700, 800, 1000, 1500, 2000, 4000, 8000};
    for (u32 i = 0; i < ARRAY_SIZE(at); ++i) {
        if (g_ticks == at[i])
            return true;
    }
    // every 30 s for the first 5 minutes
    return g_ticks > 8000 && g_ticks <= 30000 && g_ticks % 3000 == 0;
}

// status line on a clock
void vc_tick(void)
{
    // no auto power down while a pad is in use
    if (vwii_virtual_take_activity())
        *(volatile u8 *)APD_ACTIVE = 1;
    // only injects with gamepad support
    if (g_ticks == 300 && *(volatile u32 *)DRC_ON)
        *(void (*volatile *)(int))DRC_CALLBACK = drc_callback;
    if (g_ticks == 60)
        files_ask_read();
    if (vc_log_now()) {
        log_time("up drc ");
        p2log_hex(*(volatile u32 *)DRC_ON, 1);
        p2log(" ev ");
        p2log_hex(s_events, 4);
        p2log(" quiet ");
        p2log_hex(pad_usb_quiet_ticks(), 2);
        p2log(" msg ");
        p2log_hex(s_messages, 4);
        p2log(usb_event_read_out() ? " i" : " -");
        p2log(usb_acl_read_out() ? "b sum " : "- sum ");
        p2log_hex(vc_code_sum(), 8);
        p2log(files_ready() ? " files" : "");
        p2log(" rumble ");
        p2log_hex(vwii_virtual_rumbles, 4);
        p2log(" sound ");
        p2log_hex(vwii_virtual_sounds, 4);
        p2log(pad_usb_start_wanted() ? " wanted\n" : "\n");
        p2log_flush();
    }
}

// a game start resets the kernel from a packed copy without us
// runs right before that, mmu off, words only
#define PHDRS        0x138f0000u
#define STOCK_PHDRS  64u
#define NOTE_SIZE    0x32cu
#define KERNEL_ENTER 0xffff1bc0

static volatile u32 s_boots;

__attribute__((used, noinline)) void pro2vwii_vc_relaunch(u32 entry)
{
    volatile u32 *ph = (volatile u32 *)PHDRS;
    volatile u32 *end = ph + STOCK_PHDRS * 8;
    const u32 code = (u32)DRIVER_CODE, data = (u32)__data_start;
    const u32 boots = s_boots + 1;

    if (ph[0] == 6 && ph[4] == STOCK_PHDRS * 32 && ph[8] == 4 && ph[12] == NOTE_SIZE) {
        // note moves up, two more headers
        for (u32 i = NOTE_SIZE / 4; i--;)
            end[16 + i] = end[i];
        ph[4] += 64;
        ph[5] += 64;
        ph[8 + 2] += 64;
        ph[8 + 3] += 64;
        ph[16 + 4] += 64;
        for (u32 i = 0; i < 2; i++) {
            u32 at = i ? data : code;
            u32 size = i ? (u32)__bss_end - data : (u32)__code_end - code + ((u32)__data_end - data);

            end[i * 8 + 0] = 1;
            end[i * 8 + 1] = 0;
            end[i * 8 + 2] = at;
            end[i * 8 + 3] = at;
            end[i * 8 + 4] = size;
            end[i * 8 + 5] = size;
            end[i * 8 + 6] = i ? 0x00f00006 : 0x00f00005;
            end[i * 8 + 7] = 4;
        }
    }

    // clean .data sits behind the code
    volatile u32 *to = __data_start;
    for (const volatile u32 *from = __code_end; to < __data_end;)
        *to++ = *from++;
    while (to < __bss_end)
        *to++ = 0;
    s_boots = boots;

    ((void (*)(u32))KERNEL_ENTER)(entry);
}

u32 vc_boots(void)
{
    return s_boots;
}
