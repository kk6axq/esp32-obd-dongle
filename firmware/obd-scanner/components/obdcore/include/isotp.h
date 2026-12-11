// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// ISO 15765-2 (ISO-TP) request/response exchange over classic CAN.
//
// The model is a blocking transaction: send one request, then collect the
// responses of every node that answers until the bus goes quiet. That is
// all an OBD tester needs, and it keeps the code free of background state.

#ifndef ISOTP_H
#define ISOTP_H

#include "canlink.h"

#ifdef __cplusplus
extern "C" {
#endif

// How many separate responses one transaction can hold. A functional OBD
// request is answered by at most eight ECUs.
#define ISOTP_MAX_RESPONSES     8
// Stored bytes per response. Longer messages are still received to the end
// (so the sender is not left waiting) but stored truncated.
#define ISOTP_MAX_PAYLOAD       512
// Largest request that isotp_transact() will send.
#define ISOTP_MAX_REQUEST       255
// Hard limit for one transaction, whatever the individual timeouts add up to.
#define ISOTP_MAX_TRANSACTION_MS 8000
// Wait for a flow control frame while sending a multi-frame request (N_Bs).
#define ISOTP_FC_WAIT_MS        1000
// Extended wait after a "response pending" negative response (P2*).
#define ISOTP_PENDING_WAIT_MS   5000

typedef enum {
    ISOTP_FRAME_SINGLE,
    ISOTP_FRAME_FIRST,
    ISOTP_FRAME_CONSECUTIVE,
    ISOTP_FRAME_FLOW,
    ISOTP_FRAME_RAW,       // not interpreted (raw mode) or not valid ISO-TP
} isotp_frame_kind_t;

// What the protocol layer made of one received frame. Handed to the frame
// observer, which the ELM327 emulator uses to print responses frame by frame.
typedef struct {
    isotp_frame_kind_t kind;
    const uint8_t *payload;   // data bytes after the PCI
    uint8_t  payload_len;
    uint16_t total_len;       // FIRST: announced message length
    uint8_t  sequence;        // CONSECUTIVE: sequence number 0..15
} isotp_frame_info_t;

typedef void (*isotp_frame_cb)(void *ctx, const can_frame_t *frame,
                               const isotp_frame_info_t *info);
// Returns true to end the transaction early.
typedef bool (*isotp_abort_cb)(void *ctx);

typedef struct {
    // Request addressing.
    uint32_t tx_id;
    bool     ext;

    // Responses are frames with (id & rx_mask) == (rx_id & rx_mask) and the
    // same identifier length as the request.
    uint32_t rx_id;
    uint32_t rx_mask;

    // Flow control frames sent in reply to a first frame. By default the
    // ID is derived from the responder's ID (see isotp_fc_id_for) and the
    // data is "continue to send, no limits" (30 00 00).
    bool     send_fc;
    bool     fc_id_set;      // use fc_id instead of the derived ID
    uint32_t fc_id;
    uint8_t  fc_data[5];
    uint8_t  fc_data_len;    // 0 = default data

    // Pad transmitted frames to 8 bytes. ISO 15765-4 requires it.
    bool    pad;
    uint8_t pad_byte;

    // Raw mode: the request bytes are sent as one CAN frame without a PCI
    // byte and received frames are passed to the observer uninterpreted.
    bool raw;

    // Treat negative response code 0x78 (response pending) as "keep
    // waiting" instead of as an answer.
    bool handle_pending;

    uint16_t response_timeout_ms;  // wait for the first response frame
    uint16_t idle_timeout_ms;      // quiet time that ends the collection
    uint16_t cf_timeout_ms;        // largest gap inside a multi-frame response
    uint8_t  max_responses;        // stop after this many; 0 = until quiet
    bool     no_response;          // send only, do not listen

    isotp_frame_cb on_frame;
    isotp_abort_cb should_abort;
    void *cb_ctx;
} isotp_config_t;

typedef struct {
    uint32_t id;         // CAN ID of the responder
    uint16_t length;     // message length as announced by the sender
    uint16_t stored;     // bytes available in data[]
    uint16_t received;   // bytes received so far (internal)
    uint8_t  next_sn;    // (internal)
    bool     complete;
    uint8_t  data[ISOTP_MAX_PAYLOAD];
} isotp_message_t;

typedef struct {
    isotp_message_t msg[ISOTP_MAX_RESPONSES];
    uint8_t  count;          // slots in use, complete or not
    uint16_t frames;         // response frames seen (all kinds)
    uint32_t first_frame_ms; // time from request to the first response frame
    uint32_t last_frame_ms;  // time from request to the last response frame
} isotp_result_t;

typedef enum {
    ISOTP_OK = 0,        // request sent; see result for what came back
    ISOTP_ERR_TX,        // request could not be sent (no ACK, link closed)
    ISOTP_ERR_FC,        // multi-frame request: no or bad flow control
    ISOTP_ERR_TOO_LONG,
    ISOTP_ABORTED,
} isotp_status_t;

// Fill a config with ISO 15765-4 defaults (padding, auto flow control).
void isotp_config_defaults(isotp_config_t *cfg);

isotp_status_t isotp_transact(canlink_t *link, const isotp_config_t *cfg,
                              const uint8_t *request, size_t request_len,
                              isotp_result_t *result);

// Where a tester sends flow control for a response from `rx_id`:
// 0x7E8..0x7EF -> 0x7E0..0x7E7, 0x18DAF1xx -> 0x18DAxxF1.
uint32_t isotp_fc_id_for(uint32_t rx_id, bool ext);

#ifdef __cplusplus
}
#endif

#endif // ISOTP_H
