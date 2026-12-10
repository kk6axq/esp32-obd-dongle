// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// Minimal CAN controller interface. The protocol code in this component
// talks to the bus only through this table of functions, so it can run
// against the ESP32 TWAI driver on the dongle and against a simulated bus
// in the host tests.

#ifndef CAN_HAL_H
#define CAN_HAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t id;      // 11-bit or 29-bit identifier
    bool     ext;     // true for a 29-bit identifier
    uint8_t  dlc;     // 0..8
    uint8_t  data[8];
} can_frame_t;

typedef enum {
    CAN_TX_OK = 0,
    CAN_TX_NO_ACK,    // nobody acknowledged the frame, or it could not be sent in time
    CAN_TX_ERROR,     // controller not running, bus-off, invalid frame
} can_tx_result_t;

typedef struct {
    uint32_t bus_errors;  // bit/stuff/CRC/form errors seen since open()
    uint32_t rx_lost;     // received frames dropped since open()
    bool     bus_off;
} can_stats_t;

typedef struct can_hal {
    void *ctx;

    // Start the controller at `bitrate` bit/s. In listen-only mode the
    // controller must not drive the bus at all: no ACK, no error frames.
    // Called only while closed.
    bool (*open)(void *ctx, uint32_t bitrate, bool listen_only);

    // Stop the controller and abort any transmission in progress. This is
    // also the recovery path after errors, so it must leave the controller
    // in a state from which open() starts clean (error counters reset).
    void (*close)(void *ctx);

    // Transmit one frame and wait until it was acknowledged on the bus.
    // With `single_shot` the controller makes exactly one attempt and does
    // not retransmit after an error or a lost arbitration.
    // After any result other than CAN_TX_OK the caller closes the controller.
    can_tx_result_t (*send)(void *ctx, const can_frame_t *frame,
                            bool single_shot, uint32_t timeout_ms);

    // Wait up to `timeout_ms` for a received frame.
    bool (*receive)(void *ctx, can_frame_t *frame, uint32_t timeout_ms);

    void (*get_stats)(void *ctx, can_stats_t *stats);

    // Monotonic milliseconds, and a plain delay.
    uint32_t (*now_ms)(void *ctx);
    void (*delay_ms)(void *ctx, uint32_t ms);
} can_hal_t;

#ifdef __cplusplus
}
#endif

#endif // CAN_HAL_H
