#include "ble_pads.h"
#include "pad_device.h"
#include <string.h>

#define COMMAND_QUEUE 8
#define ACL_QUEUE     8
// 2 s
#define RETRY_TICKS   200
#define ANSWER_TICKS  50
// pause after a new pad
#define REST_TICKS    300
#define RUMBLE_GAP    2

typedef struct {
    BleHost host;
    bool lost;
    bool abort_sent;
    uint16_t retry_ticks;
    bool rumbling;
    uint8_t rumble_wait;
} Link;

typedef struct {
    uint8_t link;
    uint8_t length;
    uint16_t opcode;
    uint8_t data[32];
} QueuedCommand;

typedef struct {
    uint8_t link;
    uint8_t length;
    uint16_t handle;
    uint16_t cid;
    uint8_t data[32];
} QueuedAcl;

static BlePadsCallbacks s_callbacks;
static Link s_links[BLE_PADS_MAX];
// -1 = nobody searches or connects
static int s_active = -1;
static bool s_retry;
static uint16_t s_rest_ticks;
static uint8_t s_numbers[BLE_PADS_MAX][6];
static bool s_number_used[BLE_PADS_MAX];
static QueuedCommand s_commands[COMMAND_QUEUE];
static unsigned s_command_count;
static QueuedAcl s_acls[ACL_QUEUE];
static unsigned s_acl_count;
// chip takes one command at a time
static uint16_t s_sent_opcode;
static uint8_t s_sent_ticks;

static bool failed(const BleHost *host)
{
    return host->state == BLE_HOST_FAILED || host->state == BLE_HOST_SECURITY_REQUIRED;
}

static bool linked(const uint8_t address[6])
{
    for (int i = 0; i < BLE_PADS_MAX; ++i) {
        if (s_links[i].host.handle && !memcmp(s_links[i].host.peer_address, address, 6))
            return true;
    }
    return false;
}

static int number_of(const uint8_t address[6])
{
    for (int i = 0; i < BLE_PADS_MAX; ++i) {
        if (s_number_used[i] && !memcmp(s_numbers[i], address, 6))
            return i;
    }
    // free or switched off
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < BLE_PADS_MAX; ++i) {
            if (s_number_used[i] && (!pass || linked(s_numbers[i]) ||
                                     (s_callbacks.other_linked &&
                                      s_callbacks.other_linked(s_numbers[i]))))
                continue;
            s_number_used[i] = true;
            memcpy(s_numbers[i], address, 6);
            return i;
        }
    }
    return -1;
}

// 300 ms around another pad's connect
static bool held(unsigned link)
{
    return s_active >= 0 && (unsigned)s_active != link &&
        ble_host_needs_silence(&s_links[s_active].host);
}

static bool send_command(uint16_t opcode, const uint8_t *data, uint8_t length)
{
    if (s_sent_opcode || !s_callbacks.command(opcode, data, length))
        return false;
    s_sent_opcode = opcode;
    s_sent_ticks = 0;
    return true;
}

int ble_pads_number(const uint8_t address[6])
{
    return number_of(address);
}

bool ble_pads_command(uint16_t opcode, const uint8_t *data, uint8_t length)
{
    return !s_command_count && !held(BLE_PADS_MAX) && send_command(opcode, data, length);
}

bool ble_pads_acl(uint16_t handle, uint16_t cid, const uint8_t *data, uint16_t length)
{
    return !s_acl_count && !held(BLE_PADS_MAX) && s_callbacks.acl(handle, cid, data, length);
}

static unsigned link_of(const void *context)
{
    return (unsigned)((const Link *)context - s_links);
}

static bool on_command(uint16_t opcode, const uint8_t *data, uint8_t length, void *context)
{
    unsigned link = link_of(context);
    if (!s_command_count && !held(link) && send_command(opcode, data, length))
        return true;
    if (s_command_count >= COMMAND_QUEUE || length > sizeof(s_commands[0].data))
        return false;
    QueuedCommand *c = &s_commands[s_command_count++];
    c->link = link;
    c->opcode = opcode;
    c->length = length;
    if (length)
        memcpy(c->data, data, length);
    return true;
}

static bool on_acl(uint16_t handle, uint16_t cid, const uint8_t *data, uint16_t length,
                   void *context)
{
    unsigned link = link_of(context);
    if (!s_acl_count && !held(link) && s_callbacks.acl(handle, cid, data, length))
        return true;
    if (s_acl_count >= ACL_QUEUE || length > sizeof(s_acls[0].data))
        return false;
    QueuedAcl *a = &s_acls[s_acl_count++];
    a->link = link;
    a->handle = handle;
    a->cid = cid;
    a->length = length;
    memcpy(a->data, data, length);
    return true;
}

static void on_report(const uint8_t *data, size_t length, void *context)
{
    const Link *link = context;
    int number = number_of(link->host.peer_address);
    if (number >= 0)
        s_callbacks.report(number, link->host.peer_address, data, length);
}

static bool on_taken(const uint8_t address[6], void *context)
{
    (void)context;
    return linked(address);
}

static void drop_command(unsigned index)
{
    --s_command_count;
    memmove(&s_commands[index], &s_commands[index + 1],
            (s_command_count - index) * sizeof(s_commands[0]));
}

static void drop_acl(unsigned index)
{
    --s_acl_count;
    memmove(&s_acls[index], &s_acls[index + 1], (s_acl_count - index) * sizeof(s_acls[0]));
}

static void drop_queued(unsigned link)
{
    for (unsigned i = s_command_count; i-- > 0;) {
        if (s_commands[i].link == link)
            drop_command(i);
    }
    for (unsigned i = s_acl_count; i-- > 0;) {
        if (s_acls[i].link == link)
            drop_acl(i);
    }
}

static void send_queued(void)
{
    for (unsigned i = 0; i < s_command_count; ++i) {
        QueuedCommand *c = &s_commands[i];
        if (held(c->link))
            continue;
        if (send_command(c->opcode, c->data, c->length))
            drop_command(i);
        break;
    }
    for (unsigned i = 0; i < s_acl_count; ++i) {
        QueuedAcl *a = &s_acls[i];
        if (held(a->link))
            continue;
        if (s_callbacks.acl(a->handle, a->cid, a->data, a->length))
            drop_acl(i);
        break;
    }
}

static void clear_link(unsigned index)
{
    const BleHostCallbacks callbacks = {
        on_command, on_acl, on_report, &s_links[index], on_taken
    };
    drop_queued(index);
    memset(&s_links[index], 0, sizeof(s_links[index]));
    ble_host_init(&s_links[index].host, &callbacks);
}

void ble_pads_reset(void)
{
    for (unsigned i = 0; i < BLE_PADS_MAX; ++i)
        clear_link(i);
    s_active = -1;
    s_retry = false;
    s_rest_ticks = 0;
    s_command_count = 0;
    s_acl_count = 0;
    s_sent_opcode = 0;
}

void ble_pads_init(const BlePadsCallbacks *callbacks)
{
    s_callbacks = *callbacks;
    memset(s_number_used, 0, sizeof(s_number_used));
    ble_pads_reset();
}

bool ble_pads_any_linked(void)
{
    for (int i = 0; i < BLE_PADS_MAX; ++i) {
        if (s_links[i].host.handle)
            return true;
    }
    return false;
}

static int free_link(void)
{
    for (int i = 0; i < BLE_PADS_MAX; ++i) {
        if (s_links[i].host.state == BLE_HOST_IDLE)
            return i;
    }
    return -1;
}

bool ble_pads_wants_start(void)
{
    if (s_active >= 0 || s_rest_ticks || free_link() < 0)
        return false;
    if (s_retry)
        return true;
    if (!ble_pads_any_linked())
        return false;
    // a known pad is still missing
    const uint8_t *address;
    for (unsigned i = 0; (address = ble_host_bond_address(i)) != NULL; ++i) {
        if (!linked(address))
            return true;
    }
    return false;
}

bool ble_pads_start(bool light)
{
    int index = s_active < 0 ? free_link() : -1;
    if (index < 0)
        return false;
    s_links[index].host.light_scan = light || ble_pads_any_linked();
    s_active = index;
    if (!ble_host_start(&s_links[index].host)) {
        s_active = -1;
        return false;
    }
    s_retry = false;
    return true;
}

// after every event and tick
static void update_states(void)
{
    if (s_active >= 0 && s_links[s_active].host.state == BLE_HOST_READY) {
        s_active = -1;
        s_retry = false;
        s_rest_ticks = REST_TICKS;
    }
    for (unsigned i = 0; i < BLE_PADS_MAX; ++i) {
        Link *link = &s_links[i];
        if (!failed(&link->host) || link->lost)
            continue;
        link->lost = true;
        drop_queued(i);
        for (int n = 0; n < BLE_PADS_MAX; ++n) {
            if (s_number_used[n] && !memcmp(s_numbers[n], link->host.peer_address, 6))
                s_callbacks.lost(n);
        }
    }
}

static void rumble(unsigned index)
{
    Link *link = &s_links[index];
    const BleHost *host = &link->host;
    if (link->rumble_wait && --link->rumble_wait)
        return;
    if (host->state != BLE_HOST_READY || !s_callbacks.rumble || s_acl_count || held(index))
        return;
    const int number = number_of(host->peer_address);
    const bool on = number >= 0 && s_callbacks.rumble(number);
    if (on == link->rumbling)
        return;
    for (unsigned i = 0; i < host->num_reports; ++i) {
        const BleHostReport *r = &host->reports[i];
        // write without an answer, 3 = xbox, 5 = stadia
        uint8_t out[11] = {0x52, (uint8_t)r->value, (uint8_t)(r->value >> 8)};
        if (r->report_type != 2 || (r->report_id != 3 && r->report_id != 5))
            continue;
        const bool stadia = r->report_id == 5;
        if (stadia)
            memset(out + 3, on ? 0xb4 : 0, 4);
        else
            pad_xbox_rumble(out + 3, on);
        if (s_callbacks.acl(host->handle, 4, out, stadia ? 7 : 11)) {
            link->rumbling = on;
            link->rumble_wait = RUMBLE_GAP;
        }
        return;
    }
}

void ble_pads_tick(void)
{
    if (s_sent_opcode && ++s_sent_ticks >= ANSWER_TICKS)
        s_sent_opcode = 0;
    if (s_rest_ticks)
        --s_rest_ticks;
    send_queued();
    for (unsigned i = 0; i < BLE_PADS_MAX; ++i)
        ble_host_tick(&s_links[i].host);
    update_states();
    for (unsigned i = 0; i < BLE_PADS_MAX; ++i)
        rumble(i);
    for (unsigned i = 0; i < BLE_PADS_MAX; ++i) {
        Link *link = &s_links[i];
        if (!link->lost)
            continue;
        if (link->host.handle) {
            if (!link->abort_sent)
                link->abort_sent = ble_host_disconnect(&link->host);
        } else if (++link->retry_ticks >= RETRY_TICKS) {
            clear_link(i);
            if (s_active == (int)i)
                s_active = -1;
            s_retry = true;
        }
    }
}

// adverts + new links = the active one
static bool le_event(uint8_t *event, size_t size)
{
    if (event[1] >= 1 && (event[2] == 0x01 || event[2] == 0x02 || event[2] == 0x0a)) {
        if (s_active >= 0)
            ble_host_hci_event(&s_links[s_active].host, event, size);
    }
    return true;
}

bool ble_pads_hci_event(uint8_t *event, size_t size)
{
    if (!event || size < 2 || (size_t)event[1] + 2 > size)
        return false;
    uint16_t opcode = 0;
    if (event[0] == 0x0e && event[1] >= 3)
        opcode = event[3] | event[4] << 8;
    else if (event[0] == 0x0f && event[1] >= 4)
        opcode = event[4] | event[5] << 8;
    if (opcode && opcode == s_sent_opcode)
        s_sent_opcode = 0;

    bool consumed = false;
    if (event[0] == 0x3e)
        consumed = le_event(event, size);
    else {
        for (unsigned i = 0; i < BLE_PADS_MAX && !consumed; ++i)
            consumed = ble_host_hci_event(&s_links[i].host, event, size);
    }
    update_states();
    return consumed;
}

bool ble_pads_acl_input(const uint8_t *packet, size_t size)
{
    bool consumed = false;
    for (unsigned i = 0; i < BLE_PADS_MAX && !consumed; ++i)
        consumed = ble_host_acl_input(&s_links[i].host, packet, size);
    update_states();
    return consumed;
}

const BleHost *ble_pads_active(void)
{
    return s_active >= 0 ? &s_links[s_active].host : NULL;
}

const BleHost *ble_pads_host(unsigned index)
{
    return &s_links[index].host;
}
