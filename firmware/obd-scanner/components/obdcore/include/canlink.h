// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// Guarded access to the CAN controller.
//
// Everything that transmits goes through this layer. Its job is to make
// sure the dongle never disturbs a vehicle bus by talking at the wrong bit
// rate, and to bring the controller back after a failed transmission.

#ifndef CANLINK_H
#define CANLINK_H

#include "can_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

// How long canlink_open() listens before it allows transmission.
#define CANLINK_SNIFF_MS       120
// Upper bound for getting one frame onto the bus and acknowledged.
#define CANLINK_TX_TIMEOUT_MS  100

typedef enum {
    CANLINK_OK = 0,
    CANLINK_ERR_HW,       // controller could not be started
    CANLINK_ERR_BITRATE,  // bus is active at a different bit rate; nothing was sent
    CANLINK_ERR_NO_ACK,   // frame was sent but nobody acknowledged it
    CANLINK_ERR_CLOSED,   // link is closed or in listen-only mode
} canlink_status_t;

typedef struct {
    const can_hal_t *hal;
    uint32_t bitrate;      // 0 while closed
    bool     listen_only;
    // True once a valid frame was received, or one of ours acknowledged, at
    // the current bit rate. Until then transmissions are single-shot.
    bool     verified;
    // Running totals, used only for the activity LED.
    uint32_t tx_frames;
    uint32_t rx_frames;
} canlink_t;

void canlink_init(canlink_t *link, const can_hal_t *hal);

// Make the link ready to transmit at `bitrate`. Does nothing if it already
// is. Otherwise listens first; see canlink.c for the rules.
canlink_status_t canlink_open(canlink_t *link, uint32_t bitrate);

// Open in listen-only mode (bus monitoring). Never transmits.
canlink_status_t canlink_open_listen(canlink_t *link, uint32_t bitrate);

void canlink_close(canlink_t *link);

canlink_status_t canlink_send(canlink_t *link, const can_frame_t *frame);
bool canlink_receive(canlink_t *link, can_frame_t *frame, uint32_t timeout_ms);

uint32_t canlink_now(const canlink_t *link);
void canlink_delay(const canlink_t *link, uint32_t ms);

// Frames lost by the controller since the link was opened.
uint32_t canlink_rx_lost(const canlink_t *link);

#ifdef __cplusplus
}
#endif

#endif // CANLINK_H
