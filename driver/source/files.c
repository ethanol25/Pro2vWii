#include "files.h"

#include <string.h>

#include "ble_host.h"
#include "classic_pads.h"
#include "conf.h"
#include "driver.h"
#include "pro2_log.h"
#include "syscalls.h"
#include "utils.h"
#include "vwii_virtual.h"
#include "wupc_bridge.h"

// from the plugin, addresses as on air
//   p2vwii.keys  P2K1 + 33 bytes each: addr, type, key, rand, ediv
//   p2vwii.map   P2M1 + 78 bytes each: addr, 18 pro button masks (be)
//   p2vwii.pads  P2D1 + 23 bytes each: addr, type, key (0 = none)
//                P2D2 = classic controller, not pro
#define KEY_ENTRY 33
#define MAP_ENTRY (6 + BLOOPAIR_XBOX_BUTTONS * 4)
#define PAD_ENTRY 23

static u8 s_bonds[4 + 4 * KEY_ENTRY] ATTRIBUTE_ALIGN(32);
static u8 s_maps[4 + 4 * MAP_ENTRY] ATTRIBUTE_ALIGN(32);
static u8 s_pads[4 + CLASSIC_BONDS_MAX * PAD_ENTRY] ATTRIBUTE_ALIGN(32);
static u8 s_conf[CONF_SIZE] ATTRIBUTE_ALIGN(32);
static s32 s_maps_size;

static s32 read_file(const char *path, void *buf, u32 size)
{
    s32 fd = os_open(path, IOS_OPEN_READ);
    if (fd < 0)
        return fd;
    s32 n = os_read(fd, buf, size);
    os_close(fd);
    return n;
}

#ifdef PRO2VWII_VC
// nand thread
#define ASK_LOG  1
#define ASK_READ 2

static int s_queue = -1;
static void *s_queue_data[4];
static u8 s_stack[0x800] ATTRIBUTE_ALIGN(32);
static volatile bool s_ready;
static s32 s_conf_size, s_bonds_size, s_pads_size;

static int files_main(void *arg)
{
    void *what;
    UNUSED(arg);
    while (os_message_queue_receive(s_queue, &what, IOS_MESSAGE_BLOCK) == IOS_OK) {
        if ((u32)what == ASK_LOG) {
            p2log_write();
        } else if (!s_ready) {
            s_conf_size = read_file("/shared2/sys/SYSCONF", s_conf, sizeof(s_conf));
            s_bonds_size = read_file("/shared2/p2vwii.keys", s_bonds, sizeof(s_bonds));
            s_maps_size = read_file("/shared2/p2vwii.map", s_maps, sizeof(s_maps));
            s_pads_size = read_file("/shared2/p2vwii.pads", s_pads, sizeof(s_pads));
            s_ready = true;
        }
    }
    return 0;
}

static void ask(u32 what)
{
    if (s_queue >= 0)
        os_message_queue_send(s_queue, (void *)what, IOS_MESSAGE_NOBLOCK);
}

void files_ask_read(void)
{
    ask(ASK_READ);
}

// nand writes: first 10 s, once at 3 min
void files_ask_log(void)
{
    if (g_ticks <= 1000 || g_ticks == 18000)
        ask(ASK_LOG);
}

bool files_ready(void)
{
    return s_ready;
}

void files_start(void)
{
    s_queue = os_message_queue_create(s_queue_data, ARRAY_SIZE(s_queue_data));
    s32 thread = os_thread_create(files_main, NULL, s_stack + sizeof(s_stack),
                                  sizeof(s_stack), 0x50, 0);
    p2log("files ");
    p2log_hex((u32)s_queue, 8);
    p2log(" ");
    p2log_hex((u32)thread, 8);
    p2log("\n");
    if (thread >= 0)
        os_thread_continue(thread);
}
#endif

static void load_button_maps(void)
{
#ifndef PRO2VWII_VC
    s_maps_size = read_file("/shared2/p2vwii.map", s_maps, sizeof(s_maps));
#endif
    if (s_maps_size < 4 || memcmp(s_maps, "P2M1", 4) != 0)
        s_maps_size = 0;
    p2log("maps ");
    p2log_hex((u32)s_maps_size, 4);
    p2log("\n");
}

bool files_button_map(const u8 *address, u32 map[BLOOPAIR_XBOX_BUTTONS])
{
    for (s32 off = 4; off + MAP_ENTRY <= s_maps_size; off += MAP_ENTRY) {
        const u8 *e = s_maps + off;
        if (memcmp(e, address, 6) != 0)
            continue;
        e += 6;
        for (int i = 0; i < BLOOPAIR_XBOX_BUTTONS; ++i, e += 4)
            map[i] = (u32)e[0] << 24 | (u32)e[1] << 16 | (u32)e[2] << 8 | e[3];
        return true;
    }
    return false;
}

static void load_bonds(void)
{
    ble_host_clear_bonds();
#ifdef PRO2VWII_VC
    s32 n = s_bonds_size;
#else
    s32 n = read_file("/shared2/p2vwii.keys", s_bonds, sizeof(s_bonds));
#endif
    p2log("keys ");
    p2log_hex((u32)n, 8);
    p2log("\n");
    if (n < 4 || memcmp(s_bonds, "P2K1", 4) != 0)
        return;
    for (s32 off = 4; off + KEY_ENTRY <= n; off += KEY_ENTRY) {
        const u8 *e = s_bonds + off;
        ble_host_add_bond(e, e[6], e + 7, e + 23, e + 31);
        p2log(" bond ");
        p2log_bytes(e, 6);
        p2log("\n");
    }
}

static void load_other_pads(void)
{
    static const u8 none[16];
    classic_pads_clear_bonds();
#ifdef PRO2VWII_VC
    s32 n = s_pads_size;
#else
    s32 n = read_file("/shared2/p2vwii.pads", s_pads, sizeof(s_pads));
#endif
    p2log("pads ");
    p2log_hex((u32)n, 8);
    p2log("\n");
    if (n < 4 || memcmp(s_pads, "P2D", 3) != 0)
        return;
    for (s32 off = 4; off + PAD_ENTRY <= n; off += PAD_ENTRY) {
        const u8 *e = s_pads + off;
        classic_pads_add_bond(e, e[6], memcmp(e + 7, none, 16) ? e + 7 : NULL);
        p2log(" pad ");
        p2log_bytes(e, 7);
        p2log("\n");
    }
}

bool files_classic_pro(void)
{
    return s_pads[3] != '2';
}

void files_load_pads(void)
{
    load_bonds();
    load_button_maps();
    load_other_pads();
}

static u8 s_sensor_bar;

bool files_sensor_bar_on_top(void)
{
    return s_sensor_bar == 1;
}

// SYSCONF is read only
static void learn_remotes(void)
{
    static struct conf_pads_setting conf_pads;
    bdaddr_t bdaddr;

    conf_get(s_conf, "BT.BAR", &s_sensor_bar, 1);
    if (conf_get(s_conf, "BT.DINF", &conf_pads, sizeof(conf_pads)) != sizeof(conf_pads))
        return;
    p2log("dinf ");
    p2log_hex(conf_pads.num_registered, 2);
    p2log("\n");
    vwii_virtual_clear_addresses();
    for (int i = 0; i < conf_pads.num_registered && i < CONF_PAD_MAX_REGISTERED; i++) {
        const char *name = conf_pads.registered[i].name;
        baswap(&bdaddr, &conf_pads.registered[i].bdaddr);
        p2log(" ");
        p2log_bytes((const u8 *)&conf_pads.registered[i].bdaddr, 6);
        p2log(" ");
        p2log_hex((u8)name[19], 2);
        p2log_hex((u8)name[20], 2);
        p2log_hex((u8)name[21], 2);
        p2log("\n");
        if (name[19] == '-' && name[20] == 'U' && name[21] == 'C')
            wupc_bridge_remember_paired(&bdaddr);
        else if (name[19] == '-' && name[20] == 'X' && name[21] == 'B')
            wupc_bridge_remember_paired_xbox(&bdaddr);
        else if (memcmp(name, "Nintendo RVL-CNT-01", 19) == 0)
            vwii_virtual_add_address(&bdaddr);
    }
}

void files_load_pairings(void)
{
    static bool done;
#ifdef PRO2VWII_VC
    if (done || !s_ready)
        return;
    int ret = s_conf_size;
#else
    if (done)
        return;
    int ret = read_file("/shared2/sys/SYSCONF", s_conf, sizeof(s_conf));
#endif
    done = ret == CONF_SIZE;
    p2log("sysconf ");
    p2log_hex((u32)ret, 8);
    p2log("\n");
    if (ret == CONF_SIZE)
        learn_remotes();
    p2log_flush();
}
