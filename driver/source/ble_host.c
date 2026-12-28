#include "ble_host.h"
#include <string.h>

#define BLE_OPCODE_READ_ADDRESS 0x1009u
#define BLE_OPCODE_RAND         0x2018u
#define BLE_OPCODE_ENCRYPT      0x2017u
#define BLE_OPCODE_START_CRYPT  0x2019u
#define BLE_OPCODE_EVENT_MASK   0x2001u
#define BLE_OPCODE_HCI_MASK     0x0c01u
#define BLE_OPCODE_SCAN_PARAMS  0x200bu
#define BLE_OPCODE_SCAN_ENABLE  0x200cu
#define BLE_OPCODE_CONNECT      0x200du
#define BLE_OPCODE_CONN_CANCEL  0x200eu
#define BLE_L2CAP_ATT           0x0004u
#define BLE_L2CAP_SIGNAL        0x0005u

#define BLE_MAX_BONDS 4
// 5 s without an answer
#define BLE_STEP_TICKS 500
#define BLE_CRYPT_TICKS 200
#define BLE_WARM_TICKS 100
#define BLE_SETTLE_TICKS 30
#define BLE_OPCODE_CHANNELS 0x2015u
#define BLE_OPCODE_FAILED_CONTACT 0x1401u
#define BLE_OPCODE_UPDATE   0x2013u
#define BLE_OPCODE_RSSI     0x1405u

typedef struct {
    uint8_t address[6];
    uint8_t address_type;
    uint8_t ltk[16];
    uint8_t rand[8];
    uint8_t ediv[2];
} BleBond;

// survives host re-init
static BleBond s_bonds[BLE_MAX_BONDS];
static unsigned s_bond_count;

bool ble_host_add_bond(const uint8_t address[6], uint8_t address_type, const uint8_t ltk[16],
                       const uint8_t rand[8], const uint8_t ediv[2])
{
    if (s_bond_count >= BLE_MAX_BONDS)
        return false;
    BleBond *bond = &s_bonds[s_bond_count++];
    memcpy(bond->address, address, 6);
    bond->address_type = address_type;
    memcpy(bond->ltk, ltk, 16);
    memcpy(bond->rand, rand, 8);
    memcpy(bond->ediv, ediv, 2);
    return true;
}

void ble_host_clear_bonds(void)
{
    memset(s_bonds, 0, sizeof(s_bonds));
    s_bond_count = 0;
}

const uint8_t *ble_host_bond_address(unsigned index)
{
    return index < s_bond_count ? s_bonds[index].address : NULL;
}

static const BleBond *find_bond(const uint8_t address[6])
{
    for (unsigned i = 0; i < s_bond_count; ++i) {
        if (!memcmp(s_bonds[i].address, address, 6))
            return &s_bonds[i];
    }
    return NULL;
}

static uint16_t rd16(const uint8_t *data)
{
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

static void wr16(uint8_t *data, uint16_t value)
{
    data[0] = value;
    data[1] = (uint8_t)(value >> 8);
}

void ble_host_init(BleHost *host, const BleHostCallbacks *callbacks)
{
    memset(host, 0, sizeof(*host));
    host->callbacks = *callbacks;
}

static bool emit_cmd(BleHost *host, uint16_t opcode, const uint8_t *data,
                     uint8_t length, BleHostState next)
{
    if (!host->callbacks.command ||
        !host->callbacks.command(opcode, data, length, host->callbacks.context))
        return false;
    host->command_opcode = opcode;
    host->state = next;
    return true;
}

static bool discover_services(BleHost *host, uint16_t start);
static bool begin_security(BleHost *host);
static void tighten(BleHost *host);

static uint8_t s_wii_mask[8] = {0xff, 0xff, 0xff, 0xff, 0xff, 0x1f, 0, 0};

void ble_host_set_event_mask(const uint8_t mask[8])
{
    static const uint8_t reset[8] = {0xff, 0xff, 0xff, 0xff, 0xff, 0x1f, 0, 0};
    memcpy(s_wii_mask, mask ? mask : reset, 8);
}

// wii's mask + what we need
static bool hci_mask(BleHost *host)
{
    uint8_t mask[8];
    memcpy(mask, s_wii_mask, 8);
    mask[0] |= 0x90;
    mask[5] |= 0x80;
    mask[7] |= 0x20;
    return emit_cmd(host, BLE_OPCODE_HCI_MASK, mask, sizeof(mask), BLE_HOST_EVENT_MASK);
}

static bool event_mask(BleHost *host)
{
    const uint8_t mask[8] = {0xff, 0xff, 0xff, 0, 0, 0, 0, 0};
    return emit_cmd(host, BLE_OPCODE_EVENT_MASK, mask, sizeof(mask), BLE_HOST_EVENT_MASK);
}

static bool smp_send(BleHost *host, const uint8_t *data, uint16_t length)
{
    return host->callbacks.acl &&
        host->callbacks.acl(host->handle, 6, data, length, host->callbacks.context);
}

static void step_timeout(BleHost *host)
{
    switch (host->state) {
    case BLE_HOST_IDLE:
    case BLE_HOST_SCANNING:
    case BLE_HOST_READY:
    case BLE_HOST_SECURITY_REQUIRED:
    case BLE_HOST_FAILED:
        host->wait_ticks = 0;
        return;
    default:
        break;
    }
    ++host->wait_ticks;
    if (host->warmup) {
        if (host->wait_ticks < (host->warmup == 1 ? BLE_SETTLE_TICKS : BLE_WARM_TICKS))
            return;
        if (host->warmup == 1) {
            // mtu stays 23
            static const uint8_t mtu[3] = {0x02, 23, 0};
            host->warmup = 2;
            host->wait_ticks = 0;
            if (host->callbacks.acl)
                host->callbacks.acl(host->handle, BLE_L2CAP_ATT, mtu, sizeof(mtu),
                                    host->callbacks.context);
            return;
        }
        host->warmup = 0;
        host->wait_ticks = 0;
        if (!begin_security(host))
            host->state = BLE_HOST_FAILED;
        return;
    }
    // is the link still there
    if (host->state == BLE_HOST_ENCRYPTING && !host->command_opcode &&
        host->probes < 3 && host->wait_ticks >= (host->probes ? 5 : BLE_CRYPT_TICKS)) {
        static const uint16_t probe[3] = {
            BLE_OPCODE_RSSI, BLE_OPCODE_CHANNELS, BLE_OPCODE_FAILED_CONTACT
        };
        uint8_t handle[2];
        wr16(handle, host->handle);
        emit_cmd(host, probe[host->probes++], handle, 2, BLE_HOST_ENCRYPTING);
        return;
    }
    if (host->wait_ticks < BLE_STEP_TICKS)
        return;
    host->wait_ticks = 0;
    // pad left before the connect
    if (host->state == BLE_HOST_CONNECTING && !host->cancel_sent) {
        host->cancel_sent = true;
        if (emit_cmd(host, BLE_OPCODE_CONN_CANCEL, NULL, 0, BLE_HOST_CONNECTING))
            return;
    }
    host->fail_opcode = host->command_opcode;
    host->fail_status = 0xff;
    host->state = BLE_HOST_FAILED;
}

static bool speed_ok(const uint8_t *p)
{
    uint16_t min = rd16(p), max = rd16(p + 2), latency = rd16(p + 4), timeout = rd16(p + 6);
    return min >= 6 && min <= max && max <= 3200 && latency < 500 &&
        timeout >= 10 && timeout <= 3200 && timeout * 4u > (latency + 1u) * max;
}

// unanswered = pad hangs up after a minute
static void answer_speed(BleHost *host)
{
    if (host->state < BLE_HOST_SERVICES || host->state > BLE_HOST_READY)
        return;
    if (host->speed == 1 && host->callbacks.acl) {
        bool ok = speed_ok(host->speed_params);
        const uint8_t rsp[6] = {0x13, host->speed_id, 2, 0, !ok, 0};
        if (host->callbacks.acl(host->handle, BLE_L2CAP_SIGNAL, rsp, sizeof(rsp),
                                host->callbacks.context))
            host->speed = ok ? 2 : 0;
    } else if (host->speed == 2 && !host->command_opcode) {
        uint8_t args[14] = {0};
        wr16(args, host->handle);
        memcpy(args + 2, host->speed_params, 8);
        if (emit_cmd(host, BLE_OPCODE_UPDATE, args, sizeof(args), host->state))
            host->speed = 3;
    }
}

static void signal_input(BleHost *host, const uint8_t *data, size_t length)
{
    if (length < 12 || data[0] != 0x12 || rd16(data + 2) != 8)
        return;
    host->speed_id = data[1];
    memcpy(host->speed_params, data + 4, 8);
    host->speed = 1;
}

void ble_host_tick(BleHost *host)
{
    step_timeout(host);
    answer_speed(host);
    if (host->key_distribution_stage == 1) {
        uint8_t identity[17] = {8};
        memcpy(identity + 1, host->identity_key, 16);
        if (smp_send(host, identity, sizeof(identity)))
            host->key_distribution_stage = 2;
    } else if (host->key_distribution_stage == 2) {
        uint8_t address[8] = {9, 0};
        memcpy(address + 2, host->local_address, 6);
        if (smp_send(host, address, sizeof(address)))
            host->key_distribution_stage = 0;
    }
}

static bool crypto_encrypt(BleHost *host, const uint8_t input[16])
{
    uint8_t params[32] = {0};
    memcpy(params + 16, input, 16);
    return emit_cmd(host, BLE_OPCODE_ENCRYPT, params, 32, BLE_HOST_PAIRING);
}

static bool pair_random(BleHost *host, BlePairState state)
{
    if (!emit_cmd(host, BLE_OPCODE_RAND, NULL, 0, BLE_HOST_PAIRING))
        return false;
    host->pairing = state;
    return true;
}

static bool begin_pairing(BleHost *host)
{
    const uint8_t request[7] = {1, 3, 0, 1, 16, 2, 1};
    memcpy(host->pairing_request, request, sizeof(request));
    host->pairing = BLE_PAIR_RESPONSE;
    host->state = BLE_HOST_PAIRING;
    return smp_send(host, request, sizeof(request));
}

static void crypto_prepare_confirm(BleHost *host, const uint8_t random[16])
{
    host->aes_p1[0] = 0;
    host->aes_p1[1] = host->peer_address_type;
    memcpy(host->aes_p1 + 2, host->pairing_request, 7);
    memcpy(host->aes_p1 + 9, host->pairing_response, 7);
    for (int i = 0; i < 6; i++) {
        host->aes_p2[i] = host->peer_address[5 - i];
        host->aes_p2[i + 6] = host->local_address[5 - i];
    }
    memset(host->aes_p2 + 12, 0, 4);
    for (int i = 0; i < 16; i++)
        host->aes_input[i] = random[i] ^ host->aes_p1[i];
}

static void pairing_random_complete(BleHost *host, const uint8_t *random)
{
    if (host->pairing == BLE_PAIR_ID_RAND_1) {
        memcpy(host->identity_key, random, 8);
        pair_random(host, BLE_PAIR_ID_RAND_2);
    } else if (host->pairing == BLE_PAIR_ID_RAND_2) {
        memcpy(host->identity_key + 8, random, 8);
        pair_random(host, BLE_PAIR_RAND_1);
    } else if (host->pairing == BLE_PAIR_RAND_1) {
        memcpy(host->initiator_random, random, 8);
        pair_random(host, BLE_PAIR_RAND_2);
    } else if (host->pairing == BLE_PAIR_RAND_2) {
        memcpy(host->initiator_random + 8, random, 8);
        crypto_prepare_confirm(host, host->initiator_random);
        host->pairing = BLE_PAIR_CONFIRM_1;
        crypto_encrypt(host, host->aes_input);
    }
}

static void pairing_encrypt_complete(BleHost *host, const uint8_t *result)
{
    memcpy(host->aes_output, result, 16);
    if (host->pairing == BLE_PAIR_CONFIRM_1 ||
        host->pairing == BLE_PAIR_VERIFY_1) {
        for (int i = 0; i < 16; i++)
            host->aes_input[i] = result[i] ^ host->aes_p2[i];
        host->pairing = host->pairing == BLE_PAIR_CONFIRM_1
            ? BLE_PAIR_CONFIRM_2 : BLE_PAIR_VERIFY_2;
        crypto_encrypt(host, host->aes_input);
    } else if (host->pairing == BLE_PAIR_CONFIRM_2) {
        uint8_t confirm[17] = {3};
        memcpy(confirm + 1, result, 16);
        if (smp_send(host, confirm, sizeof(confirm)))
            host->pairing = BLE_PAIR_PEER_CONFIRM;
    } else if (host->pairing == BLE_PAIR_VERIFY_2) {
        if (memcmp(host->responder_confirm, result, 16)) {
            host->state = BLE_HOST_FAILED;
            return;
        }
        uint8_t key_input[16];
        memcpy(key_input, host->initiator_random, 8);
        memcpy(key_input + 8, host->responder_random, 8);
        host->pairing = BLE_PAIR_STK;
        crypto_encrypt(host, key_input);
    } else if (host->pairing == BLE_PAIR_STK) {
        uint8_t req[28] = {0};
        wr16(req, host->handle);
        memcpy(req + 12, result, 16);
        host->pairing = BLE_PAIR_ENCRYPT;
        emit_cmd(host, BLE_OPCODE_START_CRYPT, req, sizeof(req),
                 BLE_HOST_ENCRYPTING);
    }
}

static void smp_input(BleHost *host, const uint8_t *data, size_t length)
{
    if (!length)
        return;
    if (data[0] == 6 && length == 17 &&
        host->state >= BLE_HOST_SERVICES &&
        host->state <= BLE_HOST_READY) {
        memcpy(host->long_term_key, data + 1, 16);
        host->long_term_key_received = true;
        return;
    }
    if (data[0] == 7 && length == 11 && host->long_term_key_received &&
        host->state >= BLE_HOST_SERVICES &&
        host->state <= BLE_HOST_READY) {
        memcpy(host->peer_diversifier, data + 1, 2);
        memcpy(host->peer_rand, data + 3, 8);
        host->bond_available = true;
        if (host->pairing_response[5] & 2)
            host->key_distribution_stage = 1;
        return;
    }
    if (host->state != BLE_HOST_PAIRING)
        return;
    if (data[0] == 5) {
        host->state = BLE_HOST_FAILED;
        return;
    }
    if (data[0] == 2 && length == 7 && host->pairing == BLE_PAIR_RESPONSE) {
        memcpy(host->pairing_response, data, 7);
        if (data[4] < 7 || !(data[3] & 1)) {
            host->state = BLE_HOST_FAILED;
            return;
        }
        pair_random(host, BLE_PAIR_ID_RAND_1);
    } else if (data[0] == 3 && length == 17 &&
               host->pairing == BLE_PAIR_PEER_CONFIRM) {
        memcpy(host->responder_confirm, data + 1, 16);
        uint8_t random[17] = {4};
        memcpy(random + 1, host->initiator_random, 16);
        if (smp_send(host, random, sizeof(random)))
            host->pairing = BLE_PAIR_PEER_RANDOM;
    } else if (data[0] == 4 && length == 17 &&
               host->pairing == BLE_PAIR_PEER_RANDOM) {
        memcpy(host->responder_random, data + 1, 16);
        crypto_prepare_confirm(host, host->responder_random);
        host->pairing = BLE_PAIR_VERIFY_1;
        crypto_encrypt(host, host->aes_input);
    }
}

static bool scan_params(BleHost *host)
{
    // 30 of 60 ms, light 11 of 100 ms
    const uint8_t full[7] = {1, 0x60, 0, 0x30, 0, 0, 0};
    const uint8_t light[7] = {1, 0xa0, 0, 0x12, 0, 0, 0};
    const uint8_t *params = host->light_scan ? light : full;
    return emit_cmd(host, BLE_OPCODE_SCAN_PARAMS, params, sizeof(full), BLE_HOST_SCAN_PARAMS);
}

static bool scan_enable(BleHost *host, bool enable)
{
    const uint8_t params[2] = {enable ? 1 : 0, 0};
    return emit_cmd(host, BLE_OPCODE_SCAN_ENABLE, params, sizeof(params),
                    enable ? BLE_HOST_SCAN_ENABLE : BLE_HOST_SCAN_DISABLE);
}

bool ble_host_start(BleHost *host)
{
    if (host->state != BLE_HOST_IDLE)
        return false;
    return emit_cmd(host, BLE_OPCODE_READ_ADDRESS, NULL, 0, BLE_HOST_LOCAL_ADDRESS);
}

bool ble_host_disconnect(BleHost *host)
{
    if (!host->handle)
        return true;
    uint8_t params[3] = {0};
    wr16(params, host->handle);
    // 0x13 = user turned it off
    params[2] = 0x3b;
    return emit_cmd(host, 0x0406, params, sizeof(params), BLE_HOST_FAILED);
}

bool ble_host_needs_silence(const BleHost *host)
{
    return host->state == BLE_HOST_CONNECT || host->state == BLE_HOST_CONNECTING ||
        host->warmup == 1;
}

static bool is_optional(uint16_t opcode)
{
    return opcode == BLE_OPCODE_RSSI || opcode == BLE_OPCODE_CHANNELS ||
        opcode == BLE_OPCODE_FAILED_CONTACT;
}

static bool start_connection(BleHost *host)
{
    uint8_t args[25] = {0};
    wr16(args, 0x0060);
    wr16(args + 2, 0x0030);
    args[5] = host->peer_address_type;
    memcpy(args + 6, host->peer_address, 6);
    // ios-pad's interval, 3 s timeout
    wr16(args + 13, 40);
    wr16(args + 15, 56);
    wr16(args + 19, 300);
    return emit_cmd(host, BLE_OPCODE_CONNECT, args, sizeof(args), BLE_HOST_CONNECT);
}

static bool discover_services(BleHost *host, uint16_t start)
{
    uint8_t req[7] = {0x10};
    wr16(req + 1, start);
    wr16(req + 3, 0xffff);
    wr16(req + 5, 0x2800);
    if (!host->callbacks.acl)
        return false;
    if (!host->callbacks.acl(host->handle, BLE_L2CAP_ATT, req, sizeof(req),
                             host->callbacks.context))
        return false;
    host->state = BLE_HOST_SERVICES;
    host->next_attribute = start;
    return true;
}

static bool att_send(BleHost *host, const uint8_t *data, uint16_t length,
                     BleHostState next)
{
    if (!host->callbacks.acl ||
        !host->callbacks.acl(host->handle, BLE_L2CAP_ATT, data, length, host->callbacks.context))
        return false;
    host->state = next;
    return true;
}

static bool discover_chars(BleHost *host, uint16_t start)
{
    uint8_t req[7] = {0x08};
    wr16(req + 1, start);
    wr16(req + 3, host->service_end);
    wr16(req + 5, 0x2803);
    host->next_attribute = start;
    return att_send(host, req, sizeof(req), BLE_HOST_CHARACTERISTICS);
}

static bool discover_desc_from(BleHost *host, uint16_t start)
{
    uint8_t req[5] = {0x04};
    wr16(req + 1, start);
    wr16(req + 3, host->service_end);
    host->next_attribute = start;
    return att_send(host, req, sizeof(req), BLE_HOST_DESCRIPTORS);
}

static bool read_reference(BleHost *host, uint8_t index)
{
    uint8_t req[3] = {0x0a};
    wr16(req + 1, host->reports[index].reference);
    host->current_report = index;
    return att_send(host, req, sizeof(req), BLE_HOST_REPORT_REFERENCE);
}

static bool next_reference_or_notify(BleHost *host, uint8_t start)
{
    for (uint8_t i = start; i < host->num_reports; i++)
        if (host->reports[i].reference)
            return read_reference(host, i);

    for (uint8_t i = 0; i < host->num_reports; i++) {
        if (host->reports[i].cccd && host->reports[i].report_type == 1) {
            uint8_t req[5] = {0x12};
            wr16(req + 1, host->reports[i].cccd);
            req[3] = 1;
            host->current_report = i;
            return att_send(host, req, sizeof(req), BLE_HOST_NOTIFY_ENABLE);
        }
    }
    host->state = BLE_HOST_FAILED;
    return false;
}

static bool next_notify(BleHost *host, uint8_t start)
{
    for (uint8_t i = start; i < host->num_reports; i++) {
        if (host->reports[i].cccd && host->reports[i].report_type == 1) {
            uint8_t req[5] = {0x12};
            wr16(req + 1, host->reports[i].cccd);
            req[3] = 1;
            host->current_report = i;
            return att_send(host, req, sizeof(req), BLE_HOST_NOTIFY_ENABLE);
        }
    }
    host->state = BLE_HOST_READY;
    tighten(host);
    return true;
}

static bool is_xbox_advertising(const uint8_t *ad, size_t len)
{
    const char prefix[] = "Xbox Wireless Controller";
    size_t pos = 0;
    while (pos < len) {
        uint8_t field = ad[pos++];
        if (!field || field > len - pos)
            return false;
        if (field >= 1 + sizeof(prefix) - 1 &&
            (ad[pos] == 0x08 || ad[pos] == 0x09) &&
            memcmp(ad + pos + 1, prefix, sizeof(prefix) - 1) == 0)
            return true;
        pos += field;
    }
    return false;
}

static void advertising(BleHost *host, const uint8_t *data, size_t length)
{
    if (host->state != BLE_HOST_SCANNING || length < 2)
        return;
    unsigned count = data[1];
    size_t offset = 2;
    for (unsigned i = 0; i < count; ++i) {
        if (length - offset < 10)
            return;
        const uint8_t *record = data + offset;
        uint8_t data_length = record[8];
        if ((size_t)data_length + 10 > length - offset)
            return;
        // directed adv has no name
        // evt type, addr type, addr[6], len, data, rssi
        bool taken = host->callbacks.taken &&
            host->callbacks.taken(record + 2, host->callbacks.context);
        if (!taken && (is_xbox_advertising(record + 9, data_length) || find_bond(record + 2))) {
            host->peer_address_type = record[1];
            memcpy(host->peer_address, record + 2, 6);
            scan_enable(host, false);
            return;
        }
        offset += 10 + data_length;
    }
}

// chip bug: sending right after the connect kills the link
// bloopair's order: 250 ms, mtu, encrypt
static void warm_up(BleHost *host)
{
    host->warmup = 1;
    host->wait_ticks = 0;
    host->state = BLE_HOST_ENCRYPTING;
}

// 7.5-10 ms, 1 s, like bloopair
static void tighten(BleHost *host)
{
    uint8_t args[14] = {0};
    // the pad picked its own
    if (host->speed)
        return;
    wr16(args, host->handle);
    wr16(args + 2, 6);
    wr16(args + 4, 8);
    wr16(args + 8, 100);
    emit_cmd(host, BLE_OPCODE_UPDATE, args, sizeof(args), BLE_HOST_READY);
}

// stored ltk or fresh pairing
static bool begin_security(BleHost *host)
{
    const BleBond *bond = find_bond(host->peer_address);
    if (!bond)
        return begin_pairing(host);

    uint8_t req[28];
    wr16(req, host->handle);
    memcpy(req + 2, bond->rand, 8);
    memcpy(req + 10, bond->ediv, 2);
    memcpy(req + 12, bond->ltk, 16);
    host->pairing = BLE_PAIR_ENCRYPT;
    return emit_cmd(host, BLE_OPCODE_START_CRYPT, req, sizeof(req), BLE_HOST_ENCRYPTING);
}

static void connection_complete(BleHost *host, const uint8_t *data, size_t length)
{
    // late link, handle for the disconnect
    if (host->state == BLE_HOST_FAILED && length >= 19 && !data[1]) {
        host->handle = rd16(data + 2) & 0x0fff;
        return;
    }
    if (host->state != BLE_HOST_CONNECTING || length < 19)
        return;
    if (data[1] != 0) {
        host->fail_opcode = BLE_OPCODE_CONNECT;
        host->fail_status = data[1];
        host->state = BLE_HOST_FAILED;
        return;
    }
    host->handle = rd16(data + 2) & 0x0fff;
    if (host->handle == 0x0fff) {
        host->state = BLE_HOST_FAILED;
        return;
    }
    warm_up(host);
}

bool ble_host_hci_event(BleHost *host, uint8_t *event, size_t size)
{
    if (!event || size < 2 || (size_t)event[1] + 2 > size)
        return false;

    if (event[0] == 0x0e && event[1] >= 4) {
        uint16_t opcode = rd16(event + 3);
        if (opcode != host->command_opcode || !opcode)
            return false;
        host->command_opcode = 0;
        host->wait_ticks = 0;
        if (is_optional(opcode))
            return true;
        // fails when scan is already off
        if (event[5] != 0 && host->state != BLE_HOST_SCAN_RESET) {
            host->fail_opcode = opcode;
            host->fail_status = event[5];
            host->state = BLE_HOST_FAILED;
            return true;
        }
        switch (host->state) {
        case BLE_HOST_LOCAL_ADDRESS:
            if (event[1] < 10) {
                host->state = BLE_HOST_FAILED;
                break;
            }
            memcpy(host->local_address, event + 6, 6);
            hci_mask(host);
            break;
        case BLE_HOST_PAIRING:
            if (opcode == BLE_OPCODE_RAND && event[1] >= 12)
                pairing_random_complete(host, event + 6);
            else if (opcode == BLE_OPCODE_ENCRYPT && event[1] >= 20)
                pairing_encrypt_complete(host, event + 6);
            else
                host->state = BLE_HOST_FAILED;
            break;
        case BLE_HOST_EVENT_MASK:
            if (opcode == BLE_OPCODE_HCI_MASK)
                event_mask(host);
            else if (scan_enable(host, false))
                host->state = BLE_HOST_SCAN_RESET;
            break;
        case BLE_HOST_SCAN_RESET:
            scan_params(host);
            break;
        case BLE_HOST_SCAN_PARAMS:
            scan_enable(host, true);
            break;
        case BLE_HOST_SCAN_ENABLE:
            host->state = BLE_HOST_SCANNING;
            break;
        case BLE_HOST_SCAN_DISABLE:
            start_connection(host);
            break;
        default:
            break;
        }
        return true;
    }

    if (event[0] == 0x0f && event[1] >= 4) {
        uint16_t opcode = rd16(event + 4);
        if (opcode != host->command_opcode || !opcode)
            return false;
        host->command_opcode = 0;
        host->wait_ticks = 0;
        if (is_optional(opcode))
            return true;
        // optional
        if (opcode == BLE_OPCODE_UPDATE)
            return true;
        // old firmware: unknown command
        if (event[2] != 0 && host->state == BLE_HOST_SCAN_RESET)
            scan_params(host);
        else if (event[2] != 0) {
            host->fail_opcode = opcode;
            host->fail_status = event[2];
            host->state = BLE_HOST_FAILED;
        }
        else if (host->state == BLE_HOST_CONNECT)
            host->state = BLE_HOST_CONNECTING;
        else if (host->state == BLE_HOST_ENCRYPTING)
            host->pairing = BLE_PAIR_ENCRYPT;
        return true;
    }

    if (event[0] == 0x08 && event[1] >= 4 &&
        host->handle && rd16(event + 3) == host->handle) {
        if (host->state == BLE_HOST_ENCRYPTING) {
            host->wait_ticks = 0;
            if (event[2] == 0 && event[5] == 1)
                discover_services(host, 1);
            else {
                host->fail_opcode = BLE_OPCODE_START_CRYPT;
                host->fail_status = event[2];
                host->state = BLE_HOST_FAILED;
            }
        }
        return true;
    }
    if ((event[0] == 0x0c || event[0] == 0x30) && event[1] >= 3 &&
        host->handle && rd16(event + 3) == host->handle)
        return true;

    if (event[0] == 0x13 && event[1] >= 1 && host->handle) {
        unsigned count = event[2];
        if ((size_t)count * 4 + 1 > event[1])
            return true;
        unsigned keep = 0;
        bool matched = false;
        for (unsigned i = 0; i < count; i++) {
            uint8_t *entry = event + 3 + i * 4;
            if ((rd16(entry) & 0x0fff) == host->handle) {
                matched = true;
                continue;
            }
            if (keep != i)
                memcpy(event + 3 + keep * 4, entry, 4);
            keep++;
        }
        if (matched) {
            event[2] = (uint8_t)keep;
            event[1] = (uint8_t)(1 + keep * 4);
            return keep == 0;
        }
    }
    if (event[0] == 0x3e) {
        const uint8_t *body = event + 2;
        size_t length = event[1];
        if (!length)
            return true;
        if (body[0] == 0x02) {
            host->adv_count++;
            advertising(host, body, length);
        }
        else if (body[0] == 0x01)
            connection_complete(host, body, length);
        else if (body[0] == 0x0a && length >= 31 && host->state == BLE_HOST_CONNECTING) {
            host->wait_ticks = 0;
            if (!body[1]) {
                host->handle = rd16(body + 2) & 0x0fff;
                warm_up(host);
            } else
                host->state = BLE_HOST_FAILED;
        }
        return true;
    }
    if (event[0] == 0x05 && event[1] >= 4 &&
        rd16(event + 3) == host->handle && host->handle) {
        if (host->state != BLE_HOST_FAILED) {
            host->fail_opcode = 0x0406;
            host->fail_status = event[5];
        }
        host->handle = 0;
        host->state = BLE_HOST_FAILED;
        return true;
    }
    return false;
}

static void handle_att(BleHost *host, const uint8_t *data, size_t length)
{
    if (!length)
        return;
    // pad's own requests, nothing here
    if (!(data[0] & 0x41) && data[0] >= 0x02 && data[0] <= 0x18) {
        uint8_t rsp[5] = {0x01, data[0], length >= 3 ? data[1] : 0, length >= 3 ? data[2] : 0, 0x0a};
        const uint8_t mtu[3] = {0x03, 23, 0};
        if (host->callbacks.acl)
            host->callbacks.acl(host->handle, BLE_L2CAP_ATT, data[0] == 0x02 ? mtu : rsp,
                                data[0] == 0x02 ? 3 : 5, host->callbacks.context);
        return;
    }
    if (data[0] == 0x1d) {
        static const uint8_t confirm = 0x1e;
        if (host->callbacks.acl)
            host->callbacks.acl(host->handle, BLE_L2CAP_ATT, &confirm, 1, host->callbacks.context);
        return;
    }
    if (data[0] == 0x1b && length >= 3) {
        uint16_t handle = rd16(data + 1);
        for (uint8_t i = 0; i < host->num_reports; i++) {
            BleHostReport *r = &host->reports[i];
            if (host->state == BLE_HOST_READY && handle == r->value &&
                r->report_type == 1 && host->callbacks.report &&
                length <= 128) {
                uint8_t report[128];
                report[0] = r->report_id;
                memcpy(report + 1, data + 3, length - 3);
                host->callbacks.report(report, length - 2, host->callbacks.context);
            }
        }
        return;
    }

    if (data[0] == 0x01 && length >= 5) {
        if (data[4] == 0x05 || data[4] == 0x0f) {
            host->state = BLE_HOST_SECURITY_REQUIRED;
            return;
        }
        if (data[4] != 0x0a)
            host->state = BLE_HOST_FAILED;
        else if (host->state == BLE_HOST_SERVICES && host->service_start == 0)
            host->state = BLE_HOST_FAILED;
        else if (host->state == BLE_HOST_CHARACTERISTICS)
            discover_desc_from(host, host->service_start);
        else if (host->state == BLE_HOST_DESCRIPTORS)
            next_reference_or_notify(host, 0);
        else
            host->state = BLE_HOST_FAILED;
        return;
    }

    if (host->state == BLE_HOST_SERVICES && data[0] == 0x11 && length >= 2) {
        uint8_t entry_length = data[1];
        if (entry_length < 6 || (length - 2) % entry_length) {
            host->state = BLE_HOST_FAILED;
            return;
        }
        uint16_t last = 0;
        for (size_t pos = 2; pos + entry_length <= length; pos += entry_length) {
            uint16_t start = rd16(data + pos);
            uint16_t end = rd16(data + pos + 2);
            if (end < start || end == 0 || end < last) {
                host->state = BLE_HOST_FAILED;
                return;
            }
            last = end;
            if (entry_length == 6 && rd16(data + pos + 4) == 0x1812) {
                host->service_start = start;
                host->service_end = end;
            }
        }
        if (host->service_start)
            discover_chars(host, host->service_start);
        else if (last < 0xffff)
            discover_services(host, last + 1);
        else
            host->state = BLE_HOST_FAILED;
        return;
    }

    if (host->state == BLE_HOST_CHARACTERISTICS && data[0] == 0x09 && length >= 2) {
        uint8_t entry_length = data[1];
        if (entry_length < 7 || (length - 2) % entry_length) {
            host->state = BLE_HOST_FAILED;
            return;
        }
        uint16_t last = 0;
        for (size_t pos = 2; pos + entry_length <= length; pos += entry_length) {
            uint16_t declaration = rd16(data + pos);
            uint16_t value = rd16(data + pos + 3);
            if (declaration <= last || value < declaration) {
                host->state = BLE_HOST_FAILED;
                return;
            }
            last = declaration;
            if (entry_length == 7 && rd16(data + pos + 5) == 0x2a4d &&
                host->num_reports < 8) {
                BleHostReport *r = &host->reports[host->num_reports++];
                r->characteristic = declaration;
                r->value = value;
            }
        }
        if (last < host->service_end)
            discover_chars(host, last + 1);
        else
            discover_desc_from(host, host->service_start);
        return;
    }

    if (host->state == BLE_HOST_DESCRIPTORS && data[0] == 0x05 && length >= 2) {
        uint8_t entry_length = data[1] == 1 ? 4 : 18;
        if ((length - 2) % entry_length) {
            host->state = BLE_HOST_FAILED;
            return;
        }
        uint16_t last = 0;
        for (size_t pos = 2; pos + entry_length <= length; pos += entry_length) {
            uint16_t handle = rd16(data + pos);
            if (handle <= last) {
                host->state = BLE_HOST_FAILED;
                return;
            }
            last = handle;
            if (entry_length != 4)
                continue;
            uint16_t uuid = rd16(data + pos + 2);
            for (uint8_t i = 0; i < host->num_reports; i++) {
                uint16_t begin = host->reports[i].value;
                uint16_t end = (i + 1 < host->num_reports)
                    ? host->reports[i + 1].characteristic : host->service_end + 1;
                if (handle > begin && handle < end) {
                    if (uuid == 0x2902)
                        host->reports[i].cccd = handle;
                    else if (uuid == 0x2908)
                        host->reports[i].reference = handle;
                }
            }
        }
        if (last < host->service_end)
            discover_desc_from(host, last + 1);
        else
            next_reference_or_notify(host, 0);
        return;
    }

    if (host->state == BLE_HOST_REPORT_REFERENCE && data[0] == 0x0b && length >= 3) {
        BleHostReport *r = &host->reports[host->current_report];
        r->report_id = data[1];
        r->report_type = data[2];
        next_reference_or_notify(host, host->current_report + 1);
        return;
    }

    if (host->state == BLE_HOST_NOTIFY_ENABLE && data[0] == 0x13)
        next_notify(host, host->current_report + 1);
}

bool ble_host_acl_input(BleHost *host, const uint8_t *packet, size_t size)
{
    if (!packet || size < 8 || !host->handle)
        return false;
    uint16_t combined_handle = rd16(packet);
    if ((combined_handle & 0x0fff) != host->handle)
        return false;
    if ((combined_handle & 0x3000) != 0x2000 &&
        (combined_handle & 0x3000) != 0)
        return true;
    host->wait_ticks = 0;
    uint16_t acl_size = rd16(packet + 2);
    uint16_t l2cap_size = rd16(packet + 4);
    uint16_t cid = rd16(packet + 6);
    if ((size_t)acl_size + 4 > size || (size_t)l2cap_size + 4 > acl_size)
        return true;
    if (cid == BLE_L2CAP_SIGNAL)
        signal_input(host, packet + 8, l2cap_size);
    else if (cid == BLE_L2CAP_ATT && host->state == BLE_HOST_ENCRYPTING) {
        if (host->warmup == 2 && l2cap_size && packet[8] == 0x03)
            host->wait_ticks = BLE_WARM_TICKS;
    } else if (cid == BLE_L2CAP_ATT)
        handle_att(host, packet + 8, l2cap_size);
    else if (cid == 6)
        smp_input(host, packet + 8, l2cap_size);
    return true;
}
