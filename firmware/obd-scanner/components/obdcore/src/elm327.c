// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// ELM327 emulation, written against the behaviour described in the public
// ELM327 data sheet. Only the CAN protocols (6..9) reach the vehicle;
// see the README for the command list and known differences.

#include "elm327.h"

#include <string.h>

#define DEFAULT_TIMEOUT       0x32          // ATST default, 200 ms
#define DEFAULT_HEADER_11BIT  0x7DFu
#define DEFAULT_HEADER_29BIT  0x18DB33F1u
#define DEFAULT_PRIORITY      0x18
#define ID_MASK_11BIT         0x7FFu
#define ID_MASK_29BIT         0x1FFFFFFFu

// --- Output ---------------------------------------------------------------

static void flush(elm_t *e)
{
    if (e->out_len > 0) {
        e->io.write(e->io.ctx, e->out, e->out_len);
        e->out_len = 0;
    }
}

static void put_char(elm_t *e, char c)
{
    if (e->out_len == sizeof(e->out)) {
        flush(e);
    }
    e->out[e->out_len++] = c;
}

static void put(elm_t *e, const char *s)
{
    while (*s) {
        put_char(e, *s++);
    }
}

static void eol(elm_t *e)
{
    put_char(e, '\r');
    if (e->s.linefeed) {
        put_char(e, '\n');
    }
}

static void put_line(elm_t *e, const char *s)
{
    put(e, s);
    eol(e);
}

static void put_hex(elm_t *e, uint32_t value, unsigned digits)
{
    while (digits-- > 0) {
        put_char(e, "0123456789ABCDEF"[(value >> (4 * digits)) & 0xF]);
    }
}

static void put_byte(elm_t *e, uint8_t b)
{
    put_hex(e, b, 2);
    if (e->s.spaces) {
        put_char(e, ' ');
    }
}

static void put_bytes(elm_t *e, const uint8_t *data, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        put_byte(e, data[i]);
    }
}

// --- Parsing helpers --------------------------------------------------------

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Parse a string that consists of exactly `digits` hex digits.
static bool parse_hex(const char *s, size_t digits, uint32_t *out)
{
    uint32_t v = 0;
    if (strlen(s) != digits) {
        return false;
    }
    for (size_t i = 0; i < digits; i++) {
        int h = hex_value(s[i]);
        if (h < 0) {
            return false;
        }
        v = (v << 4) | (uint32_t)h;
    }
    *out = v;
    return true;
}

// A CAN ID argument: three digits (11-bit) or eight (29-bit).
static bool parse_can_id(const char *s, uint32_t *out)
{
    return parse_hex(s, 3, out) || parse_hex(s, 8, out);
}

static bool parse_on_off(const char *arg, bool *flag)
{
    if (arg[0] != '\0' && arg[1] == '\0' && (arg[0] == '0' || arg[0] == '1')) {
        *flag = (arg[0] == '1');
        return true;
    }
    return false;
}

// --- State ------------------------------------------------------------------

static void set_defaults(elm_t *e)
{
    memset(&e->s, 0, sizeof(e->s));
    e->s.echo = true;
    e->s.linefeed = true;
    e->s.spaces = true;
    e->s.responses = true;
    e->s.caf = true;
    e->s.cfc = true;
    e->s.silent_monitor = true;
    e->s.adaptive = 1;
    e->s.timeout = DEFAULT_TIMEOUT;
    e->s.protocol = 0;
    e->s.protocol_auto = true;
    e->s.can_priority = DEFAULT_PRIORITY;
    memset(e->latency, 0, sizeof(e->latency));
    e->latency_next = 0;
    obd_disconnect(&e->obd);
}

void elm_init(elm_t *elm, canlink_t *link, const elm_io_t *io)
{
    memset(elm, 0, sizeof(*elm));
    elm->io = *io;
    obd_init(&elm->obd, link);
    set_defaults(elm);
}

void elm_reset(elm_t *elm)
{
    set_defaults(elm);
    elm->line_len = 0;
    elm->line_overflow = false;
    elm->last[0] = '\0';
    elm->out_len = 0;
}

static bool bus_acquire(elm_t *e)
{
    return e->io.bus_acquire == NULL || e->io.bus_acquire(e->io.ctx);
}

static void bus_release(elm_t *e)
{
    if (e->io.bus_release) {
        e->io.bus_release(e->io.ctx);
    }
}

// True when the client sent something (or went away) while a command was
// running. A line feed or NUL does not count: clients that terminate lines
// with CR LF would otherwise cancel every command they send.
static bool interrupted(void *ctx)
{
    elm_t *e = ctx;
    if (e->io.poll_input == NULL) {
        return false;
    }
    int c = e->io.poll_input(e->io.ctx);
    if (c == ELM_INPUT_NONE || c == '\n' || c == 0) {
        return false;
    }
    e->stopped = true;
    return true;
}

// --- Protocol selection -------------------------------------------------------

static const char *protocol_name(uint8_t p)
{
    static const char *const names[] = {
        "AUTO",
        "SAE J1850 PWM",
        "SAE J1850 VPW",
        "ISO 9141-2",
        "ISO 14230-4 (KWP 5BAUD)",
        "ISO 14230-4 (KWP FAST)",
        "ISO 15765-4 (CAN 11/500)",
        "ISO 15765-4 (CAN 29/500)",
        "ISO 15765-4 (CAN 11/250)",
        "ISO 15765-4 (CAN 29/250)",
        "SAE J1939 (CAN 29/250)",
        "USER1 (CAN 11/125)",
        "USER2 (CAN 11/50)",
    };
    return p < sizeof(names) / sizeof(names[0]) ? names[p] : "?";
}

// Bring the link up in the protocol the settings ask for. Prints the
// failure message and returns false if that is not possible.
// The caller holds the bus.
static bool connect(elm_t *e)
{
    bool searching = e->s.protocol_auto;

    if (!searching) {
        // A fixed protocol. Only the CAN ones exist on this hardware.
        if (!obd_protocol_valid(e->s.protocol)) {
            put_line(e, "UNABLE TO CONNECT");
            return false;
        }
        e->obd.protocol = (obd_protocol_t)e->s.protocol;
        // canlink still listens before the first transmission and refuses
        // a bus that is running at a different bit rate.
        if (canlink_open(e->obd.link, obd_protocol_bitrate(e->obd.protocol)) != CANLINK_OK) {
            put_line(e, "CAN ERROR");
            return false;
        }
        return true;
    }

    if (e->obd.protocol != OBD_PROTO_NONE &&
        canlink_open(e->obd.link, obd_protocol_bitrate(e->obd.protocol)) == CANLINK_OK) {
        return true;
    }

    put_line(e, "SEARCHING...");
    flush(e);
    if (obd_detect(&e->obd) != OBD_OK) {
        put_line(e, "UNABLE TO CONNECT");
        return false;
    }
    return true;
}

static uint32_t request_id(const elm_t *e, bool ext)
{
    if (!e->s.header_set) {
        return ext ? DEFAULT_HEADER_29BIT : DEFAULT_HEADER_11BIT;
    }
    if (!ext) {
        return e->s.header & ID_MASK_11BIT;
    }
    if (e->s.header_digits == 8) {
        return e->s.header & ID_MASK_29BIT;
    }
    // Three header bytes from ATSH plus the priority bits from ATCP.
    return (((uint32_t)e->s.can_priority << 24) | (e->s.header & 0xFFFFFFu)) & ID_MASK_29BIT;
}

// Which received IDs are shown. `monitoring` selects the default for ATMA
// (everything) instead of the default for requests (OBD response IDs).
static void receive_filter(const elm_t *e, bool ext, bool monitoring,
                           uint32_t *id, uint32_t *mask)
{
    const uint32_t full = ext ? ID_MASK_29BIT : ID_MASK_11BIT;
    if (e->s.cra_set) {
        *id = e->s.cra_id;
        *mask = e->s.cra_mask;
    } else if (e->s.filter_set || e->s.mask_set) {
        *id = e->s.filter;
        *mask = e->s.mask_set ? e->s.mask : full;
    } else if (monitoring) {
        *id = 0;
        *mask = 0;
    } else if (ext) {
        // 0x18DAF1xx: physical responses to tester address F1. The three
        // priority bits are not compared.
        *id = 0x18DAF100u;
        *mask = 0x03FFFF00u;
    } else {
        *id = 0x7E8u;
        *mask = 0x7F8u;
    }
    *id &= full;
    *mask &= full;
}

// Flow control for multi-frame responses, per ATFCSM:
//   0  ID and data chosen here
//   1  ID from ATFCSH, data from ATFCSD
//   2  ID chosen here, data from ATFCSD
// "Chosen here" means: with a physical request header, reply to that same
// address, since it is the node that is answering. With the functional
// header, derive the address from the ID of whoever sent the first frame.
static void flow_control_config(const elm_t *e, isotp_config_t *cfg)
{
    const bool functional = cfg->ext ? ((cfg->tx_id >> 16) & 0xFF) == 0xDB
                                     : cfg->tx_id == DEFAULT_HEADER_11BIT;
    if (e->s.fc_mode == 1) {
        cfg->fc_id_set = true;
        cfg->fc_id = e->s.fc_header & (cfg->ext ? ID_MASK_29BIT : ID_MASK_11BIT);
    } else if (!functional) {
        cfg->fc_id_set = true;
        cfg->fc_id = cfg->tx_id;
    }
    if (e->s.fc_mode != 0) {
        memcpy(cfg->fc_data, e->s.fc_data, e->s.fc_data_len);
        cfg->fc_data_len = e->s.fc_data_len;
    }
}

// --- Response formatting ------------------------------------------------------

static void put_can_id(elm_t *e, const can_frame_t *f)
{
    if (f->ext) {
        put_byte(e, (uint8_t)(f->id >> 24));
        put_byte(e, (uint8_t)(f->id >> 16));
        put_byte(e, (uint8_t)(f->id >> 8));
        put_byte(e, (uint8_t)f->id);
    } else {
        put_hex(e, f->id, 3);
        if (e->s.spaces) {
            put_char(e, ' ');
        }
    }
    if (e->s.show_dlc) {
        put_hex(e, f->dlc, 1);
        if (e->s.spaces) {
            put_char(e, ' ');
        }
    }
}

// Print one received frame in the current ATH / ATCAF / ATS format.
//
// Headers on: the complete frame, ID first, PCI bytes included.
// Headers off, formatting on: only the payload. A multi-frame message
// starts with a line giving its length as three hex digits, followed by
// its frames as numbered lines ("0:", "1:", ...).
static void print_frame(void *ctx, const can_frame_t *f, const isotp_frame_info_t *info)
{
    elm_t *e = ctx;

    if (e->s.caf) {
        if (info->kind != ISOTP_FRAME_SINGLE && info->kind != ISOTP_FRAME_FIRST &&
            info->kind != ISOTP_FRAME_CONSECUTIVE) {
            return;
        }
    }
    if (e->s.headers) {
        put_can_id(e, f);
        put_bytes(e, f->data, f->dlc);
    } else if (!e->s.caf) {
        put_bytes(e, f->data, f->dlc);
    } else if (info->kind == ISOTP_FRAME_SINGLE) {
        put_bytes(e, info->payload, info->payload_len);
    } else {
        if (info->kind == ISOTP_FRAME_FIRST) {
            put_hex(e, info->total_len, 3);
            eol(e);
            put_char(e, '0');
        } else {
            put_hex(e, info->sequence, 1);
        }
        put_char(e, ':');
        if (e->s.spaces) {
            put_char(e, ' ');
        }
        put_bytes(e, info->payload, info->payload_len);
    }
    eol(e);
    e->printed++;
}

// --- OBD requests -------------------------------------------------------------

// The adaptive-timing slot for a request ID: the one already holding it,
// otherwise a free one, otherwise the next one round-robin (cleared).
static elm_latency_t *latency_slot(elm_t *e, uint32_t id)
{
    elm_latency_t *free_slot = NULL;
    for (unsigned i = 0; i < ELM_LATENCY_SLOTS; i++) {
        if (e->latency[i].ms != 0 && e->latency[i].id == id) {
            return &e->latency[i];
        }
        if (e->latency[i].ms == 0 && !free_slot) {
            free_slot = &e->latency[i];
        }
    }
    elm_latency_t *slot = free_slot;
    if (!slot) {
        slot = &e->latency[e->latency_next];
        e->latency_next = (uint8_t)((e->latency_next + 1u) % ELM_LATENCY_SLOTS);
    }
    slot->id = id;
    slot->ms = 0;
    return slot;
}

// How long to wait for responses. ATST gives the upper bound. With adaptive
// timing the wait shrinks towards a small multiple of the time this request
// ID's ECU has taken to start answering, which is what makes polling fast.
// The window is also the wait after the last frame before the prompt, so it
// is based on the first frame: a long multi-frame reply must not stretch it.
static uint16_t response_window(const elm_t *e, uint16_t latency_ms)
{
    uint16_t limit = (uint16_t)(e->s.timeout * 4u);
    if (e->s.adaptive == 0 || latency_ms == 0) {
        return limit;
    }
    uint16_t w = e->s.adaptive == 1 ? (uint16_t)(latency_ms * 3u + 40u)
                                    : (uint16_t)(latency_ms * 2u + 20u);
    return w < limit ? w : limit;
}

// Raise straight to a slower measurement, decay slowly towards a faster one.
static void latency_update(elm_latency_t *slot, uint32_t first_frame_ms)
{
    uint32_t m = first_frame_ms;
    if (m == 0) {
        m = 1;      // 0 means "no measurement"
    } else if (m > UINT16_MAX) {
        m = UINT16_MAX;
    }
    if (m > slot->ms) {
        slot->ms = (uint16_t)m;
    } else {
        slot->ms = (uint16_t)((3u * slot->ms + m) / 4u);
    }
}

static void run_request(elm_t *e, const char *hex, size_t digits)
{
    uint8_t req[ELM_MAX_REQUEST];
    uint8_t max_responses = 0;

    // An odd digit count means the last digit is the number of responses
    // to wait for, e.g. "010C1".
    if (digits & 1u) {
        max_responses = (uint8_t)hex_value(hex[digits - 1]);
        digits--;
    }
    size_t len = digits / 2;
    if (len == 0 || len > sizeof(req) || (!e->s.caf && len > 8)) {
        put_line(e, "?");
        return;
    }
    for (size_t i = 0; i < len; i++) {
        req[i] = (uint8_t)((hex_value(hex[2 * i]) << 4) | hex_value(hex[2 * i + 1]));
    }

    if (!bus_acquire(e)) {
        put_line(e, "BUS BUSY");
        return;
    }
    if (!connect(e)) {
        bus_release(e);
        return;
    }

    const bool ext = obd_protocol_is_29bit(e->obd.protocol);
    const uint32_t tx_id = request_id(e, ext);
    elm_latency_t *latency = latency_slot(e, tx_id);
    const uint16_t window = response_window(e, latency->ms);

    isotp_config_t cfg;
    isotp_config_defaults(&cfg);
    cfg.ext = ext;
    cfg.tx_id = tx_id;
    receive_filter(e, ext, false, &cfg.rx_id, &cfg.rx_mask);
    cfg.send_fc = e->s.cfc;
    flow_control_config(e, &cfg);
    cfg.pad = !e->s.variable_dlc;
    cfg.raw = !e->s.caf;
    cfg.response_timeout_ms = window;
    cfg.idle_timeout_ms = window;
    cfg.cf_timeout_ms = (uint16_t)(e->s.timeout * 4u > 250u ? e->s.timeout * 4u : 250u);
    cfg.max_responses = max_responses;
    cfg.no_response = !e->s.responses;
    cfg.on_frame = print_frame;
    cfg.should_abort = interrupted;
    cfg.cb_ctx = e;

    e->printed = 0;
    e->stopped = false;
    isotp_status_t st = isotp_transact(e->obd.link, &cfg, req, len, &e->obd.rx);
    bus_release(e);

    switch (st) {
    case ISOTP_OK:
        if (cfg.no_response) {
            break;
        }
        if (e->printed == 0) {
            put_line(e, "NO DATA");
            // Possibly cut short by adaptive timing: start over with the
            // full ATST time on the next request.
            latency->ms = 0;
        } else {
            latency_update(latency, e->obd.rx.first_frame_ms);
        }
        break;
    case ISOTP_ABORTED:
        put_line(e, "STOPPED");
        break;
    case ISOTP_ERR_FC:
        put_line(e, "NO DATA");
        break;
    case ISOTP_ERR_TOO_LONG:
        put_line(e, "?");
        break;
    case ISOTP_ERR_TX:
    default:
        // Not acknowledged. In automatic mode, search again next time: the
        // usual cause is that the ignition was switched off and on.
        if (e->s.protocol_auto) {
            obd_disconnect(&e->obd);
        }
        put_line(e, "CAN ERROR");
        break;
    }
}

// --- ATMA ---------------------------------------------------------------------

static void monitor_all(elm_t *e)
{
    if (!bus_acquire(e)) {
        put_line(e, "BUS BUSY");
        return;
    }

    // Without a known protocol, start at 500 kbit/s and fall back to
    // 250 kbit/s if that only produces bus errors.
    uint32_t bitrate = obd_protocol_bitrate(e->obd.protocol);
    if (bitrate == 0 && !e->s.protocol_auto && obd_protocol_valid(e->s.protocol)) {
        bitrate = obd_protocol_bitrate((obd_protocol_t)e->s.protocol);
    }
    const bool rate_known = bitrate != 0;
    if (!rate_known) {
        bitrate = 500000;
    }

    // ATCSM1 (default): monitor without acknowledging frames.
    canlink_t *link = e->obd.link;
    canlink_status_t st = e->s.silent_monitor ? canlink_open_listen(link, bitrate)
                                              : canlink_open(link, bitrate);
    if (st != CANLINK_OK) {
        bus_release(e);
        put_line(e, "CAN ERROR");
        return;
    }

    bool ext_filter = obd_protocol_is_29bit(e->obd.protocol);
    uint32_t id, mask;
    receive_filter(e, ext_filter, true, &id, &mask);
    const bool filtered = mask != 0;

    const uint32_t start = canlink_now(link);
    bool fell_back = false;
    const char *end_message = "STOPPED";
    e->stopped = false;

    for (;;) {
        if (interrupted(e)) {
            break;
        }
        if (canlink_rx_lost(link) > 0) {
            end_message = "BUFFER FULL";
            break;
        }
        can_frame_t f;
        if (!canlink_receive(link, &f, 20)) {
            flush(e);
            if (!rate_known && !fell_back && e->s.silent_monitor && !link->verified &&
                canlink_now(link) - start >= 300) {
                fell_back = true;
                if (canlink_open_listen(link, 250000) != CANLINK_OK) {
                    end_message = "CAN ERROR";
                    break;
                }
            }
            continue;
        }
        if (filtered && (f.ext != ext_filter || ((f.id ^ id) & mask) != 0)) {
            continue;
        }
        if (e->s.headers) {
            put_can_id(e, &f);
        }
        put_bytes(e, f.data, f.dlc);
        eol(e);
        // Batch lines for the transport, but do not sit on them for long.
        if (e->out_len > sizeof(e->out) / 2) {
            flush(e);
        }
    }
    bus_release(e);
    put_line(e, end_message);
}

// --- AT commands --------------------------------------------------------------

#define OK(e)   put_line((e), "OK")
#define ERR(e)  put_line((e), "?")

static void at_banner(elm_t *e, const char *arg)
{
    if (arg[0] != '\0') {
        ERR(e);
        return;
    }
    set_defaults(e);
    eol(e);
    eol(e);
    put_line(e, ELM_VERSION_STRING);
}

static void at_defaults_or_dlc(elm_t *e, const char *arg)
{
    if (arg[0] == '\0') {
        set_defaults(e);
        OK(e);
    } else if (parse_on_off(arg, &e->s.show_dlc)) {
        OK(e);
    } else {
        ERR(e);
    }
}

static void at_identify(elm_t *e, const char *arg)
{
    if (arg[0] != '\0') {
        ERR(e);
        return;
    }
    put_line(e, ELM_VERSION_STRING);
}

static void at_description(elm_t *e, const char *arg)
{
    (void)arg;
    put_line(e, "OBDII to RS232 Interpreter");
}

#define ON_OFF_HANDLER(name, field)                           \
    static void name(elm_t *e, const char *arg)               \
    {                                                         \
        if (parse_on_off(arg, &e->s.field)) OK(e); else ERR(e); \
    }

ON_OFF_HANDLER(at_echo, echo)
ON_OFF_HANDLER(at_linefeed, linefeed)
ON_OFF_HANDLER(at_spaces, spaces)
ON_OFF_HANDLER(at_headers, headers)
ON_OFF_HANDLER(at_responses, responses)
ON_OFF_HANDLER(at_variable_dlc, variable_dlc)
ON_OFF_HANDLER(at_caf, caf)
ON_OFF_HANDLER(at_cfc, cfc)
ON_OFF_HANDLER(at_silent_monitor, silent_monitor)

// Settings that have no effect here (memory, key words, long messages,
// low power, ISO baud rates, ...) but that init sequences send anyway.
// Three shapes: no argument, a 0/1 flag, or an argument that is not checked.
static void at_accept_bare(elm_t *e, const char *arg)
{
    if (arg[0] == '\0') OK(e); else ERR(e);
}

static void at_accept_flag(elm_t *e, const char *arg)
{
    bool ignored;
    if (parse_on_off(arg, &ignored)) OK(e); else ERR(e);
}

static void at_accept_any(elm_t *e, const char *arg)
{
    (void)arg;
    OK(e);
}

static void at_adaptive(elm_t *e, const char *arg)
{
    if (arg[0] >= '0' && arg[0] <= '2' && arg[1] == '\0') {
        e->s.adaptive = (uint8_t)(arg[0] - '0');
        OK(e);
    } else {
        ERR(e);
    }
}

static void at_timeout(elm_t *e, const char *arg)
{
    uint32_t v;
    if (!parse_hex(arg, 2, &v)) {
        ERR(e);
        return;
    }
    e->s.timeout = v ? (uint8_t)v : DEFAULT_TIMEOUT;
    OK(e);
}

// ATSPh, ATSPAh, ATTPh, ATTPAh. Nothing is stored permanently, so "set" and
// "try" are the same thing.
static void at_set_protocol(elm_t *e, const char *arg)
{
    bool automatic = false;
    if (arg[0] == 'A' && arg[1] != '\0') {
        automatic = true;
        arg++;
    }
    if (strcmp(arg, "00") == 0) {
        arg++;
    }
    int p = hex_value(arg[0]);
    if (p < 0 || p > 0xC || arg[1] != '\0') {
        ERR(e);
        return;
    }
    e->s.protocol = (uint8_t)p;
    e->s.protocol_auto = automatic || p == 0;
    memset(e->latency, 0, sizeof(e->latency));
    e->latency_next = 0;
    obd_disconnect(&e->obd);
    OK(e);
}

static uint8_t shown_protocol(const elm_t *e)
{
    if (e->s.protocol_auto && e->obd.protocol != OBD_PROTO_NONE) {
        return (uint8_t)e->obd.protocol;
    }
    return e->s.protocol;
}

static void at_describe_protocol(elm_t *e, const char *arg)
{
    if (arg[0] != '\0') {
        ERR(e);
        return;
    }
    uint8_t p = shown_protocol(e);
    if (e->s.protocol_auto) {
        put(e, "AUTO");
        if (p != 0) {
            put(e, ", ");
            put(e, protocol_name(p));
        }
        eol(e);
    } else {
        put_line(e, protocol_name(p));
    }
}

static void at_describe_protocol_number(elm_t *e, const char *arg)
{
    if (arg[0] != '\0') {
        ERR(e);
        return;
    }
    if (e->s.protocol_auto) {
        put_char(e, 'A');
    }
    put_hex(e, shown_protocol(e), 1);
    eol(e);
}

static void at_set_header(elm_t *e, const char *arg)
{
    uint32_t v;
    size_t n = strlen(arg);
    if ((n != 3 && n != 6 && n != 8) || !parse_hex(arg, n, &v)) {
        ERR(e);
        return;
    }
    e->s.header = v;
    e->s.header_digits = (uint8_t)n;
    e->s.header_set = true;
    OK(e);
}

static void at_can_priority(elm_t *e, const char *arg)
{
    uint32_t v;
    if (!parse_hex(arg, 2, &v)) {
        ERR(e);
        return;
    }
    e->s.can_priority = (uint8_t)(v & 0x1F);
    OK(e);
}

static void at_can_filter(elm_t *e, const char *arg)
{
    if (parse_can_id(arg, &e->s.filter)) {
        e->s.filter_set = true;
        OK(e);
    } else {
        ERR(e);
    }
}

static void at_can_mask(elm_t *e, const char *arg)
{
    if (parse_can_id(arg, &e->s.mask)) {
        e->s.mask_set = true;
        OK(e);
    } else {
        ERR(e);
    }
}

// ATCRA hhh / hhhhhhhh sets the receive address; an X digit matches
// anything. ATCRA alone goes back to the default filter.
static void at_receive_address(elm_t *e, const char *arg)
{
    size_t n = strlen(arg);
    if (n == 0) {
        e->s.cra_set = false;
        OK(e);
        return;
    }
    if (n != 3 && n != 8) {
        ERR(e);
        return;
    }
    uint32_t id = 0, mask = 0;
    for (size_t i = 0; i < n; i++) {
        id <<= 4;
        mask <<= 4;
        if (arg[i] == 'X') {
            continue;
        }
        int h = hex_value(arg[i]);
        if (h < 0) {
            ERR(e);
            return;
        }
        id |= (uint32_t)h;
        mask |= 0xF;
    }
    e->s.cra_id = id;
    e->s.cra_mask = mask;
    e->s.cra_set = true;
    OK(e);
}

static void at_auto_receive(elm_t *e, const char *arg)
{
    if (arg[0] != '\0') {
        ERR(e);
        return;
    }
    e->s.cra_set = false;
    OK(e);
}

// ISO-TP extended addressing is not implemented: turning it off is fine,
// turning it on is refused rather than silently ignored.
static void at_extended_address(elm_t *e, const char *arg)
{
    if (arg[0] == '\0') OK(e); else ERR(e);
}

static void at_fc_header(elm_t *e, const char *arg)
{
    if (parse_can_id(arg, &e->s.fc_header)) {
        e->s.fc_header_set = true;
        OK(e);
    } else {
        ERR(e);
    }
}

static void at_fc_data(elm_t *e, const char *arg)
{
    size_t n = strlen(arg);
    if (n < 2 || n > 2 * sizeof(e->s.fc_data) || (n & 1u)) {
        ERR(e);
        return;
    }
    uint8_t data[sizeof(e->s.fc_data)];
    for (size_t i = 0; i < n / 2; i++) {
        int hi = hex_value(arg[2 * i]), lo = hex_value(arg[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            ERR(e);
            return;
        }
        data[i] = (uint8_t)((hi << 4) | lo);
    }
    memcpy(e->s.fc_data, data, n / 2);
    e->s.fc_data_len = (uint8_t)(n / 2);
    OK(e);
}

// Mode 1 needs both a header and data, mode 2 needs data. Like the real
// chip, refuse a mode whose prerequisites have not been set.
static void at_fc_mode(elm_t *e, const char *arg)
{
    if (arg[0] < '0' || arg[0] > '2' || arg[1] != '\0') {
        ERR(e);
        return;
    }
    uint8_t mode = (uint8_t)(arg[0] - '0');
    if ((mode == 1 && !(e->s.fc_header_set && e->s.fc_data_len)) ||
        (mode == 2 && !e->s.fc_data_len)) {
        ERR(e);
        return;
    }
    e->s.fc_mode = mode;
    OK(e);
}

static void at_read_voltage(elm_t *e, const char *arg)
{
    if (arg[0] != '\0') {
        ERR(e);
        return;
    }
    put_line(e, e->io.voltage ? e->io.voltage : "0.0V");
}

static void at_monitor_all(elm_t *e, const char *arg)
{
    if (arg[0] != '\0') {
        ERR(e);
        return;
    }
    monitor_all(e);
}

typedef struct {
    const char *name;
    void (*handler)(elm_t *e, const char *arg);
} at_entry_t;

// The command is the longest name that the input starts with; the rest of
// the input is its argument.
static const at_entry_t AT_COMMANDS[] = {
    { "Z",    at_banner },
    { "WS",   at_banner },
    { "D",    at_defaults_or_dlc },
    { "I",    at_identify },
    { "@1",   at_description },
    { "E",    at_echo },
    { "L",    at_linefeed },
    { "S",    at_spaces },
    { "H",    at_headers },
    { "R",    at_responses },
    { "V",    at_variable_dlc },
    { "M",    at_accept_flag },
    { "AT",   at_adaptive },
    { "ST",   at_timeout },
    { "SP",   at_set_protocol },
    { "TP",   at_set_protocol },
    { "DP",   at_describe_protocol },
    { "DPN",  at_describe_protocol_number },
    { "SH",   at_set_header },
    { "CP",   at_can_priority },
    { "CAF",  at_caf },
    { "CFC",  at_cfc },
    { "CF",   at_can_filter },
    { "CM",   at_can_mask },
    { "CRA",  at_receive_address },
    { "AR",   at_auto_receive },
    { "CSM",  at_silent_monitor },
    { "CEA",  at_extended_address },
    { "FCSH", at_fc_header },
    { "FCSD", at_fc_data },
    { "FCSM", at_fc_mode },
    { "RV",   at_read_voltage },
    { "MA",   at_monitor_all },
    { "AL",   at_accept_bare },
    { "NL",   at_accept_bare },
    { "LP",   at_accept_bare },
    { "PC",   at_accept_bare },
    { "BI",   at_accept_bare },
    { "KW",   at_accept_flag },
    { "IB",   at_accept_any },
    { "SS",   at_accept_bare },
    { "SW",   at_accept_any },
    { "FE",   at_accept_bare },
    { "CV",   at_accept_any },
};

static void run_at(elm_t *e, const char *cmd)
{
    const at_entry_t *best = NULL;
    size_t best_len = 0;
    for (size_t i = 0; i < sizeof(AT_COMMANDS) / sizeof(AT_COMMANDS[0]); i++) {
        size_t n = strlen(AT_COMMANDS[i].name);
        if (n > best_len && strncmp(cmd, AT_COMMANDS[i].name, n) == 0) {
            best = &AT_COMMANDS[i];
            best_len = n;
        }
    }
    if (best == NULL) {
        ERR(e);
        return;
    }
    best->handler(e, cmd + best_len);
}

// --- Line handling --------------------------------------------------------------

static void run_line(elm_t *e, const char *line)
{
    size_t n = strlen(line);
    if (n >= 2 && line[0] == 'A' && line[1] == 'T') {
        run_at(e, line + 2);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        if (hex_value(line[i]) < 0) {
            ERR(e);
            return;
        }
    }
    run_request(e, line, n);
}

static void end_of_line(elm_t *e)
{
    if (e->line_overflow) {
        ERR(e);
    } else {
        e->line[e->line_len] = '\0';
        if (e->line_len > 0) {
            memcpy(e->last, e->line, e->line_len + 1);
        }
        // A lone carriage return repeats the previous command.
        if (e->last[0] != '\0') {
            run_line(e, e->last);
        }
    }
    e->line_len = 0;
    e->line_overflow = false;
    eol(e);
    put_char(e, '>');
    flush(e);
}

void elm_feed(elm_t *elm, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        char c = (char)data[i];
        if (c == '\r') {
            if (elm->s.echo) {
                eol(elm);
            }
            end_of_line(elm);
            continue;
        }
        if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7E) {
            continue;   // line feeds, NULs and other noise
        }
        if (elm->s.echo) {
            put_char(elm, c);
        }
        if (c == ' ') {
            continue;
        }
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        }
        if (elm->line_len < ELM_LINE_MAX) {
            elm->line[elm->line_len++] = c;
        } else {
            elm->line_overflow = true;
        }
    }
    flush(elm);
}
