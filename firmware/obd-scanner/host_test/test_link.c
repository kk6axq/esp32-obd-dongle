// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// Protocol detection and the listen-before-talk rules. The assertions that
// matter most here are about what the dongle did NOT put on the bus.

#include "test.h"
#include "obd.h"

static sim_bus_t bus;
static canlink_t link;
static obd_t obd;

static void setup(uint32_t bitrate, bool ext)
{
    vehicle_init(&bus, bitrate, ext);
    canlink_init(&link, &bus.hal);
    obd_init(&obd, &link);
}

static void detect_11bit_500k_silent_bus(void)
{
    setup(500000, false);
    CHECK_EQ(obd_detect(&obd), OBD_OK);
    CHECK_EQ(obd.protocol, OBD_PROTO_CAN_11_500);
    CHECK_EQ(obd.ecu_count, 2);
    CHECK_EQ(obd.ecu_ids[0], 0x7E8);
    CHECK_EQ(obd.ecu_ids[1], 0x7E9);
    // One probe, acknowledged, nothing else.
    CHECK_EQ(bus.log_len, 1);
    CHECK_EQ(bus.log[0].id, 0x7DF);
    CHECK_EQ(bus.log[0].dlc, 8);
    CHECK(memcmp(bus.log[0].data, "\x02\x01\x00\x00\x00\x00\x00\x00", 8) == 0);
    CHECK_EQ(bus.tx_unacked, 0);
    CHECK_EQ(bus.tx_in_listen_mode, 0);
}

static void detect_29bit_500k(void)
{
    setup(500000, true);
    CHECK_EQ(obd_detect(&obd), OBD_OK);
    CHECK_EQ(obd.protocol, OBD_PROTO_CAN_29_500);
    CHECK_EQ(obd.ecu_ids[0], 0x18DAF110);
    // 11-bit probe first (acknowledged but unanswered), then 29-bit.
    CHECK_EQ(bus.log_len, 2);
    CHECK_EQ(bus.log[0].id, 0x7DF);
    CHECK(!bus.log[0].ext);
    CHECK_EQ(bus.log[1].id, 0x18DB33F1);
    CHECK(bus.log[1].ext);
}

static void detect_250k_silent_bus_sends_one_bad_frame_at_most(void)
{
    setup(250000, false);
    CHECK_EQ(obd_detect(&obd), OBD_OK);
    CHECK_EQ(obd.protocol, OBD_PROTO_CAN_11_250);
    // A silent bus cannot be classified by listening. The 500k probe went
    // out exactly once, single-shot, and the 29-bit/500k variant was skipped.
    CHECK_EQ(bus.tx_wrong_rate, 1);
    CHECK_EQ(bus.tx_retransmitting, 0);
    CHECK_EQ(bus.log_len, 2);
}

static void detect_250k_busy_bus_sends_nothing_at_wrong_rate(void)
{
    setup(250000, false);
    bus.traffic_period_ms = 10;
    CHECK_EQ(obd_detect(&obd), OBD_OK);
    CHECK_EQ(obd.protocol, OBD_PROTO_CAN_11_250);
    // Listening at 500k saw only errors, so nothing was transmitted there.
    CHECK_EQ(bus.tx_wrong_rate, 0);
    CHECK_EQ(bus.tx_unacked, 0);
    CHECK_EQ(bus.log_len, 1);
}

static void detect_29bit_250k_busy_bus(void)
{
    setup(250000, true);
    bus.traffic_period_ms = 20;
    CHECK_EQ(obd_detect(&obd), OBD_OK);
    CHECK_EQ(obd.protocol, OBD_PROTO_CAN_29_250);
    CHECK_EQ(bus.tx_wrong_rate, 0);
}

static void detect_500k_busy_bus(void)
{
    setup(500000, false);
    bus.traffic_period_ms = 5;
    CHECK_EQ(obd_detect(&obd), OBD_OK);
    CHECK_EQ(obd.protocol, OBD_PROTO_CAN_11_500);
    CHECK(link.verified);
    CHECK_EQ(bus.log_len, 1);
}

static void detect_nothing_connected(void)
{
    // Dongle powered on the bench: no other node at all.
    sim_init(&bus, 500000, false);
    canlink_init(&link, &bus.hal);
    obd_init(&obd, &link);
    CHECK_EQ(obd_detect(&obd), OBD_ERR_NO_RESPONSE);
    CHECK_EQ(obd.protocol, OBD_PROTO_NONE);
    // One single-shot attempt per bit rate, no retransmission, and the
    // controller is left closed.
    CHECK_EQ(bus.log_len, 2);
    CHECK_EQ(bus.tx_retransmitting, 0);
    CHECK(!bus.open);
}

static void detect_live_bus_without_obd(void)
{
    // A bus with traffic at 500k where nobody speaks OBD (for example a
    // manufacturer-specific bus on the alternate pins).
    sim_init(&bus, 500000, false);
    bus.other_nodes = true;
    bus.traffic_period_ms = 10;
    canlink_init(&link, &bus.hal);
    obd_init(&obd, &link);
    CHECK_EQ(obd_detect(&obd), OBD_ERR_NO_RESPONSE);
    // Both probes at 500k, nothing at 250k.
    CHECK_EQ(bus.log_len, 2);
    CHECK_EQ(bus.tx_wrong_rate, 0);
    CHECK_EQ(bus.tx_unacked, 0);
    CHECK(!bus.open);
}

static void link_refuses_wrong_bitrate(void)
{
    setup(250000, false);
    bus.traffic_period_ms = 10;
    CHECK_EQ(canlink_open(&link, 500000), CANLINK_ERR_BITRATE);
    CHECK_EQ(link.bitrate, 0);
    can_frame_t f = { .id = 0x7DF, .dlc = 8 };
    CHECK_EQ(canlink_send(&link, &f), CANLINK_ERR_CLOSED);
    CHECK_EQ(bus.log_len, 0);
}

static void link_listen_mode_never_transmits(void)
{
    setup(500000, false);
    CHECK_EQ(canlink_open_listen(&link, 500000), CANLINK_OK);
    can_frame_t f = { .id = 0x7DF, .dlc = 8 };
    CHECK_EQ(canlink_send(&link, &f), CANLINK_ERR_CLOSED);
    CHECK_EQ(bus.log_len, 0);
    CHECK_EQ(bus.tx_in_listen_mode, 0);
}

static void link_recovers_after_bus_goes_away(void)
{
    setup(500000, false);
    CHECK_EQ(obd_detect(&obd), OBD_OK);
    CHECK(link.verified);

    // Ignition off: nobody acknowledges any more.
    size_t ecus = bus.ecu_count;
    bus.ecu_count = 0;
    uint8_t req[] = { 0x01, 0x0C };
    CHECK_EQ(obd_request(&obd, req, 2), OBD_ERR_BUS);
    CHECK_EQ(obd.protocol, OBD_PROTO_NONE);
    CHECK(!bus.open);                 // controller closed, error state cleared
    CHECK_EQ(obd_request(&obd, req, 2), OBD_ERR_NOT_CONNECTED);

    // Ignition back on: detection works again, starting with a listen.
    bus.ecu_count = ecus;
    CHECK_EQ(obd_detect(&obd), OBD_OK);
    CHECK_EQ(obd_request(&obd, req, 2), OBD_OK);
}

void run_link_tests(void)
{
    RUN(detect_11bit_500k_silent_bus);
    RUN(detect_29bit_500k);
    RUN(detect_250k_silent_bus_sends_one_bad_frame_at_most);
    RUN(detect_250k_busy_bus_sends_nothing_at_wrong_rate);
    RUN(detect_29bit_250k_busy_bus);
    RUN(detect_500k_busy_bus);
    RUN(detect_nothing_connected);
    RUN(detect_live_bus_without_obd);
    RUN(link_refuses_wrong_bitrate);
    RUN(link_listen_mode_never_transmits);
    RUN(link_recovers_after_bus_goes_away);
}
