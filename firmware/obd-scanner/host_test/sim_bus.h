// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// Simulated CAN bus with scripted ECUs, for the host tests. Time is
// virtual: it advances only when the code under test waits, so tests run
// instantly and timing behaviour is deterministic.

#ifndef SIM_BUS_H
#define SIM_BUS_H

#include "can_hal.h"

#define SIM_MAX_ECUS     4
#define SIM_MAX_REPLIES  48
#define SIM_QUEUE_LEN    512
#define SIM_LOG_LEN      256

typedef struct {
    uint8_t req[64];
    size_t  req_len;
    uint8_t resp[700];
    size_t  resp_len;
} sim_reply_t;

typedef struct {
    uint32_t phys_id;        // physical request ID this ECU listens on
    uint32_t resp_id;
    uint16_t delay_ms;       // request to first response frame
    uint16_t cf_gap_ms;      // between consecutive frames of a long answer
    uint8_t  pad;            // padding byte in its frames
    bool     ignore_fc;      // never continues after a first frame
    bool     skip_sn;        // sends a wrong sequence number (fault injection)
    uint8_t  pending;        // "response pending" replies before the real one

    sim_reply_t replies[SIM_MAX_REPLIES];
    size_t      reply_count;

    // Multi-frame transmission in progress.
    const sim_reply_t *tx;
    size_t  tx_pos;
    uint8_t tx_sn;

    // Multi-frame request being received.
    uint8_t rx[300];
    size_t  rx_len, rx_pos;

    // What the tester did, for assertions.
    unsigned    fc_count;
    can_frame_t last_fc;
    uint8_t     last_request[300];
    size_t      last_request_len;
} sim_ecu_t;

typedef struct {
    uint32_t    t;
    can_frame_t frame;
} sim_event_t;

typedef struct {
    // Bus properties.
    uint32_t  bitrate;       // what the vehicle actually runs at
    bool      ext;           // 29-bit OBD addressing
    sim_ecu_t ecu[SIM_MAX_ECUS];
    size_t    ecu_count;
    bool      other_nodes;   // nodes that ACK but never answer OBD requests
    uint32_t  traffic_period_ms;   // periodic background frame, 0 = silent bus

    // Controller as driven through the HAL.
    bool     open, listen;
    uint32_t ctrl_bitrate;
    uint32_t now;
    uint32_t next_traffic;
    can_stats_t stats;

    sim_event_t queue[SIM_QUEUE_LEN];
    size_t      queue_len;

    // Everything the device under test put on the bus.
    can_frame_t log[SIM_LOG_LEN];
    size_t      log_len;
    unsigned    tx_acked;
    unsigned    tx_wrong_rate;       // frames sent at a bit rate the bus does not use
    unsigned    tx_unacked;          // frames nobody acknowledged (any reason)
    unsigned    tx_retransmitting;   // of those, sent with retransmission enabled
    unsigned    tx_in_listen_mode;   // must stay 0

    can_hal_t hal;
} sim_bus_t;

void sim_init(sim_bus_t *bus, uint32_t bitrate, bool ext);
sim_ecu_t *sim_add_ecu(sim_bus_t *bus, uint32_t phys_id, uint32_t resp_id);
void sim_reply(sim_ecu_t *ecu, const char *req_hex, const char *resp_hex);
// Put a frame on the bus at a given time from "some other node".
void sim_inject(sim_bus_t *bus, uint32_t t, uint32_t id, bool ext, const char *data_hex);

size_t sim_hex(const char *hex, uint8_t *out, size_t max);

#endif
