// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "obd.h"

#include <string.h>

// ISO 15765-4 addressing.
#define FUNC_ID_11BIT   0x7DFu
#define RESP_ID_11BIT   0x7E8u        // 0x7E8..0x7EF
#define RESP_MASK_11BIT 0x7F8u
#define FUNC_ID_29BIT   0x18DB33F1u
#define RESP_ID_29BIT   0x18DAF100u   // 0x18DAF1xx
#define RESP_MASK_29BIT 0x1FFFFF00u

// P2CAN is 50 ms by the standard. Real ECUs are occasionally slower, and a
// late answer is worth more to a scan tool than a fast "no data".
#define RESPONSE_TIMEOUT_MS  200
// After the first answer, how long to wait for further ECUs.
#define IDLE_TIMEOUT_MS      50
// The detection probe is the first request after ignition-on for some
// ECUs, so it gets more time.
#define PROBE_TIMEOUT_MS     300
#define PROBE_IDLE_MS        100

bool obd_protocol_valid(int p)
{
    return p >= OBD_PROTO_CAN_11_500 && p <= OBD_PROTO_CAN_29_250;
}

bool obd_protocol_is_29bit(obd_protocol_t p)
{
    return p == OBD_PROTO_CAN_29_500 || p == OBD_PROTO_CAN_29_250;
}

uint32_t obd_protocol_bitrate(obd_protocol_t p)
{
    switch (p) {
    case OBD_PROTO_CAN_11_500:
    case OBD_PROTO_CAN_29_500: return 500000;
    case OBD_PROTO_CAN_11_250:
    case OBD_PROTO_CAN_29_250: return 250000;
    default:                   return 0;
    }
}

const char *obd_protocol_name(obd_protocol_t p)
{
    switch (p) {
    case OBD_PROTO_CAN_11_500: return "ISO 15765-4 (CAN 11/500)";
    case OBD_PROTO_CAN_29_500: return "ISO 15765-4 (CAN 29/500)";
    case OBD_PROTO_CAN_11_250: return "ISO 15765-4 (CAN 11/250)";
    case OBD_PROTO_CAN_29_250: return "ISO 15765-4 (CAN 29/250)";
    default:                   return "none";
    }
}

void obd_init(obd_t *obd, canlink_t *link)
{
    memset(obd, 0, sizeof(*obd));
    obd->link = link;
}

void obd_disconnect(obd_t *obd)
{
    obd->protocol = OBD_PROTO_NONE;
    obd->ecu_count = 0;
}

static void functional_config(isotp_config_t *cfg, obd_protocol_t p)
{
    isotp_config_defaults(cfg);
    cfg->handle_pending = true;
    cfg->response_timeout_ms = RESPONSE_TIMEOUT_MS;
    cfg->idle_timeout_ms = IDLE_TIMEOUT_MS;
    if (obd_protocol_is_29bit(p)) {
        cfg->ext = true;
        cfg->tx_id = FUNC_ID_29BIT;
        cfg->rx_id = RESP_ID_29BIT;
        cfg->rx_mask = RESP_MASK_29BIT;
    } else {
        cfg->tx_id = FUNC_ID_11BIT;
        cfg->rx_id = RESP_ID_11BIT;
        cfg->rx_mask = RESP_MASK_11BIT;
    }
}

static void remember_request(obd_t *obd, const uint8_t *req, size_t len)
{
    obd->request_len = len > sizeof(obd->request) ? sizeof(obd->request) : (uint8_t)len;
    memcpy(obd->request, req, obd->request_len);
}

static bool is_positive(const obd_t *obd, const isotp_message_t *m)
{
    if (!m->complete || m->stored < 1 || obd->request_len < 1) {
        return false;
    }
    if (m->data[0] != (uint8_t)(obd->request[0] + 0x40)) {
        return false;
    }
    // Services with a PID echo it in the response. Checking it keeps a
    // stray answer to an earlier request from being taken for this one.
    if (obd->request_len >= 2 && (m->stored < 2 || m->data[1] != obd->request[1])) {
        return false;
    }
    return true;
}

const isotp_message_t *obd_next_response(const obd_t *obd, unsigned *iter)
{
    while (*iter < obd->rx.count) {
        const isotp_message_t *m = &obd->rx.msg[(*iter)++];
        if (is_positive(obd, m)) {
            return m;
        }
    }
    return NULL;
}

static unsigned positive_count(const obd_t *obd)
{
    unsigned it = 0, n = 0;
    while (obd_next_response(obd, &it)) {
        n++;
    }
    return n;
}

// One request with an explicit protocol and timeouts. The link must
// already be open at the right bit rate.
static obd_status_t exchange(obd_t *obd, const isotp_config_t *cfg,
                             const uint8_t *req, size_t len)
{
    remember_request(obd, req, len);
    isotp_status_t st = isotp_transact(obd->link, cfg, req, len, &obd->rx);
    if (st != ISOTP_OK) {
        obd->rx.count = 0;
        return OBD_ERR_BUS;
    }
    return positive_count(obd) > 0 ? OBD_OK : OBD_ERR_NO_RESPONSE;
}

// Protocol detection.
//
// The candidates are tried in the order ISO 15765-4 prescribes: 500 kbit/s
// before 250 kbit/s, 11-bit identifiers before 29-bit. Each candidate is
// probed with service 01 PID 00, which every OBD ECU must answer.
//
// canlink_open() does the bus-safety part before anything is sent: it
// listens at the candidate bit rate and refuses the rate outright when the
// bus carries traffic that does not decode. On a silent bus the first probe
// goes out single-shot. If that probe is not acknowledged, canlink closes
// the controller (which also clears its error state) and there is nobody
// to talk to at this bit rate, so the 29-bit variant is skipped as well.
obd_status_t obd_detect(obd_t *obd)
{
    static const obd_protocol_t order[] = {
        OBD_PROTO_CAN_11_500, OBD_PROTO_CAN_29_500,
        OBD_PROTO_CAN_11_250, OBD_PROTO_CAN_29_250,
    };
    static const uint8_t probe[] = { 0x01, 0x00 };

    obd_disconnect(obd);
    uint32_t dead_bitrate = 0;

    for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
        obd_protocol_t p = order[i];
        uint32_t bitrate = obd_protocol_bitrate(p);
        if (bitrate == dead_bitrate) {
            continue;
        }
        if (canlink_open(obd->link, bitrate) != CANLINK_OK) {
            dead_bitrate = bitrate;
            continue;
        }

        isotp_config_t cfg;
        functional_config(&cfg, p);
        cfg.response_timeout_ms = PROBE_TIMEOUT_MS;
        cfg.idle_timeout_ms = PROBE_IDLE_MS;

        obd_status_t st = exchange(obd, &cfg, probe, sizeof(probe));
        if (st == OBD_ERR_BUS) {
            dead_bitrate = bitrate;
            continue;
        }
        if (st != OBD_OK) {
            continue;
        }

        obd->protocol = p;
        unsigned it = 0;
        const isotp_message_t *m;
        while ((m = obd_next_response(obd, &it)) != NULL) {
            if (obd->ecu_count < OBD_MAX_ECUS) {
                obd->ecu_ids[obd->ecu_count++] = m->id;
            }
        }
        return OBD_OK;
    }

    canlink_close(obd->link);
    return OBD_ERR_NO_RESPONSE;
}

static obd_status_t request_limited(obd_t *obd, const uint8_t *req, size_t len,
                                    uint8_t max_responses)
{
    if (obd->protocol == OBD_PROTO_NONE) {
        return OBD_ERR_NOT_CONNECTED;
    }
    if (canlink_open(obd->link, obd_protocol_bitrate(obd->protocol)) != CANLINK_OK) {
        obd_disconnect(obd);
        return OBD_ERR_BUS;
    }
    isotp_config_t cfg;
    functional_config(&cfg, obd->protocol);
    cfg.max_responses = max_responses;

    obd_status_t st = exchange(obd, &cfg, req, len);
    if (st == OBD_ERR_BUS) {
        // Nobody acknowledged: ignition off, or the dongle was moved to
        // another vehicle. Either way the detected protocol is stale.
        obd_disconnect(obd);
    }
    return st;
}

obd_status_t obd_request(obd_t *obd, const uint8_t *req, size_t len)
{
    return request_limited(obd, req, len, 0);
}

// --- Monitor status -------------------------------------------------------

obd_status_t obd_read_monitor_status(obd_t *obd, obd_monitor_status_t *out,
                                     size_t max, size_t *count)
{
    static const uint8_t req[] = { 0x01, 0x01 };
    *count = 0;
    obd_status_t st = obd_request(obd, req, sizeof(req));
    if (st != OBD_OK) {
        return st;
    }
    unsigned it = 0;
    const isotp_message_t *m;
    while ((m = obd_next_response(obd, &it)) != NULL && *count < max) {
        if (m->stored < 6) {
            continue;
        }
        const uint8_t *d = &m->data[2];   // bytes A..D
        obd_monitor_status_t *s = &out[(*count)++];
        s->ecu = m->id;
        s->mil = (d[0] & 0x80) != 0;
        s->dtc_count = d[0] & 0x7F;
        s->compression_ignition = (d[1] & 0x08) != 0;
        // Byte B: bits 0..2 availability, bits 4..6 "not complete" for the
        // continuous monitors. Bytes C and D: the same pair for the others.
        s->available = (uint16_t)((d[1] & 0x07) | (d[2] << 8));
        s->incomplete = (uint16_t)(((d[1] >> 4) & 0x07) | (d[3] << 8));
        s->incomplete &= s->available;
    }
    return *count > 0 ? OBD_OK : OBD_ERR_NO_RESPONSE;
}

const char *obd_monitor_name(bool compression_ignition, unsigned bit)
{
    static const char *const continuous[3] = {
        "Misfire", "Fuel system", "Comprehensive components",
    };
    static const char *const spark[8] = {
        "Catalyst", "Heated catalyst", "Evaporative system",
        "Secondary air system", "A/C refrigerant", "Oxygen sensor",
        "Oxygen sensor heater", "EGR / VVT system",
    };
    static const char *const compression[8] = {
        "NMHC catalyst", "NOx / SCR aftertreatment", NULL,
        "Boost pressure", NULL, "Exhaust gas sensor",
        "Particulate filter", "EGR / VVT system",
    };
    if (bit < 3) {
        return continuous[bit];
    }
    if (bit >= 8 && bit < 16) {
        return compression_ignition ? compression[bit - 8] : spark[bit - 8];
    }
    return NULL;
}

// --- Trouble codes --------------------------------------------------------

obd_status_t obd_read_dtcs(obd_t *obd, uint8_t service, obd_dtc_t *out,
                           size_t max, size_t *count)
{
    *count = 0;
    obd_status_t st = obd_request(obd, &service, 1);
    if (st != OBD_OK) {
        return st;
    }
    unsigned it = 0;
    const isotp_message_t *m;
    while ((m = obd_next_response(obd, &it)) != NULL) {
        if (m->stored < 2) {
            continue;
        }
        // On CAN the response is: SID, number of codes, then two bytes per
        // code. Trust the smaller of the stated and the actual count.
        size_t n = m->data[1];
        size_t have = (m->stored - 2u) / 2u;
        if (n > have) {
            n = have;
        }
        for (size_t i = 0; i < n && *count < max; i++) {
            uint16_t code = (uint16_t)((m->data[2 + 2 * i] << 8) | m->data[3 + 2 * i]);
            if (code == 0) {
                continue;   // padding
            }
            out[*count].ecu = m->id;
            out[*count].code = code;
            (*count)++;
        }
    }
    return OBD_OK;
}

obd_status_t obd_clear_dtcs(obd_t *obd, obd_clear_result_t *out,
                            size_t max, size_t *count)
{
    static const uint8_t req[] = { 0x04 };
    *count = 0;
    obd_status_t st = obd_request(obd, req, sizeof(req));
    if (st == OBD_ERR_BUS || st == OBD_ERR_NOT_CONNECTED) {
        return st;
    }
    // Report every ECU that said something, including refusals (typically
    // NRC 0x22, conditions not correct, when the engine is running).
    for (unsigned i = 0; i < obd->rx.count && *count < max; i++) {
        const isotp_message_t *m = &obd->rx.msg[i];
        if (!m->complete || m->stored < 1) {
            continue;
        }
        if (m->data[0] == 0x44) {
            out[*count] = (obd_clear_result_t){ .ecu = m->id, .ok = true };
            (*count)++;
        } else if (m->stored >= 3 && m->data[0] == 0x7F && m->data[1] == 0x04) {
            out[*count] = (obd_clear_result_t){ .ecu = m->id, .ok = false,
                                                .nrc = m->data[2] };
            (*count)++;
        }
    }
    return *count > 0 ? OBD_OK : OBD_ERR_NO_RESPONSE;
}

// --- PIDs -----------------------------------------------------------------

bool obd_pid_supported(const uint8_t bitmap[32], uint8_t pid)
{
    if (pid == 0) {
        return true;
    }
    unsigned bit = pid - 1u;
    return (bitmap[bit / 8] & (0x80u >> (bit % 8))) != 0;
}

obd_status_t obd_read_supported_pids(obd_t *obd, uint8_t service, uint8_t bitmap[32])
{
    memset(bitmap, 0, 32);
    // Service 02 requests carry a frame number after the PID.
    const size_t req_len = (service == 0x02) ? 3 : 2;
    const size_t data_at = req_len;

    // PID 0x00 lists 0x01..0x20, and bit 0x20 says whether PID 0x20 (the
    // next list) exists, and so on up to 0xE0.
    for (unsigned base = 0; base <= 0xE0; base += 0x20) {
        if (base != 0 && !obd_pid_supported(bitmap, (uint8_t)base)) {
            break;
        }
        uint8_t req[3] = { service, (uint8_t)base, 0x00 };
        obd_status_t st = obd_request(obd, req, req_len);
        if (st != OBD_OK) {
            return base == 0 ? st : OBD_OK;
        }
        unsigned it = 0;
        const isotp_message_t *m;
        while ((m = obd_next_response(obd, &it)) != NULL) {
            if (m->stored < data_at + 4) {
                continue;
            }
            for (unsigned k = 0; k < 4; k++) {
                bitmap[base / 8 + k] |= m->data[data_at + k];
            }
        }
    }
    return OBD_OK;
}

static obd_status_t read_pid(obd_t *obd, uint8_t pid, uint8_t max_responses,
                             obd_pid_raw_t *out, size_t max, size_t *count)
{
    uint8_t req[2] = { 0x01, pid };
    *count = 0;
    obd_status_t st = request_limited(obd, req, sizeof(req), max_responses);
    if (st != OBD_OK) {
        return st;
    }
    unsigned it = 0;
    const isotp_message_t *m;
    while ((m = obd_next_response(obd, &it)) != NULL && *count < max) {
        obd_pid_raw_t *r = &out[(*count)++];
        size_t n = m->stored - 2u;
        r->ecu = m->id;
        r->len = n > sizeof(r->data) ? sizeof(r->data) : (uint8_t)n;
        memcpy(r->data, &m->data[2], r->len);
    }
    return OBD_OK;
}

obd_status_t obd_read_pid(obd_t *obd, uint8_t pid, obd_pid_raw_t *out,
                          size_t max, size_t *count)
{
    return read_pid(obd, pid, 0, out, max, count);
}

obd_status_t obd_read_pid_first(obd_t *obd, uint8_t pid, obd_pid_raw_t *out)
{
    size_t count;
    return read_pid(obd, pid, 1, out, 1, &count);
}

// --- Freeze frame -----------------------------------------------------------

obd_status_t obd_read_freeze_frame(obd_t *obd, obd_freeze_frame_t *ff)
{
    memset(ff, 0, sizeof(*ff));

    // PID 02 of frame 0 is the code that caused the frame; 0000 = no frame.
    static const uint8_t which[] = { 0x02, 0x02, 0x00 };
    obd_status_t st = obd_request(obd, which, sizeof(which));
    if (st == OBD_ERR_BUS || st == OBD_ERR_NOT_CONNECTED) {
        return st;
    }
    unsigned it = 0;
    const isotp_message_t *m;
    while ((m = obd_next_response(obd, &it)) != NULL) {
        if (m->stored < 5) {
            continue;
        }
        uint16_t code = (uint16_t)((m->data[3] << 8) | m->data[4]);
        if (code != 0) {
            ff->present = true;
            ff->ecu = m->id;
            ff->dtc = code;
            break;
        }
    }
    if (!ff->present) {
        return OBD_OK;
    }

    uint8_t bitmap[32];
    st = obd_read_supported_pids(obd, 0x02, bitmap);
    if (st != OBD_OK) {
        return st == OBD_ERR_NO_RESPONSE ? OBD_OK : st;
    }

    size_t n;
    const obd_pid_info_t *table = obd_pid_table(&n);
    for (size_t i = 0; i < n && ff->value_count < OBD_FF_MAX_VALUES; i++) {
        if (!obd_pid_supported(bitmap, table[i].pid)) {
            continue;
        }
        uint8_t req[3] = { 0x02, table[i].pid, 0x00 };
        // Only the ECU that stored the frame answers, so there is no point
        // in waiting for others after the first response.
        st = request_limited(obd, req, sizeof(req), 1);
        if (st == OBD_ERR_BUS || st == OBD_ERR_NOT_CONNECTED) {
            return st;
        }
        it = 0;
        if (st != OBD_OK || (m = obd_next_response(obd, &it)) == NULL || m->stored < 3) {
            continue;
        }
        double value;
        if (obd_pid_decode(&table[i], &m->data[3], m->stored - 3u, &value)) {
            ff->values[ff->value_count].pid = table[i].pid;
            ff->values[ff->value_count].value = value;
            ff->value_count++;
        }
    }
    return OBD_OK;
}

// --- Vehicle information ----------------------------------------------------

obd_status_t obd_read_info(obd_t *obd, uint8_t pid, obd_info_t *out,
                           size_t max, size_t *count)
{
    uint8_t req[2] = { 0x09, pid };
    *count = 0;
    obd_status_t st = obd_request(obd, req, sizeof(req));
    if (st != OBD_OK) {
        return st;
    }
    // Item sizes fixed by the standard; used only to place separators.
    size_t item = pid == 0x04 ? 16 : pid == 0x0A ? 20 : 0;

    unsigned it = 0;
    const isotp_message_t *m;
    while ((m = obd_next_response(obd, &it)) != NULL && *count < max) {
        if (m->stored < 3) {
            continue;
        }
        obd_info_t *o = &out[(*count)++];
        o->ecu = m->id;
        // data[2] is the number of items; the text follows.
        size_t len = 0;
        bool pending_sep = false;
        for (size_t i = 3; i < m->stored; i++) {
            if (item && i > 3 && (i - 3) % item == 0) {
                pending_sep = len > 0;
            }
            uint8_t c = m->data[i];
            if (c < 0x20 || c > 0x7E) {
                continue;
            }
            if (pending_sep && len + 2 < sizeof(o->text) - 1) {
                o->text[len++] = ',';
                o->text[len++] = ' ';
            }
            pending_sep = false;
            if (len < sizeof(o->text) - 1) {
                o->text[len++] = (char)c;
            }
        }
        while (len > 0 && o->text[len - 1] == ' ') {
            len--;
        }
        o->text[len] = '\0';
    }
    return OBD_OK;
}

obd_status_t obd_read_vin(obd_t *obd, char vin[18])
{
    obd_info_t info[OBD_MAX_ECUS];
    size_t n;
    vin[0] = '\0';
    obd_status_t st = obd_read_info(obd, 0x02, info, OBD_MAX_ECUS, &n);
    if (st != OBD_OK) {
        return st;
    }
    for (size_t i = 0; i < n; i++) {
        if (strlen(info[i].text) == 17) {
            memcpy(vin, info[i].text, 18);
            return OBD_OK;
        }
    }
    return OBD_ERR_NO_RESPONSE;
}

// --- Scan -------------------------------------------------------------------

obd_status_t obd_scan(obd_t *obd, obd_scan_t *scan)
{
    memset(scan, 0, sizeof(*scan));

    obd_status_t st = obd_read_monitor_status(obd, scan->status, OBD_MAX_ECUS,
                                              &scan->status_count);
    if (st != OBD_OK) {
        return st;
    }

    struct { uint8_t service; obd_dtc_t *list; size_t *count; bool *answered; } lists[] = {
        { 0x03, scan->stored,    &scan->stored_count,    &scan->stored_answered },
        { 0x07, scan->pending,   &scan->pending_count,   &scan->pending_answered },
        { 0x0A, scan->permanent, &scan->permanent_count, &scan->permanent_answered },
    };
    for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); i++) {
        st = obd_read_dtcs(obd, lists[i].service, lists[i].list, OBD_MAX_DTCS,
                           lists[i].count);
        if (st == OBD_ERR_BUS || st == OBD_ERR_NOT_CONNECTED) {
            return st;
        }
        *lists[i].answered = (st == OBD_OK);
    }

    st = obd_read_freeze_frame(obd, &scan->freeze);
    if (st == OBD_ERR_BUS || st == OBD_ERR_NOT_CONNECTED) {
        return st;
    }
    return OBD_OK;
}
