// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// ELM327 interpreter: exact reply text for command sequences that OBD apps
// send, checked against the simulated vehicle.

#include <assert.h>

#include "test.h"
#include "elm327.h"

static sim_bus_t bus;
static canlink_t link;
static elm_t elm;

static char out[16384];
static size_t out_len;

// Input that "arrives" while a command is running.
static const char *typed;
static uint32_t typed_at;
static bool client_gone;
static uint32_t overflow_at;
static bool bus_available;

static void io_write(void *ctx, const char *data, size_t len)
{
    (void)ctx;
    if (out_len + len < sizeof(out)) {
        memcpy(out + out_len, data, len);
        out_len += len;
        out[out_len] = '\0';
    }
}

static int io_poll(void *ctx)
{
    (void)ctx;
    if (overflow_at && bus.now >= overflow_at) {
        bus.stats.rx_lost = 1;
    }
    if (client_gone) {
        return ELM_INPUT_CLOSED;
    }
    if (typed && *typed && bus.now >= typed_at) {
        return (unsigned char)*typed++;
    }
    return ELM_INPUT_NONE;
}

static bool io_acquire(void *ctx)
{
    (void)ctx;
    return bus_available;
}

static void io_release(void *ctx)
{
    (void)ctx;
}

static void start(void)
{
    static const elm_io_t io = {
        .write = io_write,
        .poll_input = io_poll,
        .bus_acquire = io_acquire,
        .bus_release = io_release,
        .voltage = "12.0V",
    };
    canlink_init(&link, &bus.hal);
    elm_init(&elm, &link, &io);
    typed = NULL;
    client_gone = false;
    overflow_at = 0;
    bus_available = true;
    out_len = 0;
    out[0] = '\0';
}

// Send one command line, return everything the interpreter wrote.
static const char *cmd(const char *line)
{
    out_len = 0;
    out[0] = '\0';
    elm_feed(&elm, (const uint8_t *)line, strlen(line));
    elm_feed(&elm, (const uint8_t *)"\r", 1);
    return out;
}

// Echo and line feeds off, as every app does first.
static void quiet(void)
{
    cmd("ATE0");
    cmd("ATL0");
}

static void setup(uint32_t bitrate, bool ext)
{
    vehicle_init(&bus, bitrate, ext);
    start();
    quiet();
}

static unsigned count_lines(const char *s)
{
    unsigned n = 0;
    for (; *s; s++) {
        n += (*s == '\r');
    }
    return n;
}

static bool ends_with(const char *s, const char *tail)
{
    size_t a = strlen(s), b = strlen(tail);
    return a >= b && strcmp(s + a - b, tail) == 0;
}

// --- Basic commands -----------------------------------------------------------

static void reset_echo_and_linefeeds(void)
{
    vehicle_init(&bus, 500000, false);
    start();
    // Power-on defaults: echo on, line feeds on.
    CHECK_STR(cmd("ATZ"), "ATZ\r\n\r\n\r\nELM327 v1.5\r\n\r\n>");
    CHECK_STR(cmd("ATI"), "ATI\r\nELM327 v1.5\r\n\r\n>");
    CHECK_STR(cmd("ATE0"), "ATE0\r\nOK\r\n\r\n>");
    CHECK_STR(cmd("ATI"), "ELM327 v1.5\r\n\r\n>");
    CHECK_STR(cmd("ATL0"), "OK\r\r>");
    CHECK_STR(cmd("ATI"), "ELM327 v1.5\r\r>");
    CHECK_STR(cmd("ATE1"), "OK\r\r>");
    CHECK_STR(cmd("at i"), "at i\rELM327 v1.5\r\r>");
    // ATZ restores the defaults; ATWS does the same.
    CHECK_STR(cmd("ATZ"), "ATZ\r\r\n\r\nELM327 v1.5\r\n\r\n>");
    quiet();
    CHECK_STR(cmd("ATWS"), "\r\n\r\nELM327 v1.5\r\n\r\n>");
    CHECK(elm.s.echo && elm.s.linefeed);
}

static void information_commands(void)
{
    setup(500000, false);
    CHECK_STR(cmd("AT@1"), "OBDII to RS232 Interpreter\r\r>");
    CHECK_STR(cmd("ATRV"), "12.0V\r\r>");
    CHECK_STR(cmd("ATDP"), "AUTO\r\r>");
    CHECK_STR(cmd("ATDPN"), "A0\r\r>");
    CHECK_STR(cmd("ATSP6"), "OK\r\r>");
    CHECK_STR(cmd("ATDP"), "ISO 15765-4 (CAN 11/500)\r\r>");
    CHECK_STR(cmd("ATDPN"), "6\r\r>");
    CHECK_STR(cmd("ATSPA7"), "OK\r\r>");
    CHECK_STR(cmd("ATDPN"), "A7\r\r>");
    CHECK_STR(cmd("ATTP9"), "OK\r\r>");
    CHECK_STR(cmd("ATDP"), "ISO 15765-4 (CAN 29/250)\r\r>");
    CHECK_STR(cmd("ATSP00"), "OK\r\r>");
    CHECK_STR(cmd("ATDPN"), "A0\r\r>");
    CHECK_STR(cmd("ATSP3"), "OK\r\r>");
    CHECK_STR(cmd("ATDP"), "ISO 9141-2\r\r>");
    CHECK_STR(cmd("ATSPD"), "?\r\r>");
    CHECK_EQ(bus.log_len, 0);    // none of this touched the bus
}

static void accepted_and_rejected_commands(void)
{
    setup(500000, false);
    static const char *const ok[] = {
        "ATM0", "ATM1", "ATS0", "ATS1", "ATH1", "ATH0", "ATAT0", "ATAT1", "ATAT2",
        "ATST32", "ATST FF", "ATST00", "ATD0", "ATD1", "ATR1", "ATV0", "ATV1",
        "ATCAF1", "ATCFC1", "ATAL", "ATNL", "ATLP", "ATPC", "ATBI", "ATKW0", "ATKW1",
        "ATIB10", "ATIB 96", "ATSS", "ATSW00", "ATFE", "ATCSM1", "ATCSM0", "ATCEA",
        "ATSH 7E0", "ATSH DA10F1", "ATSH 18DA10F1", "ATCP 18", "ATCF 7E8", "ATCM 7F8",
        "ATCF 18DAF100", "ATCRA 7E8", "ATCRA 7EX", "ATCRA 18DAF1XX", "ATCRA", "ATAR",
        "ATFCSH 7E0", "ATFCSD 300000", "ATFCSD 30", "ATFCSM1", "ATFCSM2", "ATFCSM0",
        "ATSP0", "ATSPA6", "ATTPA8", "ATSPC", "ATCV 1250",
    };
    for (size_t i = 0; i < sizeof(ok) / sizeof(ok[0]); i++) {
        const char *reply = cmd(ok[i]);
        if (strcmp(reply, "OK\r\r>") != 0) {
            printf("  command: %s\n", ok[i]);
        }
        CHECK_STR(reply, "OK\r\r>");
    }
    static const char *const bad[] = {
        "AT", "ATQ", "ATE2", "ATE", "ATH", "ATSH", "ATSH 7E", "ATSH 7E00", "ATSH 7EG",
        "ATST", "ATST1", "ATAT3", "ATCRA 7", "ATCRA 7EZ", "ATFCSD", "ATFCSD 3",
        "ATFCSD 300000000000", "ATFCSM3", "ATCEA 12", "ATMT 12", "ATALX", "ATIX",
        "ATDPX", "ATRVX", "ATMAX", "ATZ1", "AT@2", "HELLO", "01 0G", "ATCP", "ATCF 7",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        const char *reply = cmd(bad[i]);
        if (strcmp(reply, "?\r\r>") != 0) {
            printf("  command: %s\n", bad[i]);
        }
        CHECK_STR(reply, "?\r\r>");
    }
    CHECK_EQ(bus.log_len, 0);
}

static void flow_control_mode_needs_its_settings(void)
{
    setup(500000, false);
    CHECK_STR(cmd("ATFCSM1"), "?\r\r>");
    CHECK_STR(cmd("ATFCSM2"), "?\r\r>");
    CHECK_STR(cmd("ATFCSD 300000"), "OK\r\r>");
    CHECK_STR(cmd("ATFCSM2"), "OK\r\r>");
    CHECK_STR(cmd("ATFCSM1"), "?\r\r>");
    CHECK_STR(cmd("ATFCSH 7E0"), "OK\r\r>");
    CHECK_STR(cmd("ATFCSM1"), "OK\r\r>");
}

static void input_limits(void)
{
    setup(500000, false);
    // A line longer than the buffer is rejected as a whole.
    char longline[ELM_LINE_MAX + 40];
    memset(longline, '1', sizeof(longline) - 1);
    longline[sizeof(longline) - 1] = '\0';
    CHECK_STR(cmd(longline), "?\r\r>");
    // A request longer than the limit is rejected before anything is sent.
    longline[2 * ELM_MAX_REQUEST + 2] = '\0';
    CHECK_STR(cmd(longline), "?\r\r>");
    CHECK_EQ(bus.log_len, 0);
    // The interpreter is still fine afterwards.
    CHECK_STR(cmd("ATI"), "ELM327 v1.5\r\r>");
    // Control characters and NULs in the stream are ignored.
    out_len = 0;
    elm_feed(&elm, (const uint8_t *)"A\0T\x01I\n\r", 7);
    CHECK_STR(out, "ELM327 v1.5\r\r>");
}

// --- OBD requests ---------------------------------------------------------------

static void search_and_basic_request(void)
{
    setup(500000, false);
    CHECK_STR(cmd("0100"), "SEARCHING...\r41 00 BE 3F A8 13 \r41 00 80 00 00 00 \r\r>");
    CHECK_STR(cmd("ATDP"), "AUTO, ISO 15765-4 (CAN 11/500)\r\r>");
    CHECK_STR(cmd("ATDPN"), "A6\r\r>");
    // Connected now: no second search.
    CHECK_STR(cmd("0100"), "41 00 BE 3F A8 13 \r41 00 80 00 00 00 \r\r>");
    CHECK_STR(cmd("01 0c"), "41 0C 1A F8 \r\r>");
    CHECK_STR(cmd("0155"), "NO DATA\r\r>");
    // Requests are functional, padded single frames.
    const can_frame_t *last = &bus.log[bus.log_len - 1];
    CHECK_EQ(last->id, 0x7DF);
    CHECK(memcmp(last->data, "\x02\x01\x55\x00\x00\x00\x00\x00", 8) == 0);
}

static void typical_app_init_sequence(void)
{
    vehicle_init(&bus, 500000, false);
    start();
    CHECK_STR(cmd("ATZ"), "ATZ\r\n\r\n\r\nELM327 v1.5\r\n\r\n>");
    CHECK_STR(cmd("ATE0"), "ATE0\r\nOK\r\n\r\n>");
    CHECK_STR(cmd("ATL0"), "OK\r\r>");
    CHECK_STR(cmd("ATS0"), "OK\r\r>");
    CHECK_STR(cmd("ATH1"), "OK\r\r>");
    CHECK_STR(cmd("ATSP0"), "OK\r\r>");
    CHECK_STR(cmd("0100"), "SEARCHING...\r7E8064100BE3FA813AA\r7E906410080000000AA\r\r>");
    CHECK_STR(cmd("ATDPN"), "A6\r\r>");
    CHECK_STR(cmd("0902"),
              "7E81014490201314731\r7E8214A433534343452\r7E82237323532333637\r\r>");
    CHECK_STR(cmd("03"),
              "7E8100C430501330301\r7E90443010700AAAAAA\r7E82104200171C100AA\r\r>");
    CHECK_STR(cmd("ATH0"), "OK\r\r>");
    CHECK_STR(cmd("0902"), "014\r0:490201314731\r1:4A433534343452\r2:37323532333637\r\r>");
    CHECK_STR(cmd("0105"), "41057B\r\r>");
}

static void header_formats(void)
{
    setup(500000, false);
    cmd("0100");
    CHECK_STR(cmd("ATH1"), "OK\r\r>");
    CHECK_STR(cmd("0100"), "7E8 06 41 00 BE 3F A8 13 AA \r7E9 06 41 00 80 00 00 00 AA \r\r>");
    CHECK_STR(cmd("ATD1"), "OK\r\r>");
    CHECK_STR(cmd("010C"), "7E8 8 04 41 0C 1A F8 AA AA AA \r\r>");
}

static void multi_frame_formats(void)
{
    setup(500000, false);
    cmd("0100");
    CHECK_STR(cmd("0902"),
              "014\r0: 49 02 01 31 47 31 \r1: 4A 43 35 34 34 34 52 \r2: 37 32 35 32 33 36 37 \r\r>");
    // Two ECUs, one multi-frame and one single-frame answer.
    CHECK_STR(cmd("03"),
              "00C\r0: 43 05 01 33 03 01 \r43 01 07 00 \r1: 04 20 01 71 C1 00 AA \r\r>");
    cmd("ATH1");
    CHECK_STR(cmd("0902"),
              "7E8 10 14 49 02 01 31 47 31 \r7E8 21 4A 43 35 34 34 34 52 \r"
              "7E8 22 37 32 35 32 33 36 37 \r\r>");
    CHECK_STR(cmd("03"),
              "7E8 10 0C 43 05 01 33 03 01 \r7E9 04 43 01 07 00 AA AA AA \r"
              "7E8 21 04 20 01 71 C1 00 AA \r\r>");
    // The flow control frame went to the engine ECU's physical address.
    CHECK_EQ(ENGINE(&bus)->last_fc.id, 0x7E0);
    CHECK(memcmp(ENGINE(&bus)->last_fc.data, "\x30\x00\x00\x00\x00\x00\x00\x00", 8) == 0);
}

static void vehicle_with_29bit_ids(void)
{
    setup(500000, true);
    cmd("ATH1");
    CHECK_STR(cmd("0100"),
              "SEARCHING...\r18 DA F1 10 06 41 00 BE 3F A8 13 AA \r"
              "18 DA F1 18 06 41 00 80 00 00 00 AA \r\r>");
    CHECK_STR(cmd("ATDPN"), "A7\r\r>");
    CHECK_STR(cmd("ATDP"), "AUTO, ISO 15765-4 (CAN 29/500)\r\r>");
    cmd("ATS0");
    CHECK_STR(cmd("010C"), "18DAF11004410C1AF8AAAAAA\r\r>");
    cmd("ATS1");
    // Physical addressing with a three-byte header; priority from ATCP.
    CHECK_STR(cmd("ATSH DA 10 F1"), "OK\r\r>");
    CHECK_STR(cmd("0100"), "18 DA F1 10 06 41 00 BE 3F A8 13 AA \r\r>");
    CHECK_EQ(bus.log[bus.log_len - 1].id, 0x18DA10F1);
    CHECK(bus.log[bus.log_len - 1].ext);
    cmd("ATH0");
    CHECK_STR(cmd("0902"),
              "014\r0: 49 02 01 31 47 31 \r1: 4A 43 35 34 34 34 52 \r2: 37 32 35 32 33 36 37 \r\r>");
    CHECK_EQ(ENGINE(&bus)->last_fc.id, 0x18DA10F1);
}

static void vehicle_at_250k(void)
{
    setup(250000, false);
    bus.traffic_period_ms = 10;
    CHECK_STR(cmd("0100"), "SEARCHING...\r41 00 BE 3F A8 13 \r41 00 80 00 00 00 \r\r>");
    CHECK_STR(cmd("ATDPN"), "A8\r\r>");
    CHECK_EQ(bus.tx_wrong_rate, 0);
}

static void connection_failures(void)
{
    // Nothing on the bus at all.
    sim_init(&bus, 500000, false);
    start();
    quiet();
    CHECK_STR(cmd("0100"), "SEARCHING...\rUNABLE TO CONNECT\r\r>");
    CHECK_EQ(bus.tx_retransmitting, 0);
    CHECK_STR(cmd("ATSP6"), "OK\r\r>");
    CHECK_STR(cmd("0100"), "CAN ERROR\r\r>");
    CHECK_EQ(bus.tx_retransmitting, 0);

    // A protocol this hardware does not have.
    setup(500000, false);
    cmd("ATSP3");
    CHECK_STR(cmd("0100"), "UNABLE TO CONNECT\r\r>");
    CHECK_EQ(bus.log_len, 0);
    // ...unless automatic fallback is allowed.
    cmd("ATSPA3");
    CHECK_STR(cmd("0100"), "SEARCHING...\r41 00 BE 3F A8 13 \r41 00 80 00 00 00 \r\r>");

    // A fixed protocol at the wrong bit rate on a live bus: refused without
    // a single frame being sent.
    setup(250000, false);
    bus.traffic_period_ms = 10;
    cmd("ATSP6");
    CHECK_STR(cmd("0100"), "CAN ERROR\r\r>");
    CHECK_EQ(bus.log_len, 0);
    cmd("ATSP8");
    CHECK_STR(cmd("0100"), "41 00 BE 3F A8 13 \r41 00 80 00 00 00 \r\r>");
}

static void ignition_cycle_triggers_new_search(void)
{
    setup(500000, false);
    cmd("0100");
    size_t ecus = bus.ecu_count;
    bus.ecu_count = 0;
    CHECK_STR(cmd("010C"), "CAN ERROR\r\r>");
    CHECK_STR(cmd("010C"), "SEARCHING...\rUNABLE TO CONNECT\r\r>");
    bus.ecu_count = ecus;
    CHECK_STR(cmd("010C"), "SEARCHING...\r41 0C 1A F8 \r\r>");
}

static void response_count_and_timing(void)
{
    setup(500000, false);
    cmd("ATAT0");
    cmd("0100");
    // Without a count the interpreter waits out the ATST time (200 ms)
    // after the last response.
    uint32_t t0 = bus.now;
    CHECK_STR(cmd("010D"), "41 0D 32 \r41 0D 32 \r\r>");
    CHECK_EQ(bus.now - t0, 8 + 200);
    // "1" appended: return right after the first response.
    t0 = bus.now;
    CHECK_STR(cmd("010D1"), "41 0D 32 \r\r>");
    CHECK_EQ(bus.now - t0, 8);
    t0 = bus.now;
    CHECK_STR(cmd("010D 2"), "41 0D 32 \r41 0D 32 \r\r>");
    CHECK_EQ(bus.now - t0, 8);
    // ATST sets the wait in 4 ms units.
    CHECK_STR(cmd("ATST 19"), "OK\r\r>");
    t0 = bus.now;
    CHECK_STR(cmd("0155"), "NO DATA\r\r>");
    CHECK_EQ(bus.now - t0, 100);
}

static void adaptive_timing_shortens_the_wait(void)
{
    setup(500000, false);
    cmd("0100");
    cmd("010C");
    uint32_t t0 = bus.now;
    CHECK_STR(cmd("010C"), "41 0C 1A F8 \r\r>");
    uint32_t adaptive = bus.now - t0;
    CHECK(adaptive < 100);
    // A somewhat slower answer still falls inside the window, and the
    // window then follows it.
    ENGINE(&bus)->delay_ms = 60;
    CHECK_STR(cmd("010C"), "41 0C 1A F8 \r\r>");
    ENGINE(&bus)->delay_ms = 150;
    CHECK_STR(cmd("010C"), "41 0C 1A F8 \r\r>");
}

static void adaptive_timing_recovers_from_a_missed_answer(void)
{
    setup(500000, false);
    cmd("0100");
    cmd("010C");
    // The answer suddenly takes far longer than anything seen before. One
    // request is lost; the next one waits the full ATST time again.
    ENGINE(&bus)->delay_ms = 150;
    CHECK_STR(cmd("010C"), "NO DATA\r\r>");
    bus.hal.delay_ms(&bus, 300);
    CHECK_STR(cmd("010C"), "41 0C 1A F8 \r\r>");
}

// Answer `req` with `prefix` followed by `n` filler bytes.
static void long_reply(sim_ecu_t *ecu, const char *req, const char *prefix, size_t n)
{
    char hex[2 * 700 + 1];
    size_t len = strlen(prefix);
    assert(len + 2 * n < sizeof(hex));
    memcpy(hex, prefix, len);
    for (size_t i = 0; i < n; i++) {
        snprintf(hex + len, 3, "%02X", (unsigned)(i & 0xFF));
        len += 2;
    }
    hex[len] = '\0';
    sim_reply(ecu, req, hex);
}

// A battery controller with a slow, 200-byte answer, as Leaf Spy polls it.
// The time after the last frame must follow how fast the ECU starts to
// answer, not how long the whole transfer takes.
static void adaptive_timing_after_a_long_answer(void)
{
    vehicle_init(&bus, 500000, false);
    sim_ecu_t *lbc = sim_add_ecu(&bus, 0x79B, 0x7BB);
    lbc->delay_ms = 10;
    lbc->cf_gap_ms = 5;
    long_reply(lbc, "2102", "6102", 198);     // 1 first + 28 consecutive frames
    sim_reply(lbc, "2180", "618001");
    start();
    quiet();
    cmd("ATSP6");
    cmd("ATSH79B");
    cmd("ATCRA7BB");

    cmd("2102");                               // warm-up, full ATST wait
    // First frame at 10 ms, last consecutive frame 28 * 5 ms later, then
    // the window for a 10 ms ECU: 3 * 10 + 40 = 70 ms. Measured from the
    // last frame this would be capped at the 200 ms ATST time.
    const uint32_t transfer = 10 + 1 + 27 * 5;
    uint32_t t0 = bus.now;
    const char *r = cmd("2102");
    CHECK(ends_with(r, "\r\r>"));
    CHECK_EQ(count_lines(r), 1 + 29 + 1);      // length line, frames, blank
    uint32_t took = bus.now - t0;
    CHECK(took >= transfer + 70 && took <= transfer + 75);

    // A short request right after the long one is fast as well.
    t0 = bus.now;
    CHECK_STR(cmd("2180"), "61 80 01 \r\r>");
    took = bus.now - t0;
    CHECK(took >= 10 + 70 && took <= 10 + 75);
}

// Leaf Spy alternates between ECUs that answer at different speeds. The
// fast one must not shrink the wait below what the slow one needs.
static void adaptive_timing_per_request_id(void)
{
    vehicle_init(&bus, 500000, false);
    sim_ecu_t *fast = sim_add_ecu(&bus, 0x79B, 0x7BB);
    fast->delay_ms = 5;
    sim_reply(fast, "2101", "610101");
    sim_ecu_t *slow = sim_add_ecu(&bus, 0x797, 0x79A);
    slow->delay_ms = 60;
    sim_reply(slow, "2101", "610102");
    start();
    quiet();
    cmd("ATSP6");

    for (unsigned at = 1; at <= 2; at++) {
        cmd(at == 1 ? "ATAT1" : "ATAT2");
        for (unsigned i = 0; i < 4; i++) {
            cmd("ATSH79B");
            cmd("ATCRA7BB");
            CHECK_STR(cmd("2101"), "61 01 01 \r\r>");
            cmd("ATSH797");
            cmd("ATCRA79A");
            CHECK_STR(cmd("2101"), "61 01 02 \r\r>");
        }
    }
    // The fast ECU's window did shrink.
    cmd("ATSH79B");
    cmd("ATCRA7BB");
    uint32_t t0 = bus.now;
    CHECK_STR(cmd("2101"), "61 01 01 \r\r>");
    CHECK(bus.now - t0 <= 5 + 2 * 5 + 20 + 5);
}

// Raw mode (ATCAF0) with aggressive adaptive timing: frames of a long
// answer that arrive further apart than the shrunken window must all be
// printed, because a multi-frame message is still in progress.
static void raw_mode_long_answer_with_slow_frames(void)
{
    vehicle_init(&bus, 500000, false);
    sim_ecu_t *lbc = sim_add_ecu(&bus, 0x79B, 0x7BB);
    lbc->delay_ms = 5;
    lbc->cf_gap_ms = 40;                       // window is 2 * 5 + 20 = 30 ms
    lbc->pad = 0xFF;
    long_reply(lbc, "2102", "6102", 198);
    start();
    quiet();
    cmd("ATSP6");
    cmd("ATH1");
    cmd("ATS0");
    cmd("ATCAF0");
    cmd("ATAT2");
    cmd("ATSH79B");
    cmd("ATFCSH79B");
    cmd("ATFCSD300000");
    cmd("ATFCSM1");
    cmd("ATCRA7BB");

    for (unsigned i = 0; i < 3; i++) {
        const char *r = cmd("022102");
        CHECK_EQ(count_lines(r), 29 + 1);      // every frame, then the blank line
        CHECK(strstr(r, "7BB2C") != NULL);     // the 28th consecutive frame (SN 0xC)
        CHECK(ends_with(r, "\r\r>"));
    }
    // Once the message is complete the short window applies again.
    uint32_t t0 = bus.now;
    cmd("022102");
    CHECK(bus.now - t0 <= 5 + 1 + 27 * 40 + 30 + 5);
}

static void repeat_last_command(void)
{
    setup(500000, false);
    cmd("0100");
    CHECK_STR(cmd("010C"), "41 0C 1A F8 \r\r>");
    size_t sent = bus.log_len;
    CHECK_STR(cmd(""), "41 0C 1A F8 \r\r>");
    CHECK_EQ(bus.log_len, sent + 1);
    // Nothing to repeat right after start-up.
    start();
    quiet();
    elm_reset(&elm);
    cmd("ATE0");
    elm.last[0] = '\0';
    CHECK_STR(cmd(""), "\r\n>");
}

static void responses_off(void)
{
    setup(500000, false);
    cmd("0100");
    cmd("ATR0");
    size_t sent = bus.log_len;
    uint32_t t0 = bus.now;
    CHECK_STR(cmd("010C"), "\r>");
    CHECK_EQ(bus.log_len, sent + 1);
    CHECK_EQ(bus.now, t0);
}

static void variable_dlc(void)
{
    setup(500000, false);
    cmd("0100");
    CHECK_EQ(bus.log[bus.log_len - 1].dlc, 8);
    cmd("ATV1");
    CHECK_STR(cmd("010C"), "41 0C 1A F8 \r\r>");
    CHECK_EQ(bus.log[bus.log_len - 1].dlc, 3);
}

static void physical_addressing_and_filters(void)
{
    setup(500000, false);
    cmd("0100");
    cmd("ATH1");
    CHECK_STR(cmd("ATSH 7E1"), "OK\r\r>");
    CHECK_STR(cmd("0100"), "7E9 06 41 00 80 00 00 00 AA \r\r>");
    CHECK_EQ(bus.log[bus.log_len - 1].id, 0x7E1);
    // ATD puts the functional header back.
    cmd("ATD");
    cmd("ATE0"); cmd("ATL0"); cmd("ATH1");
    CHECK_STR(cmd("ATCRA 7E9"), "OK\r\r>");
    CHECK_STR(cmd("0100"), "SEARCHING...\r7E9 06 41 00 80 00 00 00 AA \r\r>");
    CHECK_STR(cmd("ATCRA"), "OK\r\r>");
    CHECK_STR(cmd("ATCF 7E8"), "OK\r\r>");
    CHECK_STR(cmd("ATCM 7FF"), "OK\r\r>");
    CHECK_STR(cmd("0100"), "7E8 06 41 00 BE 3F A8 13 AA \r\r>");
    CHECK_STR(cmd("ATCM 7F0"), "OK\r\r>");
    CHECK_EQ(count_lines(cmd("0100")), 3);   // two answers and the blank line
}

static void multi_frame_request(void)
{
    setup(500000, false);
    sim_reply(ENGINE(&bus), "2EF190 3147314A4335343434523732353233 3637", "6EF190");
    cmd("0100");
    cmd("ATSH 7E0");
    CHECK_STR(cmd("2E F1 90 31 47 31 4A 43 35 34 34 34 52 37 32 35 32 33 36 37"),
              "6E F1 90 \r\r>");
    CHECK_EQ(ENGINE(&bus)->last_request_len, 20);
    // Nobody at this address: the first frame is never answered.
    cmd("ATSH 7E5");
    CHECK_STR(cmd("2E F1 90 31 47 31 4A 43 35 34 34 34 52 37 32 35 32 33 36 37"),
              "NO DATA\r\r>");
}

// --- Raw CAN use, the way EV apps drive an ELM327 ---------------------------------

static void custom_flow_control_like_leafspy(void)
{
    vehicle_init(&bus, 500000, false);
    // A battery controller on non-OBD IDs with a 41-byte answer.
    sim_ecu_t *lbc = sim_add_ecu(&bus, 0x79B, 0x7BB);
    sim_reply(lbc, "2101",
              "6101 000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F"
              "20212223242526");
    lbc->pad = 0xFF;
    start();
    quiet();

    CHECK_STR(cmd("ATSP6"), "OK\r\r>");
    CHECK_STR(cmd("ATH1"), "OK\r\r>");
    CHECK_STR(cmd("ATS0"), "OK\r\r>");
    CHECK_STR(cmd("ATCAF0"), "OK\r\r>");
    CHECK_STR(cmd("ATSH79B"), "OK\r\r>");
    CHECK_STR(cmd("ATFCSH79B"), "OK\r\r>");
    CHECK_STR(cmd("ATFCSD300000"), "OK\r\r>");
    CHECK_STR(cmd("ATFCSM1"), "OK\r\r>");
    CHECK_STR(cmd("ATCRA7BB"), "OK\r\r>");
    // Raw mode: the app supplies the PCI byte itself and sees whole frames.
    CHECK_STR(cmd("022101"),
              "7BB1029610100010203\r7BB210405060708090A\r7BB220B0C0D0E0F1011\r"
              "7BB2312131415161718\r7BB24191A1B1C1D1E1F\r7BB2520212223242526\r\r>");
    CHECK_EQ(bus.log[0].id, 0x79B);
    CHECK(memcmp(bus.log[0].data, "\x02\x21\x01\x00\x00\x00\x00\x00", 8) == 0);
    CHECK_EQ(lbc->fc_count, 1);
    CHECK_EQ(lbc->last_fc.id, 0x79B);
    CHECK(memcmp(lbc->last_fc.data, "\x30\x00\x00\x00\x00\x00\x00\x00", 8) == 0);

    // The same exchange with automatic formatting.
    cmd("ATCAF1");
    cmd("ATS1");
    cmd("ATH0");
    CHECK_STR(cmd("2101"),
              "029\r0: 61 01 00 01 02 03 \r1: 04 05 06 07 08 09 0A \r"
              "2: 0B 0C 0D 0E 0F 10 11 \r3: 12 13 14 15 16 17 18 \r"
              "4: 19 1A 1B 1C 1D 1E 1F \r5: 20 21 22 23 24 25 26 \r\r>");

    // Custom flow control data (separation time 0x20) with a derived ID.
    CHECK_STR(cmd("ATFCSD 30 00 20"), "OK\r\r>");
    CHECK_STR(cmd("ATFCSM2"), "OK\r\r>");
    cmd("2101");
    CHECK_EQ(lbc->fc_count, 3);
    CHECK(memcmp(lbc->last_fc.data, "\x30\x00\x20", 3) == 0);

    // Default flow control (mode 0) with a physical header goes to that header.
    cmd("ATFCSM0");
    cmd("2101");
    CHECK_EQ(lbc->fc_count, 4);
    CHECK_EQ(lbc->last_fc.id, 0x79B);
    CHECK(memcmp(lbc->last_fc.data, "\x30\x00\x00", 3) == 0);

    // With flow control off, only the first frame arrives.
    cmd("ATCFC0");
    cmd("ATH1");
    CHECK_STR(cmd("2101"), "7BB 10 29 61 01 00 01 02 03 \r\r>");
    CHECK_EQ(lbc->fc_count, 4);

    // Without ATCRA the default OBD filter hides this ECU.
    cmd("ATCFC1");
    cmd("ATAR");
    CHECK_STR(cmd("2101"), "NO DATA\r\r>");
}

static void raw_mode_sends_exactly_what_was_typed(void)
{
    setup(500000, false);
    cmd("0100");
    cmd("ATCAF0");
    cmd("ATH1");
    CHECK_STR(cmd("02 01 0C 55 55 55 55 55"), "7E8 04 41 0C 1A F8 AA AA AA \r\r>");
    CHECK(memcmp(bus.log[bus.log_len - 1].data, "\x02\x01\x0C\x55\x55\x55\x55\x55", 8) == 0);
    cmd("ATH0");
    CHECK_STR(cmd("02 01 0C 55 55 55 55 55"), "04 41 0C 1A F8 AA AA AA \r\r>");
    // More than eight bytes cannot be one frame.
    CHECK_STR(cmd("02 01 0C 55 55 55 55 55 55"), "?\r\r>");
}

// --- Monitoring and interruption ----------------------------------------------------

static void monitor_all_until_a_key_is_pressed(void)
{
    setup(500000, false);
    bus.traffic_period_ms = 10;
    cmd("ATH1");
    typed = "x";
    typed_at = bus.now + 45;
    const char *reply = cmd("ATMA");
    CHECK(strncmp(reply, "245 01 02 03 04 05 06 07 08 \r245 01 02", 38) == 0);
    CHECK(ends_with(reply, "08 \rSTOPPED\r\r>"));
    CHECK(count_lines(reply) >= 5 && count_lines(reply) <= 8);
    // Listen-only: nothing was transmitted, not even attempted.
    CHECK(bus.listen);
    CHECK_EQ(bus.log_len, 0);
    CHECK_EQ(bus.tx_in_listen_mode, 0);
    // The interrupting character is not treated as a command.
    CHECK_STR(cmd("ATI"), "ELM327 v1.5\r\r>");
    // A request afterwards switches the controller back to normal mode.
    CHECK_STR(cmd("010C"), "SEARCHING...\r7E8 04 41 0C 1A F8 AA AA AA \r\r>");
}

static void monitor_with_filter_and_without_headers(void)
{
    setup(500000, false);
    cmd("ATCRA 7BB");
    sim_inject(&bus, bus.now + 5, 0x7BB, false, "1122334455667788");
    sim_inject(&bus, bus.now + 6, 0x100, false, "AA");
    sim_inject(&bus, bus.now + 7, 0x7BB, false, "0102");
    typed = "\r";
    typed_at = bus.now + 30;
    CHECK_STR(cmd("ATMA"), "11 22 33 44 55 66 77 88 \r01 02 \rSTOPPED\r\r>");
}

static void monitor_falls_back_to_250k(void)
{
    setup(250000, false);
    bus.traffic_period_ms = 10;
    typed = "x";
    typed_at = bus.now + 400;
    const char *reply = cmd("ATMA");
    CHECK(strncmp(reply, "01 02 03 04 05 06 07 08 \r", 25) == 0);
    CHECK(ends_with(reply, "STOPPED\r\r>"));
    CHECK_EQ(bus.log_len, 0);
}

static void monitor_buffer_full(void)
{
    setup(500000, false);
    bus.traffic_period_ms = 1;
    overflow_at = bus.now + 20;
    const char *reply = cmd("ATMA");
    CHECK(ends_with(reply, "BUFFER FULL\r\r>"));
}

static void monitor_ends_when_client_disconnects(void)
{
    setup(500000, false);
    bus.traffic_period_ms = 10;
    client_gone = true;
    uint32_t t0 = bus.now;
    cmd("ATMA");
    CHECK(bus.now - t0 < 50);
}

static void request_interrupted_by_input(void)
{
    setup(500000, false);
    cmd("ATAT0");
    cmd("0100");
    ENGINE(&bus)->delay_ms = 120;
    TRANSMISSION(&bus)->delay_ms = 120;
    typed = "A";
    typed_at = bus.now + 30;
    CHECK_STR(cmd("010D"), "STOPPED\r\r>");
}

static void line_feed_after_carriage_return_does_not_interrupt(void)
{
    setup(500000, false);
    cmd("0100");
    // A client that ends lines with CR LF: the LF shows up while the
    // request is already running.
    typed = "\n";
    typed_at = 0;
    CHECK_STR(cmd("010C"), "41 0C 1A F8 \r\r>");
}

static void bus_in_use_elsewhere(void)
{
    setup(500000, false);
    bus_available = false;
    CHECK_STR(cmd("0100"), "BUS BUSY\r\r>");
    CHECK_STR(cmd("ATMA"), "BUS BUSY\r\r>");
    CHECK_STR(cmd("ATI"), "ELM327 v1.5\r\r>");
    CHECK_EQ(bus.log_len, 0);
    CHECK(!bus.open);
}

void run_elm_tests(void)
{
    RUN(reset_echo_and_linefeeds);
    RUN(information_commands);
    RUN(accepted_and_rejected_commands);
    RUN(flow_control_mode_needs_its_settings);
    RUN(input_limits);
    RUN(search_and_basic_request);
    RUN(typical_app_init_sequence);
    RUN(header_formats);
    RUN(multi_frame_formats);
    RUN(vehicle_with_29bit_ids);
    RUN(vehicle_at_250k);
    RUN(connection_failures);
    RUN(ignition_cycle_triggers_new_search);
    RUN(response_count_and_timing);
    RUN(adaptive_timing_shortens_the_wait);
    RUN(adaptive_timing_recovers_from_a_missed_answer);
    RUN(adaptive_timing_after_a_long_answer);
    RUN(adaptive_timing_per_request_id);
    RUN(raw_mode_long_answer_with_slow_frames);
    RUN(repeat_last_command);
    RUN(responses_off);
    RUN(variable_dlc);
    RUN(physical_addressing_and_filters);
    RUN(multi_frame_request);
    RUN(custom_flow_control_like_leafspy);
    RUN(raw_mode_sends_exactly_what_was_typed);
    RUN(monitor_all_until_a_key_is_pressed);
    RUN(monitor_with_filter_and_without_headers);
    RUN(monitor_falls_back_to_250k);
    RUN(monitor_buffer_full);
    RUN(monitor_ends_when_client_disconnects);
    RUN(request_interrupted_by_input);
    RUN(line_feed_after_carriage_return_does_not_interrupt);
    RUN(bus_in_use_elsewhere);
}
