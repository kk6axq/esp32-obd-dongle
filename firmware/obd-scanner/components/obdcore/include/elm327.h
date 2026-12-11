// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// ELM327 command interpreter for the CAN protocols.
//
// The interpreter is fed the bytes a client sends and writes its replies
// through a callback, so the same code serves BLE, TCP and the web console.
// A command runs to completion inside elm_feed().

#ifndef ELM327_H
#define ELM327_H

#include "obd.h"

#ifdef __cplusplus
extern "C" {
#endif

// Longest accepted command line, not counting spaces.
#define ELM_LINE_MAX      272
// Longest request in data bytes (sent as a multi-frame message above 7).
#define ELM_MAX_REQUEST   128
#define ELM_OUT_BUF       256
#define ELM_LATENCY_SLOTS 4      // request IDs tracked for adaptive timing

#define ELM_VERSION_STRING  "ELM327 v1.5"

// Return values of elm_io_t.poll_input besides a byte value 0..255.
#define ELM_INPUT_NONE    (-1)
#define ELM_INPUT_CLOSED  (-2)   // client is gone; stop whatever is running

typedef struct {
    void *ctx;

    // Deliver reply text to the client. May block, but not indefinitely.
    void (*write)(void *ctx, const char *data, size_t len);

    // Non-blocking check for input that arrives while a command is still
    // running. A real ELM327 stops the running command on any received
    // character. Returns the byte and consumes it.
    int (*poll_input)(void *ctx);

    // Optional. Called around every use of the CAN bus so that several
    // interpreters and the web scanner can share one controller.
    bool (*bus_acquire)(void *ctx);
    void (*bus_release)(void *ctx);

    // Text returned by ATRV, e.g. "12.0V".
    const char *voltage;
} elm_io_t;

typedef struct {
    bool    echo;
    bool    linefeed;
    bool    spaces;
    bool    headers;
    bool    show_dlc;
    bool    responses;
    bool    caf;             // automatic ISO-TP formatting
    bool    cfc;             // automatic flow control
    bool    variable_dlc;
    bool    silent_monitor;
    uint8_t adaptive;        // ATAT 0/1/2
    uint8_t timeout;         // ATST value, units of 4 ms

    uint8_t protocol;        // as set by ATSP: 0..0xC
    bool    protocol_auto;

    bool     header_set;
    uint32_t header;
    uint8_t  header_digits;  // 3, 6 or 8
    uint8_t  can_priority;   // ATCP, top five bits of a 29-bit ID

    uint8_t  fc_mode;
    bool     fc_header_set;
    uint32_t fc_header;
    uint8_t  fc_data[5];
    uint8_t  fc_data_len;

    bool     cra_set;        // ATCRA
    uint32_t cra_id;
    uint32_t cra_mask;
    bool     filter_set;     // ATCF
    uint32_t filter;
    bool     mask_set;       // ATCM
    uint32_t mask;
} elm_settings_t;

// Smoothed time to the first response frame for one request ID.
// ms == 0 means no measurement (the slot is free or was reset).
typedef struct {
    uint32_t id;
    uint16_t ms;
} elm_latency_t;

typedef struct {
    elm_io_t       io;
    elm_settings_t s;
    obd_t          obd;      // holds the active protocol and the receive buffers

    char   line[ELM_LINE_MAX + 1];
    size_t line_len;
    bool   line_overflow;
    char   last[ELM_LINE_MAX + 1];

    char   out[ELM_OUT_BUF];
    size_t out_len;

    // State of the request being executed.
    unsigned printed;        // response lines written
    bool     stopped;        // interrupted by the client
    // Adaptive timing, per request ID: ECUs polled in turn can respond
    // at very different speeds.
    elm_latency_t latency[ELM_LATENCY_SLOTS];
    uint8_t       latency_next;  // slot to replace next (round-robin)
} elm_t;

void elm_init(elm_t *elm, canlink_t *link, const elm_io_t *io);

// Back to power-on state. Call when a client connects or disconnects.
void elm_reset(elm_t *elm);

// Process received bytes. Replies are written before this returns.
void elm_feed(elm_t *elm, const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif // ELM327_H
