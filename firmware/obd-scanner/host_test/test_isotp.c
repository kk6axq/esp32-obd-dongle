// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "test.h"
#include "isotp.h"

static sim_bus_t bus;
static canlink_t link;
static isotp_result_t res;
static isotp_config_t cfg;

static void setup(bool ext)
{
    vehicle_init(&bus, 500000, ext);
    canlink_init(&link, &bus.hal);
    CHECK_EQ(canlink_open(&link, 500000), CANLINK_OK);
    isotp_config_defaults(&cfg);
    cfg.ext = ext;
    cfg.tx_id = ext ? 0x18DB33F1 : 0x7DF;
    cfg.rx_id = ext ? 0x18DAF100 : 0x7E8;
    cfg.rx_mask = ext ? 0x1FFFFF00 : 0x7F8;
}

static isotp_status_t request(const char *hex)
{
    uint8_t req[64];
    size_t n = sim_hex(hex, req, sizeof(req));
    return isotp_transact(&link, &cfg, req, n, &res);
}

static void single_frame_two_ecus(void)
{
    setup(false);
    CHECK_EQ(request("0100"), ISOTP_OK);
    CHECK_EQ(res.count, 2);
    CHECK_EQ(res.msg[0].id, 0x7E8);
    CHECK(res.msg[0].complete);
    CHECK_EQ(res.msg[0].stored, 6);     // padding bytes are not part of it
    CHECK(memcmp(res.msg[0].data, "\x41\x00\xBE\x3F\xA8\x13", 6) == 0);
    CHECK_EQ(res.msg[1].id, 0x7E9);
    CHECK(memcmp(res.msg[1].data, "\x41\x00\x80\x00\x00\x00", 6) == 0);
}

static void multi_frame_response_with_flow_control(void)
{
    setup(false);
    CHECK_EQ(request("0902"), ISOTP_OK);
    CHECK_EQ(res.count, 1);
    CHECK(res.msg[0].complete);
    CHECK_EQ(res.msg[0].length, 20);
    CHECK_EQ(res.msg[0].stored, 20);
    CHECK(memcmp(res.msg[0].data + 3, TEST_VIN, 17) == 0);
    // Exactly one flow control frame, to the physical ID of the responder,
    // "continue to send" with no limits, padded to eight bytes.
    CHECK_EQ(ENGINE(&bus)->fc_count, 1);
    CHECK_EQ(ENGINE(&bus)->last_fc.id, 0x7E0);
    CHECK_EQ(ENGINE(&bus)->last_fc.dlc, 8);
    CHECK(memcmp(ENGINE(&bus)->last_fc.data, "\x30\x00\x00\x00\x00\x00\x00\x00", 8) == 0);
    CHECK_EQ(TRANSMISSION(&bus)->fc_count, 0);
}

static void multi_frame_29bit(void)
{
    setup(true);
    CHECK_EQ(request("0902"), ISOTP_OK);
    CHECK_EQ(res.count, 1);
    CHECK_EQ(res.msg[0].id, 0x18DAF110);
    CHECK(res.msg[0].complete);
    CHECK(memcmp(res.msg[0].data + 3, TEST_VIN, 17) == 0);
    CHECK_EQ(ENGINE(&bus)->last_fc.id, 0x18DA10F1);
    CHECK(ENGINE(&bus)->last_fc.ext);
}

static void multi_and_single_frame_interleaved(void)
{
    setup(false);
    // Engine answers service 03 with a multi-frame message, transmission
    // with a single frame that arrives between the engine's frames.
    CHECK_EQ(request("03"), ISOTP_OK);
    CHECK_EQ(res.count, 2);
    CHECK_EQ(res.msg[0].id, 0x7E8);
    CHECK(res.msg[0].complete);
    CHECK_EQ(res.msg[0].stored, 12);
    CHECK(memcmp(res.msg[0].data, "\x43\x05\x01\x33\x03\x01\x04\x20\x01\x71\xC1\x00", 12) == 0);
    CHECK_EQ(res.msg[1].id, 0x7E9);
    CHECK(res.msg[1].complete);
    CHECK_EQ(res.msg[1].stored, 4);
}

static void two_multi_frame_responses_interleaved(void)
{
    setup(false);
    sim_reply(TRANSMISSION(&bus), "0902", "490201 5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A5A");
    CHECK_EQ(request("0902"), ISOTP_OK);
    CHECK_EQ(res.count, 2);
    CHECK(res.msg[0].complete && res.msg[1].complete);
    CHECK(memcmp(res.msg[0].data + 3, TEST_VIN, 17) == 0);
    CHECK(memcmp(res.msg[1].data + 3, "ZZZZZZZZZZZZZZZZZ", 17) == 0);
    // Each sender got its own flow control frame.
    CHECK_EQ(ENGINE(&bus)->fc_count, 1);
    CHECK_EQ(TRANSMISSION(&bus)->fc_count, 1);
    CHECK_EQ(TRANSMISSION(&bus)->last_fc.id, 0x7E1);
}

static void sequence_error_drops_message(void)
{
    setup(false);
    // 30 bytes: first frame plus four consecutive frames, the second of
    // which carries the wrong sequence number.
    sim_reply(ENGINE(&bus), "0906",
              "490601 000102030405060708090A0B0C0D0E0F101112131415161718191A");
    ENGINE(&bus)->skip_sn = true;
    CHECK_EQ(request("0906"), ISOTP_OK);
    CHECK_EQ(res.count, 1);
    CHECK(!res.msg[0].complete);
}

static void sender_that_stops_after_first_frame(void)
{
    setup(false);
    ENGINE(&bus)->ignore_fc = true;
    uint32_t t0 = bus.now;
    CHECK_EQ(request("0902"), ISOTP_OK);
    CHECK_EQ(res.count, 1);
    CHECK(!res.msg[0].complete);
    // Gave up after the consecutive-frame timeout, not later.
    CHECK(bus.now - t0 <= cfg.cf_timeout_ms + 50u);
}

static void long_response_is_received_but_truncated(void)
{
    setup(false);
    sim_reply_t *r = &ENGINE(&bus)->replies[ENGINE(&bus)->reply_count++];
    r->req_len = sim_hex("0908", r->req, sizeof(r->req));
    r->resp_len = 600;
    for (size_t i = 0; i < r->resp_len; i++) {
        r->resp[i] = (uint8_t)i;
    }
    r->resp[0] = 0x49;
    CHECK_EQ(request("0908"), ISOTP_OK);
    CHECK_EQ(res.count, 1);
    CHECK(res.msg[0].complete);
    CHECK_EQ(res.msg[0].length, 600);
    CHECK_EQ(res.msg[0].stored, ISOTP_MAX_PAYLOAD);
    CHECK_EQ(res.msg[0].data[ISOTP_MAX_PAYLOAD - 1], (uint8_t)(ISOTP_MAX_PAYLOAD - 1));
}

static void response_pending_extends_the_wait(void)
{
    setup(false);
    ENGINE(&bus)->pending = 2;
    cfg.handle_pending = true;
    cfg.tx_id = 0x7E0;
    uint32_t t0 = bus.now;
    CHECK_EQ(request("04"), ISOTP_OK);
    CHECK_EQ(res.count, 1);
    CHECK(res.msg[0].complete);
    CHECK_EQ(res.msg[0].data[0], 0x44);
    CHECK(bus.now - t0 >= 800);
}

static void max_responses_ends_early(void)
{
    setup(false);
    uint32_t t0 = bus.now;
    CHECK_EQ(request("010D"), ISOTP_OK);
    uint32_t full = bus.now - t0;
    CHECK_EQ(res.count, 2);

    cfg.max_responses = 1;
    t0 = bus.now;
    CHECK_EQ(request("010D"), ISOTP_OK);
    CHECK_EQ(res.count, 1);
    CHECK(bus.now - t0 < full);
    CHECK_EQ(bus.now - t0, ENGINE(&bus)->delay_ms);
}

static void multi_frame_request(void)
{
    setup(false);
    const char *req = "2E F190 3147314A4335343434523732353233 3637";   // 20 bytes
    sim_reply(ENGINE(&bus), req, "6EF190");
    cfg.tx_id = 0x7E0;
    CHECK_EQ(request(req), ISOTP_OK);
    CHECK_EQ(ENGINE(&bus)->last_request_len, 20);
    CHECK(memcmp(ENGINE(&bus)->last_request + 3, TEST_VIN, 17) == 0);
    CHECK_EQ(res.count, 1);
    CHECK(memcmp(res.msg[0].data, "\x6E\xF1\x90", 3) == 0);
    // First frame, then two consecutive frames; the last one padded.
    CHECK_EQ(bus.log_len, 3);
    CHECK(memcmp(bus.log[0].data, "\x10\x14\x2E\xF1\x90\x31\x47\x31", 8) == 0);
    CHECK(memcmp(bus.log[1].data, "\x21\x4A\x43\x35\x34\x34\x34\x52", 8) == 0);
    CHECK(memcmp(bus.log[2].data, "\x22\x37\x32\x35\x32\x33\x36\x37", 8) == 0);
}

static void multi_frame_request_without_flow_control(void)
{
    setup(false);
    cfg.tx_id = 0x7E5;     // nobody home at this address
    uint32_t t0 = bus.now;
    CHECK_EQ(request("2E F190 3147314A4335343434523732353233 3637"), ISOTP_ERR_FC);
    CHECK_EQ(bus.log_len, 1);      // only the first frame went out
    CHECK(bus.now - t0 <= ISOTP_FC_WAIT_MS + 10u);
}

static void no_padding_when_disabled(void)
{
    setup(false);
    cfg.pad = false;
    CHECK_EQ(request("0100"), ISOTP_OK);
    CHECK_EQ(bus.log[0].dlc, 3);
}

static void unrelated_frames_are_ignored(void)
{
    setup(false);
    sim_inject(&bus, bus.now + 2, 0x7E8, true, "0641 00FFFFFFFF");   // 29-bit look-alike
    sim_inject(&bus, bus.now + 3, 0x3E8, false, "0641 00FFFFFFFF");
    sim_inject(&bus, bus.now + 4, 0x7E8, false, "0941 00FFFFFFFF AA"); // SF length > 7
    sim_inject(&bus, bus.now + 5, 0x7EA, false, "21 0102030405 06 07"); // CF without FF
    CHECK_EQ(request("0100"), ISOTP_OK);
    CHECK_EQ(res.count, 2);
    CHECK_EQ(res.msg[0].id, 0x7E8);
    CHECK_EQ(res.msg[1].id, 0x7E9);
}

static void more_responders_than_slots(void)
{
    setup(false);
    for (unsigned i = 0; i < 12; i++) {
        sim_inject(&bus, bus.now + 2 + i, 0x7E8 + (i % 8), false, "0441 0D 32 00");
    }
    CHECK_EQ(request("0199"), ISOTP_OK);
    CHECK_EQ(res.count, ISOTP_MAX_RESPONSES);
    CHECK_EQ(res.frames, 12);
}

void run_isotp_tests(void)
{
    RUN(single_frame_two_ecus);
    RUN(multi_frame_response_with_flow_control);
    RUN(multi_frame_29bit);
    RUN(multi_and_single_frame_interleaved);
    RUN(two_multi_frame_responses_interleaved);
    RUN(sequence_error_drops_message);
    RUN(sender_that_stops_after_first_frame);
    RUN(long_response_is_received_but_truncated);
    RUN(response_pending_extends_the_wait);
    RUN(max_responses_ends_early);
    RUN(multi_frame_request);
    RUN(multi_frame_request_without_flow_control);
    RUN(no_padding_when_disabled);
    RUN(unrelated_frames_are_ignored);
    RUN(more_responders_than_slots);
}
