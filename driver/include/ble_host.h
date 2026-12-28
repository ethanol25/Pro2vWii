#ifndef PRO2VWII_BLE_HOST_H
#define PRO2VWII_BLE_HOST_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    bool (*command)(uint16_t opcode, const uint8_t *data, uint8_t length, void *context);
    bool (*acl)(uint16_t handle, uint16_t cid, const uint8_t *data, uint16_t length, void *context);
    void (*report)(const uint8_t *data, size_t length, void *context);
    void *context;
    // optional, true = another host has this pad
    bool (*taken)(const uint8_t address[6], void *context);
} BleHostCallbacks;

typedef enum {
    BLE_HOST_IDLE,
    BLE_HOST_LOCAL_ADDRESS,
    BLE_HOST_EVENT_MASK,
    BLE_HOST_SCAN_RESET,
    BLE_HOST_SCAN_PARAMS,
    BLE_HOST_SCAN_ENABLE,
    BLE_HOST_SCANNING,
    BLE_HOST_SCAN_DISABLE,
    BLE_HOST_CONNECT,
    BLE_HOST_CONNECTING,
    BLE_HOST_PAIRING,
    BLE_HOST_ENCRYPTING,
    BLE_HOST_SERVICES,
    BLE_HOST_CHARACTERISTICS,
    BLE_HOST_DESCRIPTORS,
    BLE_HOST_REPORT_REFERENCE,
    BLE_HOST_NOTIFY_ENABLE,
    BLE_HOST_READY,
    BLE_HOST_SECURITY_REQUIRED,
    BLE_HOST_FAILED
} BleHostState;

typedef struct {
    uint16_t characteristic;
    uint16_t value;
    uint16_t cccd;
    uint16_t reference;
    uint8_t report_id;
    uint8_t report_type;
} BleHostReport;

typedef enum {
    BLE_PAIR_NONE,
    BLE_PAIR_RESPONSE,
    BLE_PAIR_ID_RAND_1,
    BLE_PAIR_ID_RAND_2,
    BLE_PAIR_RAND_1,
    BLE_PAIR_RAND_2,
    BLE_PAIR_CONFIRM_1,
    BLE_PAIR_CONFIRM_2,
    BLE_PAIR_PEER_CONFIRM,
    BLE_PAIR_PEER_RANDOM,
    BLE_PAIR_VERIFY_1,
    BLE_PAIR_VERIFY_2,
    BLE_PAIR_STK,
    BLE_PAIR_ENCRYPT
} BlePairState;

typedef struct {
    BleHostCallbacks callbacks;
    BleHostState state;
    uint16_t command_opcode;
    uint16_t wait_ticks;
    bool cancel_sent;
    // short scan windows
    bool light_scan;
    // link checks sent so far
    uint8_t probes;
    // 0 idle, 1 silent after the connect, 2 mtu asked
    uint8_t warmup;
    // speed the pad asked for: 0 none, 1 to answer, 2 to apply, 3 done
    uint8_t speed;
    uint8_t speed_id;
    uint8_t speed_params[8];
    uint16_t fail_opcode;
    uint8_t fail_status;
    uint32_t adv_count;
    uint16_t handle;
    uint16_t service_start;
    uint16_t service_end;
    uint16_t next_attribute;
    BlePairState pairing;
    uint8_t local_address[6];
    uint8_t peer_address[6];
    uint8_t pairing_request[7];
    uint8_t pairing_response[7];
    uint8_t initiator_random[16];
    uint8_t responder_random[16];
    uint8_t responder_confirm[16];
    uint8_t identity_key[16];
    uint8_t long_term_key[16];
    uint8_t peer_diversifier[2];
    uint8_t peer_rand[8];
    uint8_t key_distribution_stage;
    bool long_term_key_received;
    bool bond_available;
    uint8_t aes_input[16];
    uint8_t aes_output[16];
    uint8_t aes_p1[16];
    uint8_t aes_p2[16];
    uint8_t aes_verifying;
    uint8_t peer_address_valid;
    uint8_t peer_address_type;
    uint8_t num_reports;
    uint8_t current_report;
    BleHostReport reports[8];
} BleHost;

// addr in hci order, ediv as on air
bool ble_host_add_bond(const uint8_t address[6], uint8_t address_type, const uint8_t ltk[16],
                       const uint8_t rand[8], const uint8_t ediv[2]);
void ble_host_clear_bonds(void);
// NULL past the end
const uint8_t *ble_host_bond_address(unsigned index);
// what the wii asked for, NULL = reset default
void ble_host_set_event_mask(const uint8_t mask[8]);
void ble_host_init(BleHost *host, const BleHostCallbacks *callbacks);
bool ble_host_start(BleHost *host);
bool ble_host_disconnect(BleHost *host);
// connecting, nobody else may send
bool ble_host_needs_silence(const BleHost *host);
// every 10 ms
void ble_host_tick(BleHost *host);
bool ble_host_hci_event(BleHost *host, uint8_t *event, size_t size);
bool ble_host_acl_input(BleHost *host, const uint8_t *packet, size_t size);

#endif
