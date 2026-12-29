#include <string.h>

#include "bloopair_compat.h"
#include "button_map.h"
#include "files.h"
#include "hci.h"
#include "injmessage.h"
#include "l2cap.h"
#include "syscalls.h"
#include "utils.h"
#include "wiimote.h"
#include "wiimote_crypto.h"
#include "wupc_bridge.h"
#include "pro2_log.h"

#define WUPC_BRIDGE_MAX_CONNECTIONS 4
#define WUPC_BRIDGE_MAX_KNOWN       8
#define WUPC_NAME                   "Nintendo RVL-CNT-01-UC"
#define WIIMOTE_NAME                "Nintendo RVL-CNT-01"
#define XBOX_NAME                   "Xbox Wireless Controller"
#define DEVICE_WUPC                 1u
#define DEVICE_XBOX_CLASSIC         2u
#define CENTER_REPORTS              50

typedef struct {
    bool valid;
    bool pending;
    u16 psm;
    u16 host_cid;
    u16 controller_cid;
    u8 pending_ident;
} wupc_channel_t;

typedef struct {
    bool used;
    bool is_wupc;
    u8 device_type;
    BloopairReportBuffer bloopair_input;
    bdaddr_t bdaddr;
    u16 virt_handle;

    wupc_channel_t hid_control;
    wupc_channel_t hid_interrupt;

    u8 reporting_mode;
    bool reporting_continuous;
    u8 leds;
    bool rumble;

    bool calibrated;
    u16 axis_center[4];
    u8 battery;
    u8 extra;
    // plain remote held sideways, no extension
    bool sideways;
    bool shake;
    bool ir;
    // right stick was used, held upright now
    bool pointing;
    s16 pointer_x, pointer_y;

    struct wiimote_extension_registers_t extension_regs;
    struct wiimote_encryption_key_t extension_key;
    bool extension_key_dirty;
    // reports left with centered sticks
    u8 center_reports;
} wupc_bridge_state_t;

static wupc_bridge_state_t s_states[WUPC_BRIDGE_MAX_CONNECTIONS];
static bdaddr_t s_known_wupc[WUPC_BRIDGE_MAX_KNOWN];
static u8 s_known_controller_type[WUPC_BRIDGE_MAX_KNOWN];

void wupc_bridge_reset_connections(void)
{
    memset(s_states, 0, sizeof(s_states));
}

void wupc_bridge_init(void)
{
    wupc_bridge_reset_connections();
    memset(s_known_controller_type, 0, sizeof(s_known_controller_type));
}

static bool bdaddr_equal(const bdaddr_t *a, const bdaddr_t *b)
{
    return memcmp(a, b, sizeof(*a)) == 0;
}

#ifndef PRO2VWII_VC
static u8 known_controller_type(const bdaddr_t *bdaddr)
{
    for (int i = 0; i < WUPC_BRIDGE_MAX_KNOWN; ++i) {
        if (s_known_controller_type[i] && bdaddr_equal(&s_known_wupc[i], bdaddr))
            return s_known_controller_type[i];
    }
    return 0;
}
#endif

static void remember_controller(const bdaddr_t *bdaddr, u8 type)
{
#ifdef PRO2VWII_VC
    // nobody asks there
    return;
#endif
    for (int i = 0; i < WUPC_BRIDGE_MAX_KNOWN; ++i) {
        if (s_known_controller_type[i] && bdaddr_equal(&s_known_wupc[i], bdaddr)) {
            s_known_controller_type[i] = type;
            return;
        }
    }
    for (int i = 0; i < WUPC_BRIDGE_MAX_KNOWN; ++i) {
        if (!s_known_controller_type[i]) {
            s_known_wupc[i] = *bdaddr;
            s_known_controller_type[i] = type;
            return;
        }
    }
}

void wupc_bridge_remember_paired(const bdaddr_t *bdaddr)
{
    remember_controller(bdaddr, DEVICE_WUPC);
}

void wupc_bridge_remember_paired_xbox(const bdaddr_t *bdaddr)
{
    remember_controller(bdaddr, DEVICE_XBOX_CLASSIC);
}

static wupc_bridge_state_t *find_state_by_handle(u16 virt_handle)
{
    for (int i = 0; i < WUPC_BRIDGE_MAX_CONNECTIONS; ++i) {
        if (s_states[i].used && s_states[i].virt_handle == virt_handle)
            return &s_states[i];
    }
    return NULL;
}

static wupc_bridge_state_t *find_state_by_bdaddr(const bdaddr_t *bdaddr)
{
    for (int i = 0; i < WUPC_BRIDGE_MAX_CONNECTIONS; ++i) {
        if (s_states[i].used && bdaddr_equal(&s_states[i].bdaddr, bdaddr))
            return &s_states[i];
    }
    return NULL;
}

static u8 calibration_checksum(const u8 *data, u8 size)
{
    u8 sum = 0x55;
    for (u8 i = 0; i < size; ++i)
        sum += data[i];
    return sum;
}

static void build_eeprom_calibration(u8 out[42])
{
    static const u8 ir_calibration[10] = {
        IR_LOW_X & 0xff,
        IR_LOW_Y & 0xff,
        ((IR_LOW_Y & 0x300) >> 2) | ((IR_LOW_X & 0x300) >> 4) |
            ((IR_LOW_Y & 0x300) >> 6) | ((IR_HIGH_X & 0x300) >> 8),
        IR_HIGH_X & 0xff,
        IR_LOW_Y & 0xff,
        IR_HIGH_X & 0xff,
        IR_HIGH_Y & 0xff,
        ((IR_HIGH_Y & 0x300) >> 2) | ((IR_HIGH_X & 0x300) >> 4) |
            ((IR_HIGH_Y & 0x300) >> 6) | ((IR_LOW_X & 0x300) >> 8),
        IR_LOW_X & 0xff,
        IR_HIGH_Y & 0xff,
    };
    static const u8 accel_calibration[9] = {
        ACCEL_ZERO_G >> 2,
        ACCEL_ZERO_G >> 2,
        ACCEL_ZERO_G >> 2,
        ((ACCEL_ZERO_G & 3) << 4) | ((ACCEL_ZERO_G & 3) << 2) | (ACCEL_ZERO_G & 3),
        ACCEL_ONE_G >> 2,
        ACCEL_ONE_G >> 2,
        ACCEL_ONE_G >> 2,
        ((ACCEL_ONE_G & 3) << 4) | ((ACCEL_ONE_G & 3) << 2) | (ACCEL_ONE_G & 3),
        0,
    };

    memset(out, 0, 42);
    memcpy(out + 0, ir_calibration, sizeof(ir_calibration));
    out[10] = calibration_checksum(ir_calibration, sizeof(ir_calibration));
    memcpy(out + 11, ir_calibration, sizeof(ir_calibration));
    out[21] = calibration_checksum(ir_calibration, sizeof(ir_calibration));
    memcpy(out + 22, accel_calibration, sizeof(accel_calibration));
    out[31] = calibration_checksum(accel_calibration, sizeof(accel_calibration));
    memcpy(out + 32, accel_calibration, sizeof(accel_calibration));
    out[41] = calibration_checksum(accel_calibration, sizeof(accel_calibration));
}

static void reset_extension(wupc_bridge_state_t *state)
{
    u8 analog[BM_CLASSIC_ANALOG_AXIS__NUM] = { 0x80, 0x80, 0x80, 0x80 };
    struct wiimote_extension_data_format_classic_t classic;

    memset(&state->extension_regs, 0, sizeof(state->extension_regs));
    memset(&state->extension_key, 0, sizeof(state->extension_key));
    state->extension_key_dirty = true;
    state->center_reports = CENTER_REPORTS;
    memcpy(state->extension_regs.identifier,
           files_classic_pro() ? EXP_ID_CODE_CLASSIC_PRO : EXP_ID_CODE_CLASSIC_CONTROLLER,
           sizeof(state->extension_regs.identifier));
    bm_classic_format(&classic, 0, analog);
    memcpy(state->extension_regs.controller_data, &classic, sizeof(classic));
}

static void init_protocol_state(wupc_bridge_state_t *state)
{
    state->hid_control.valid = false;
    state->hid_interrupt.valid = false;
    state->reporting_mode = INPUT_REPORT_ID_BTN;
    state->reporting_continuous = false;
    state->leds = 0;
    state->rumble = false;
    state->calibrated = false;
    memset(state->axis_center, 0, sizeof(state->axis_center));
    state->battery = 4;
    state->extra = 0;
    reset_extension(state);
}

static wupc_channel_t *channel_for_psm(wupc_bridge_state_t *state, u16 psm)
{
    if (psm == L2CAP_PSM_HID_CNTL)
        return &state->hid_control;
    if (psm == L2CAP_PSM_HID_INTR)
        return &state->hid_interrupt;
    return NULL;
}

static wupc_channel_t *channel_for_controller_cid(wupc_bridge_state_t *state, u16 cid)
{
    if (state->hid_control.valid && state->hid_control.controller_cid == cid)
        return &state->hid_control;
    if (state->hid_interrupt.valid && state->hid_interrupt.controller_cid == cid)
        return &state->hid_interrupt;
    return NULL;
}

static u16 read_le16(const u8 *p)
{
    return (u16)p[0] | ((u16)p[1] << 8);
}

static s16 clamp_axis(s32 value)
{
    if (value > 32767)
        return 32767;
    if (value < -32768)
        return -32768;
    return (s16)value;
}

static void update_classic_from_bloopair(wupc_bridge_state_t *state,
                                         const BloopairReportBuffer *report)
{
    u8 analog[BM_CLASSIC_ANALOG_AXIS__NUM];
    u16 buttons;
    struct wiimote_extension_data_format_classic_t classic;
    BloopairReportBuffer shown = *report;

    state->bloopair_input = *report;
    if (state->center_reports)
        shown.left_stick_x = shown.left_stick_y = shown.right_stick_x = shown.right_stick_y = 0;
    bloopair_compat_map_classic(&shown, &buttons, analog);
    bm_classic_format(&classic, buttons, analog);
    memcpy(state->extension_regs.controller_data, &classic, sizeof(classic));
}

static void update_classic_from_wupc(wupc_bridge_state_t *state, const u8 *report, u16 size)
{
    u16 raw_axis[4];
    s16 axis[4];
    u16 raw_buttons;
    BloopairReportBuffer normalized = {0};

    if (size < 22 || report[0] != INPUT_REPORT_ID_EXP21)
        return;

    raw_axis[0] = read_le16(&report[1]);
    raw_axis[1] = read_le16(&report[5]);
    raw_axis[2] = read_le16(&report[3]);
    raw_axis[3] = read_le16(&report[7]);

    if (!state->calibrated) {
        memcpy(state->axis_center, raw_axis, sizeof(raw_axis));
        state->calibrated = true;
    }

    for (int i = 0; i < 4; ++i) {
        axis[i] = clamp_axis(((s32)raw_axis[i] - state->axis_center[i]) * 24);
    }

    raw_buttons = ((u16)report[9] << 8) | report[10];
    normalized.buttons = (u16)~raw_buttons;
    normalized.left_stick_x = (s16)((s32)axis[0] * 1140 / 32768);
    normalized.left_stick_y = (s16)((s32)axis[1] * 1140 / 32768);
    normalized.right_stick_x = (s16)((s32)axis[2] * 1140 / 32768);
    normalized.right_stick_y = (s16)((s32)axis[3] * 1140 / 32768);
    state->extra = (u8)~report[11];
    state->battery = (state->extra >> 4) & 0x7;

    update_classic_from_bloopair(state, &normalized);
}

static int send_hid_input(wupc_bridge_state_t *state, u8 report_id, const void *data, u16 size)
{
    u8 packet[WIIMOTE_MAX_PAYLOAD];

    if (!state->hid_interrupt.valid || !state->hid_interrupt.host_cid)
        return -1;
    if (size > sizeof(packet) - 2)
        return -1;

    packet[0] = (HID_TYPE_DATA << 4) | HID_PARAM_INPUT;
    packet[1] = report_id;
    if (size)
        memcpy(&packet[2], data, size);
    return inject_l2cap_packet(state->virt_handle, state->hid_interrupt.host_cid, packet, size + 2);
}

static void send_ack(wupc_bridge_state_t *state, u8 report_id, u8 error)
{
    struct wiimote_input_report_ack_t ack;
    memset(&ack, 0, sizeof(ack));
    ack.rpt_id = report_id;
    ack.error_code = error;
    send_hid_input(state, INPUT_REPORT_ID_ACK, &ack, sizeof(ack));
}

static void send_status(wupc_bridge_state_t *state)
{
    struct wiimote_input_report_status_t status;
    u16 battery = state->battery >= 4 ? 0xff : (u16)state->battery * 0x40;

    memset(&status, 0, sizeof(status));
    status.leds = state->leds;
    status.extension = !state->sideways;
    status.ir = state->sideways && state->ir;
    status.battery_low = state->battery == 0;
    status.battery = (u8)battery;
    send_hid_input(state, INPUT_REPORT_ID_STATUS, &status, sizeof(status));
}

static void complete_consumed_host_packet(wupc_bridge_state_t *state)
{
    u16 packets = 1;
    inject_hci_event_num_compl_pkts(1, &state->virt_handle, &packets);
}

static bool extension_read(wupc_bridge_state_t *state, void *dst, u16 address, u16 size)
{
    if ((u32)address + size > sizeof(state->extension_regs))
        return false;

    memcpy(dst, (u8 *)&state->extension_regs + address, size);
    if (state->extension_regs.encryption == ENCRYPTION_ENABLED) {
        if (state->extension_key_dirty) {
            wiimote_crypto_generate_key_from_extension_key_data(
                &state->extension_key, state->extension_regs.encryption_key_data);
            state->extension_key_dirty = false;
        }
        wiimote_crypto_encrypt(dst, &state->extension_key, address, size);
    }
    return true;
}

static bool extension_write(wupc_bridge_state_t *state, const void *src, u16 address, u16 size)
{
    if ((u32)address + size > sizeof(state->extension_regs))
        return false;

    if ((address + size > ENCRYPTION_KEY_DATA_BEGIN) && (address < ENCRYPTION_KEY_DATA_END))
        state->extension_key_dirty = true;
    memcpy((u8 *)&state->extension_regs + address, src, size);
    // the wii takes the first position as the center
    state->center_reports = CENTER_REPORTS;
    return true;
}

static u8 read_memory(wupc_bridge_state_t *state, void *dst, u8 space, u8 slave, u16 address,
                      u16 size)
{
    memset(dst, 0, size);

    if (space == ADDRESS_SPACE_EEPROM) {
        u8 calibration[42];

        if ((u32)address + size > EEPROM_FREE_SIZE)
            return ERROR_CODE_INVALID_ADDRESS;
        if (address < sizeof(calibration)) {
            u16 copy_end = address + size;
            build_eeprom_calibration(calibration);
            if (copy_end > sizeof(calibration))
                copy_end = sizeof(calibration);
            memcpy(dst, calibration + address, copy_end - address);
        }
        return ERROR_CODE_SUCCESS;
    }

    if (space != ADDRESS_SPACE_I2C_BUS && space != ADDRESS_SPACE_I2C_BUS_ALT)
        return ERROR_CODE_INVALID_SPACE;

    if (slave == EEPROM_I2C_ADDR)
        return ERROR_CODE_INVALID_ADDRESS;
    if (slave == EXTENSION_I2C_ADDR)
        return !state->sideways && extension_read(state, dst, address, size) ? ERROR_CODE_SUCCESS : ERROR_CODE_NACK;
    if (slave == CAMERA_I2C_ADDR)
        return ((u32)address + size <= 0x100) ? ERROR_CODE_SUCCESS : ERROR_CODE_NACK;

    return ERROR_CODE_NACK;
}

static u8 write_memory(wupc_bridge_state_t *state, const void *src, u8 space, u8 slave,
                       u16 address, u16 size)
{
    if (space == ADDRESS_SPACE_EEPROM)
        return ((u32)address + size <= EEPROM_FREE_SIZE) ? ERROR_CODE_SUCCESS
                                                         : ERROR_CODE_INVALID_ADDRESS;

    if (space != ADDRESS_SPACE_I2C_BUS && space != ADDRESS_SPACE_I2C_BUS_ALT)
        return ERROR_CODE_INVALID_SPACE;

    if (slave == EEPROM_I2C_ADDR)
        return ERROR_CODE_INVALID_ADDRESS;
    if (slave == EXTENSION_I2C_ADDR)
        return !state->sideways && extension_write(state, src, address, size) ? ERROR_CODE_SUCCESS : ERROR_CODE_NACK;
    if (slave == CAMERA_I2C_ADDR)
        return ((u32)address + size <= 0x100) ? ERROR_CODE_SUCCESS : ERROR_CODE_NACK;

    return ERROR_CODE_NACK;
}

static void handle_read_request(wupc_bridge_state_t *state,
                                const struct wiimote_output_report_read_data_t *read)
{
    u16 address = read->address;
    u16 remaining = read->size;

    if (!remaining)
        return;

    while (remaining) {
        struct wiimote_input_report_read_data_t reply;
        u16 chunk = remaining > sizeof(reply.data) ? sizeof(reply.data) : remaining;
        u8 error;

        memset(&reply, 0, sizeof(reply));
        error = read_memory(state, reply.data, read->space, read->slave_address, address, chunk);
        if (error != ERROR_CODE_SUCCESS)
            chunk = sizeof(reply.data);

        reply.size_minus_one = chunk - 1;
        reply.error = error;
        reply.address = address;
        send_hid_input(state, INPUT_REPORT_ID_READ_DATA_REPLY, &reply, sizeof(reply));

        if (error != ERROR_CODE_SUCCESS)
            break;
        address += chunk;
        remaining -= chunk;
    }
}

static void handle_write_request(wupc_bridge_state_t *state,
                                 const struct wiimote_output_report_write_data_t *write)
{
    u8 error = ERROR_CODE_SUCCESS;

    if (!write->size || write->size > sizeof(write->data))
        return;

    error = write_memory(state, write->data, write->space, write->slave_address, write->address,
                         write->size);
    send_ack(state, OUTPUT_REPORT_ID_WRITE_DATA, error);
}

static void note_connect_request(wupc_bridge_state_t *state, u8 ident, u16 psm, u16 scid,
                                 bool from_host)
{
    wupc_channel_t *channel = channel_for_psm(state, psm);
    if (!channel)
        return;

    channel->valid = true;
    channel->psm = psm;
    channel->pending = true;
    channel->pending_ident = ident;
    if (from_host)
        channel->host_cid = scid;
    else
        channel->controller_cid = scid;
}

static void note_connect_response(wupc_bridge_state_t *state, u8 ident,
                                  const l2cap_con_rsp_cp *rsp, bool from_host)
{
    u16 dcid = le16toh(rsp->dcid);
    u16 scid = le16toh(rsp->scid);
    u16 result = le16toh(rsp->result);
    wupc_channel_t *channels[2] = { &state->hid_control, &state->hid_interrupt };

    if (result != L2CAP_SUCCESS)
        return;

    for (int i = 0; i < 2; ++i) {
        wupc_channel_t *channel = channels[i];
        if (!channel->valid)
            continue;

        if (from_host) {
            if (channel->controller_cid == scid ||
                (channel->pending && channel->pending_ident == ident)) {
                channel->host_cid = dcid;
                channel->controller_cid = scid;
                channel->pending = false;
                return;
            }
        } else if (channel->host_cid == scid ||
                   (channel->pending && channel->pending_ident == ident)) {
            channel->controller_cid = dcid;
            channel->host_cid = scid;
            channel->pending = false;
            return;
        }
    }
}

static void inspect_signal_packet(wupc_bridge_state_t *state, const u8 *payload, u16 size,
                                  bool from_host)
{
    while (size >= sizeof(l2cap_cmd_hdr_t)) {
        const l2cap_cmd_hdr_t *hdr = (const void *)payload;
        u16 cmd_size = le16toh(hdr->length);
        const u8 *data = payload + sizeof(*hdr);

        if (sizeof(*hdr) + cmd_size > size)
            return;

        if (hdr->code == L2CAP_CONNECT_REQ && cmd_size >= sizeof(l2cap_con_req_cp)) {
            const l2cap_con_req_cp *req = (const void *)data;
            note_connect_request(state, hdr->ident, le16toh(req->psm), le16toh(req->scid),
                                 from_host);
        } else if (hdr->code == L2CAP_CONNECT_RSP && cmd_size >= sizeof(l2cap_con_rsp_cp)) {
            note_connect_response(state, hdr->ident, (const void *)data, from_host);
        }

        payload += sizeof(*hdr) + cmd_size;
        size -= sizeof(*hdr) + cmd_size;
    }
}

static wupc_channel_t *channel_for_host_cid(wupc_bridge_state_t *state, u16 cid)
{
    if (state->hid_control.valid && state->hid_control.host_cid == cid)
        return &state->hid_control;
    if (state->hid_interrupt.valid && state->hid_interrupt.host_cid == cid)
        return &state->hid_interrupt;
    return NULL;
}

static void consume_host_packet(wupc_bridge_state_t *state, bool *fwd_to_usb)
{
    *fwd_to_usb = false;
    complete_consumed_host_packet(state);
}

static void handle_hid_output(wupc_bridge_state_t *state, u8 *payload, u16 size,
                              bool *fwd_to_usb)
{
    u8 transaction;
    u8 report_id;
    u8 *data;
    u16 data_size;

    if (size < 2)
        return;

    transaction = payload[0];
    if (transaction != ((HID_TYPE_DATA << 4) | HID_PARAM_OUTPUT) &&
        transaction != ((HID_TYPE_SET_REPORT << 4) | HID_PARAM_OUTPUT))
        return;

    report_id = payload[1];
    data = &payload[2];
    data_size = size - 2;

    switch (report_id) {
    case OUTPUT_REPORT_ID_RUMBLE:
        if (data_size >= 1) {
            state->rumble = (data[0] & 1) != 0;
            payload[1] = OUTPUT_REPORT_ID_LED;
            data[0] = (state->leds << 4) | state->rumble;
        }
        break;

    case OUTPUT_REPORT_ID_LED:
        if (data_size >= sizeof(struct wiimote_output_report_led_t)) {
            struct wiimote_output_report_led_t *led = (void *)data;
            bool ack = led->ack;
            state->leds = led->leds;
            state->rumble = led->rumble;
            led->ack = 0;
            if (ack)
                send_ack(state, OUTPUT_REPORT_ID_LED, ERROR_CODE_SUCCESS);
        }
        break;

    case OUTPUT_REPORT_ID_REPORT_MODE:
        if (data_size >= sizeof(struct wiimote_output_report_mode_t)) {
            struct wiimote_output_report_mode_t *mode = (void *)data;
            bool ack = mode->ack;
            state->reporting_mode = mode->mode;
            state->reporting_continuous = mode->continuous;
            // pads only take 12 00 3d
            data[0] = 0;
            data[1] = INPUT_REPORT_ID_EXP21;
            if (ack)
                send_ack(state, OUTPUT_REPORT_ID_REPORT_MODE, ERROR_CODE_SUCCESS);
        }
        break;

    case OUTPUT_REPORT_ID_STATUS:
        send_status(state);
        consume_host_packet(state, fwd_to_usb);
        break;

    case OUTPUT_REPORT_ID_WRITE_DATA:
        if (data_size >= sizeof(struct wiimote_output_report_write_data_t))
            handle_write_request(state, (const void *)data);
        consume_host_packet(state, fwd_to_usb);
        break;

    case OUTPUT_REPORT_ID_READ_DATA:
        if (data_size >= sizeof(struct wiimote_output_report_read_data_t))
            handle_read_request(state, (const void *)data);
        consume_host_packet(state, fwd_to_usb);
        break;

    case OUTPUT_REPORT_ID_IR_ENABLE:
    case OUTPUT_REPORT_ID_SPEAKER_ENABLE:
    case OUTPUT_REPORT_ID_SPEAKER_MUTE:
    case OUTPUT_REPORT_ID_IR_ENABLE2:
        if (data_size >= sizeof(struct wiimote_output_report_enable_feature_t)) {
            const struct wiimote_output_report_enable_feature_t *feature = (const void *)data;
            if (report_id == OUTPUT_REPORT_ID_IR_ENABLE)
                state->ir = feature->enable;
            if (feature->ack)
                send_ack(state, report_id, ERROR_CODE_SUCCESS);
        }
        consume_host_packet(state, fwd_to_usb);
        break;

    case OUTPUT_REPORT_ID_SPEAKER_DATA:
        consume_host_packet(state, fwd_to_usb);
        break;

    default:
        break;
    }
}

#define STICK_PUSHED 570
#define SHAKE_SIDEWAYS (BTN(BLOOPAIR_PRO_TRIGGER_L) | BTN(BLOOPAIR_PRO_TRIGGER_R) | \
                        BTN(BLOOPAIR_PRO_TRIGGER_ZL) | BTN(BLOOPAIR_PRO_TRIGGER_ZR))
#define SHAKE_POINTING (BTN(BLOOPAIR_PRO_TRIGGER_L) | BTN(BLOOPAIR_PRO_TRIGGER_R))

static u16 remote_buttons(const BloopairReportBuffer *in, bool pointing)
{
    // sideways: turned left, up = left. pointing: zl and zr press while the thumb aims
    static const struct { u8 pro; u16 remote[2]; } map[] = {
        { BLOOPAIR_PRO_BUTTON_LEFT, { WIIMOTE_BUTTON_UP, WIIMOTE_BUTTON_LEFT } },
        { BLOOPAIR_PRO_BUTTON_RIGHT, { WIIMOTE_BUTTON_DOWN, WIIMOTE_BUTTON_RIGHT } },
        { BLOOPAIR_PRO_BUTTON_UP, { WIIMOTE_BUTTON_RIGHT, WIIMOTE_BUTTON_UP } },
        { BLOOPAIR_PRO_BUTTON_DOWN, { WIIMOTE_BUTTON_LEFT, WIIMOTE_BUTTON_DOWN } },
        { BLOOPAIR_PRO_BUTTON_A, { WIIMOTE_BUTTON_TWO, WIIMOTE_BUTTON_A } },
        { BLOOPAIR_PRO_BUTTON_B, { WIIMOTE_BUTTON_ONE, WIIMOTE_BUTTON_B } },
        { BLOOPAIR_PRO_BUTTON_X, { WIIMOTE_BUTTON_A, WIIMOTE_BUTTON_ONE } },
        { BLOOPAIR_PRO_BUTTON_Y, { WIIMOTE_BUTTON_B, WIIMOTE_BUTTON_TWO } },
        { BLOOPAIR_PRO_TRIGGER_ZR, { 0, WIIMOTE_BUTTON_A } },
        { BLOOPAIR_PRO_TRIGGER_ZL, { 0, WIIMOTE_BUTTON_B } },
        { BLOOPAIR_PRO_BUTTON_PLUS, { WIIMOTE_BUTTON_PLUS, WIIMOTE_BUTTON_PLUS } },
        { BLOOPAIR_PRO_BUTTON_MINUS, { WIIMOTE_BUTTON_MINUS, WIIMOTE_BUTTON_MINUS } },
        { BLOOPAIR_PRO_BUTTON_HOME, { WIIMOTE_BUTTON_HOME, WIIMOTE_BUTTON_HOME } },
    };
    u32 pressed = in->buttons;
    u16 out = 0;

    if (in->left_stick_x < -STICK_PUSHED)
        pressed |= BTN(BLOOPAIR_PRO_BUTTON_LEFT);
    if (in->left_stick_x > STICK_PUSHED)
        pressed |= BTN(BLOOPAIR_PRO_BUTTON_RIGHT);
    if (in->left_stick_y > STICK_PUSHED)
        pressed |= BTN(BLOOPAIR_PRO_BUTTON_UP);
    if (in->left_stick_y < -STICK_PUSHED)
        pressed |= BTN(BLOOPAIR_PRO_BUTTON_DOWN);
    for (u32 i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
        if (pressed & BTN(map[i].pro))
            out |= map[i].remote[pointing];
    }
    return out;
}

static bool shaking(const wupc_bridge_state_t *state)
{
    return state->sideways && (state->bloopair_input.buttons & (state->pointing ? SHAKE_POINTING : SHAKE_SIDEWAYS));
}

#define POINTER_DEADZONE 120

// 1/16 dots, whole screen in 0.7 s
static s16 pointer_move(s16 position, s16 stick, s16 low, s16 high)
{
    s32 speed = stick < 0 ? -stick : stick;

    speed = speed < POINTER_DEADZONE ? 0 : (speed * speed) >> 13;
    // the camera sees it mirrored
    s32 moved = position + (stick < 0 ? speed : -speed);
    if (moved < low * 16)
        return low * 16;
    if (moved > high * 16)
        return high * 16;
    return moved;
}

// right stick = pointer, press it to go back to sideways
static void check_pointing(wupc_bridge_state_t *state)
{
    const BloopairReportBuffer *in = &state->bloopair_input;

    if (in->buttons & BTN(BLOOPAIR_PRO_BUTTON_STICK_R))
        state->pointing = false;
    else if ((u32)(in->right_stick_x + STICK_PUSHED) > 2 * STICK_PUSHED ||
             (u32)(in->right_stick_y + STICK_PUSHED) > 2 * STICK_PUSHED)
        state->pointing = true;
    if (!state->pointing) {
        state->pointer_x = IR_CENTER_X * 16;
        state->pointer_y = IR_CENTER_Y * 16;
    }
}

// both ends of the sensor bar
static void write_pointer(wupc_bridge_state_t *state, u8 *ir, u8 size)
{
    const BloopairReportBuffer *in = &state->bloopair_input;

    state->pointer_x = pointer_move(state->pointer_x, in->right_stick_x,
                                    IR_DOT_CENTER_MIN_X, IR_DOT_CENTER_MAX_X);
    state->pointer_y = pointer_move(state->pointer_y, in->right_stick_y,
                                    IR_DOT_CENTER_MIN_Y, IR_DOT_CENTER_MAX_Y);

    u16 y = state->pointer_y / 16 + (files_sensor_bar_on_top() ? IR_VERTICAL_OFFSET : -IR_VERTICAL_OFFSET);
    u16 a = state->pointer_x / 16 - IR_HORIZONTAL_OFFSET;
    u16 b = state->pointer_x / 16 + IR_HORIZONTAL_OFFSET;
    ir[0] = a;
    ir[1] = y;
    ir[2] = (y >> 8) << 6 | (a >> 8) << 4;
    ir[3] = b;
    ir[4] = y;
    if (size == 12) {
        // 3 bytes a dot
        ir[2] |= IR_DOT_SIZE;
        ir[5] = (y >> 8) << 6 | (b >> 8) << 4 | IR_DOT_SIZE;
    } else {
        // 5 bytes a pair
        ir[2] |= (y >> 8) << 2 | b >> 8;
    }
}

static u32 rewrite_status_packet(wupc_bridge_state_t *state, hci_acldata_hdr_t *acl,
                                 l2cap_hdr_t *l2cap, u8 *payload)
{
    struct wiimote_input_report_status_t status;
    u16 battery = state->battery >= 4 ? 0xff : (u16)state->battery * 0x40;
    u16 hid_size = 2 + sizeof(status);
    u16 acl_size = sizeof(*l2cap) + hid_size;

    memset(&status, 0, sizeof(status));
    status.leds = state->leds;
    status.extension = 1;
    status.battery_low = state->battery == 0;
    status.battery = (u8)battery;

    payload[0] = (HID_TYPE_DATA << 4) | HID_PARAM_INPUT;
    payload[1] = INPUT_REPORT_ID_STATUS;
    memcpy(&payload[2], &status, sizeof(status));
    l2cap->length = htole16(hid_size);
    acl->length = htole16(acl_size);
    return sizeof(*acl) + acl_size;
}

static u32 rewrite_input_packet(wupc_bridge_state_t *state, hci_acldata_hdr_t *acl,
                                l2cap_hdr_t *l2cap, u8 *payload)
{
    u8 report_data[CONTROLLER_DATA_BYTES];
    u16 buttons = 0;
    bool has_btn;
    u8 acc_size, acc_offset;
    u8 ext_size, ext_offset;
    u8 ir_size, ir_offset;
    u8 report_size;
    u8 mode = state->reporting_mode;
    u16 hid_size;
    u16 acl_size;

    if (mode == INPUT_REPORT_ID_REPORT_DISABLED)
        return 0;

    switch (mode) {
    case INPUT_REPORT_ID_BTN:
    case INPUT_REPORT_ID_BTN_ACC:
    case INPUT_REPORT_ID_BTN_EXP8:
    case INPUT_REPORT_ID_BTN_ACC_IR:
    case INPUT_REPORT_ID_BTN_EXP19:
    case INPUT_REPORT_ID_BTN_ACC_EXP:
    case INPUT_REPORT_ID_BTN_IR_EXP:
    case INPUT_REPORT_ID_BTN_ACC_IR_EXP:
    case INPUT_REPORT_ID_EXP21:
        break;
    default:
        mode = INPUT_REPORT_ID_BTN_EXP19;
        break;
    }

    if (state->sideways)
        check_pointing(state);
    memset(report_data, 0, sizeof(report_data));
    has_btn = input_report_has_btn(mode);
    acc_size = input_report_acc_size(mode);
    acc_offset = input_report_acc_offset(mode);
    ext_size = input_report_ext_size(mode);
    ext_offset = input_report_ext_offset(mode);
    ir_size = input_report_ir_size(mode);
    ir_offset = input_report_ir_offset(mode);
    report_size = (has_btn ? 2 : 0) + acc_size + ext_size + ir_size;

    if (state->sideways)
        buttons = remote_buttons(&state->bloopair_input, state->pointing);

    if (acc_size) {
        u16 ax = ACCEL_ZERO_G;
        u16 ay = ACCEL_ZERO_G;
        u16 az = ACCEL_ONE_G;
        if (shaking(state)) {
            // about 3 g each way
            state->shake = !state->shake;
            ay = az = state->shake ? 0x3f0 : 0x010;
        }
        report_data[acc_offset + 0] = (ax >> 2) & 0xff;
        report_data[acc_offset + 1] = (ay >> 2) & 0xff;
        report_data[acc_offset + 2] = (az >> 2) & 0xff;
        buttons |= ((ax & 3) << 13) | ((ay & 2) << 4) | ((az & 2) << 5);
    }

    if (ir_size)
        memset(&report_data[ir_offset], 0xff, ir_size);
    if (ir_size && state->pointing)
        write_pointer(state, &report_data[ir_offset], ir_size);

    if (ext_size && !state->sideways) {
        if (state->center_reports) {
            BloopairReportBuffer input = state->bloopair_input;
            --state->center_reports;
            update_classic_from_bloopair(state, &input);
        }
        memcpy(&report_data[ext_offset], state->extension_regs.controller_data, ext_size);
        if (state->extension_regs.encryption == ENCRYPTION_ENABLED) {
            if (state->extension_key_dirty) {
                wiimote_crypto_generate_key_from_extension_key_data(
                    &state->extension_key, state->extension_regs.encryption_key_data);
                state->extension_key_dirty = false;
            }
            wiimote_crypto_encrypt(&report_data[ext_offset], &state->extension_key, 0, ext_size);
        }
    }

    if (has_btn)
        memcpy(report_data, &buttons, sizeof(buttons));

    payload[0] = (HID_TYPE_DATA << 4) | HID_PARAM_INPUT;
    payload[1] = mode;
    memcpy(&payload[2], report_data, report_size);

    hid_size = 2 + report_size;
    acl_size = sizeof(*l2cap) + hid_size;
    l2cap->length = htole16(hid_size);
    acl->length = htole16(acl_size);
    return sizeof(*acl) + acl_size;
}

void wupc_bridge_handle_remote_name_event(hci_remote_name_req_compl_ep *event)
{
    // suffix = type for sysconf
    static const char xbox_alias[] = "Nintendo RVL-CNT-01-XB";
#ifdef PRO2VWII_VC
    // real pads live in classic_pads.c
    return;
#endif
    wupc_bridge_state_t *state;

    if (event->status != 0)
        return;
    u8 type = 0;
    if (memcmp(event->name, WUPC_NAME, sizeof(WUPC_NAME) - 1) == 0)
        type = DEVICE_WUPC;
    else if (memcmp(event->name, XBOX_NAME, sizeof(XBOX_NAME) - 1) == 0)
        type = DEVICE_XBOX_CLASSIC;
    else
        return;

    p2log("name type ");
    p2log_hex(type, 1);
    p2log("\n");
    remember_controller(&event->bdaddr, type);
    state = find_state_by_bdaddr(&event->bdaddr);
    if (state) {
        state->device_type = type;
        if (!state->is_wupc) {
            state->is_wupc = true;
            init_protocol_state(state);
        }
    }

    // wupc name already passes the 19 byte check
    if (type == DEVICE_WUPC)
        return;
    memset(event->name, 0, sizeof(event->name));
    memcpy(event->name, xbox_alias, sizeof(xbox_alias) - 1);
}

void wupc_bridge_handle_connection_complete(u16 virt_handle, const bdaddr_t *bdaddr, u8 status)
{
    wupc_bridge_state_t *state = NULL;

    files_load_pairings();
    if (status != 0)
        return;

    for (int i = 0; i < WUPC_BRIDGE_MAX_CONNECTIONS; ++i) {
        if (!s_states[i].used) {
            state = &s_states[i];
            break;
        }
    }
    if (!state)
        return;

    memset(state, 0, sizeof(*state));
    state->used = true;
    state->virt_handle = virt_handle;
    state->bdaddr = *bdaddr;
#ifndef PRO2VWII_VC
    state->device_type = known_controller_type(bdaddr);
#endif
    state->is_wupc = state->device_type != 0;
    p2log("con type ");
    p2log_hex(state->device_type, 1);
    p2log("\n");
    if (state->is_wupc) {
        init_protocol_state(state);
    }
}

static u32 rewrite_input_packet(wupc_bridge_state_t *state, hci_acldata_hdr_t *acl,
                                l2cap_hdr_t *l2cap, u8 *payload);

bool wupc_bridge_address_in_use(const bdaddr_t *bdaddr)
{
    return find_state_by_bdaddr(bdaddr) != NULL;
}

void wupc_bridge_prepare_virtual(u16 virt_handle)
{
    wupc_bridge_state_t *state = find_state_by_handle(virt_handle);
    if (!state)
        return;
    state->device_type = DEVICE_XBOX_CLASSIC;
    state->is_wupc = true;
    init_protocol_state(state);
    state->hid_control.valid = true;
    state->hid_control.psm = L2CAP_PSM_HID_CNTL;
    state->hid_control.controller_cid = 0x0040;
    state->hid_interrupt.valid = true;
    state->hid_interrupt.psm = L2CAP_PSM_HID_INTR;
    state->hid_interrupt.controller_cid = 0x0041;
}

void wupc_bridge_update_virtual(u16 virt_handle, const BloopairReportBuffer *report)
{
    wupc_bridge_state_t *state = find_state_by_handle(virt_handle);
    if (state && state->is_wupc && report)
        update_classic_from_bloopair(state, report);
}

void wupc_bridge_set_sideways(u16 virt_handle, bool sideways, bool tell)
{
    wupc_bridge_state_t *state = find_state_by_handle(virt_handle);
    if (!state)
        return;
    state->sideways = sideways;
    state->pointing = false;
    // like plugging the extension in or out
    reset_extension(state);
    if (tell)
        send_status(state);
}

bool wupc_bridge_moving(u16 virt_handle)
{
    const wupc_bridge_state_t *state = find_state_by_handle(virt_handle);
    if (!state)
        return false;
    if (state->sideways)
        return state->pointing || shaking(state);
    return state->center_reports && input_report_ext_size(state->reporting_mode);
}

bool wupc_bridge_send_virtual_input(u16 virt_handle)
{
    wupc_bridge_state_t *state = find_state_by_handle(virt_handle);
    if (!state || !state->is_wupc || !state->hid_interrupt.host_cid)
        return false;

    u8 buffer[96] = {0};
    hci_acldata_hdr_t *acl = (void *)buffer;
    l2cap_hdr_t *l2cap = (void *)(buffer + sizeof(*acl));
    u8 *payload = (u8 *)(l2cap + 1);
    u32 length = rewrite_input_packet(state, acl, l2cap, payload);
    if (!length || length > sizeof(buffer))
        return false;
    u16 payload_size = le16toh(l2cap->length);
    if (payload_size > sizeof(buffer) - sizeof(*acl) - sizeof(*l2cap))
        return false;
    return inject_l2cap_packet(virt_handle, state->hid_interrupt.host_cid,
                               payload, payload_size) == IOS_OK;
}

void wupc_bridge_handle_disconnection(u16 virt_handle)
{
    wupc_bridge_state_t *state = find_state_by_handle(virt_handle);
    if (state)
        memset(state, 0, sizeof(*state));
}

void wupc_bridge_handle_acl_out(u16 virt_handle, hci_acldata_hdr_t *acl, bool *fwd_to_usb)
{
    wupc_bridge_state_t *state = find_state_by_handle(virt_handle);
    l2cap_hdr_t *l2cap;
    u16 acl_size;
    u16 l2cap_size;
    u16 dcid;
    u8 *payload;

    if (!state || !state->is_wupc || !*fwd_to_usb)
        return;

    acl_size = le16toh(acl->length);
    if (acl_size < sizeof(*l2cap))
        return;

    l2cap = (void *)((u8 *)acl + sizeof(*acl));
    l2cap_size = le16toh(l2cap->length);
    dcid = le16toh(l2cap->dcid);
    if ((u32)sizeof(*l2cap) + l2cap_size > acl_size)
        return;

    payload = (u8 *)l2cap + sizeof(*l2cap);
    if (dcid == L2CAP_SIGNAL_CID) {
        inspect_signal_packet(state, payload, l2cap_size, true);
        return;
    }

    if (!channel_for_controller_cid(state, dcid))
        return;

    handle_hid_output(state, payload, l2cap_size, fwd_to_usb);
    if (state->device_type == DEVICE_XBOX_CLASSIC && *fwd_to_usb)
        consume_host_packet(state, fwd_to_usb);
}

u32 wupc_bridge_handle_acl_in(u16 virt_handle, hci_acldata_hdr_t *acl, u32 total_size)
{
    wupc_bridge_state_t *state = find_state_by_handle(virt_handle);
    l2cap_hdr_t *l2cap;
    u16 acl_size;
    u16 l2cap_size;
    u16 dcid;
    u8 *payload;

#ifdef PRO2VWII_VC
    return total_size;
#endif
    if (!state || !state->is_wupc)
        return total_size;
    if (total_size < sizeof(*acl) + sizeof(*l2cap))
        return total_size;

    acl_size = le16toh(acl->length);
    if (acl_size < sizeof(*l2cap) || sizeof(*acl) + acl_size > total_size)
        return total_size;

    l2cap = (void *)((u8 *)acl + sizeof(*acl));
    l2cap_size = le16toh(l2cap->length);
    dcid = le16toh(l2cap->dcid);
    if ((u32)sizeof(*l2cap) + l2cap_size > acl_size)
        return total_size;

    payload = (u8 *)l2cap + sizeof(*l2cap);
    if (dcid == L2CAP_SIGNAL_CID) {
        inspect_signal_packet(state, payload, l2cap_size, false);
        return total_size;
    }

    if (!channel_for_host_cid(state, dcid) || l2cap_size < 2)
        return total_size;
    if (payload[0] != ((HID_TYPE_DATA << 4) | HID_PARAM_INPUT))
        return total_size;

    if (state->device_type == DEVICE_XBOX_CLASSIC) {
        if (bloopair_compat_decode_xbox_series(
                &payload[1], l2cap_size - 1, &state->bloopair_input)) {
            update_classic_from_bloopair(state, &state->bloopair_input);
            if (payload[1] == 0x01)
                return rewrite_input_packet(state, acl, l2cap, payload);
            return 0;
        }
        return total_size;
    }

    if (payload[1] == INPUT_REPORT_ID_EXP21) {
        update_classic_from_wupc(state, &payload[1], l2cap_size - 1);
        return rewrite_input_packet(state, acl, l2cap, payload);
    }

    if (payload[1] == INPUT_REPORT_ID_STATUS)
        return rewrite_status_packet(state, acl, l2cap, payload);

    // the bridge answers these itself
    if (payload[1] == INPUT_REPORT_ID_ACK || payload[1] == INPUT_REPORT_ID_READ_DATA_REPLY)
        return 0;

    return total_size;
}
