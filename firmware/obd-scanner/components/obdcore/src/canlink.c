// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "canlink.h"

#include <string.h>

void canlink_init(canlink_t *link, const can_hal_t *hal)
{
    memset(link, 0, sizeof(*link));
    link->hal = hal;
}

void canlink_close(canlink_t *link)
{
    if (link->bitrate != 0) {
        link->hal->close(link->hal->ctx);
    }
    link->bitrate = 0;
    link->listen_only = false;
    link->verified = false;
}

static bool start(canlink_t *link, uint32_t bitrate, bool listen_only)
{
    if (!link->hal->open(link->hal->ctx, bitrate, listen_only)) {
        link->bitrate = 0;
        link->verified = false;
        return false;
    }
    link->bitrate = bitrate;
    link->listen_only = listen_only;
    return true;
}

// Listen-before-talk.
//
// A frame sent at the wrong bit rate looks like garbage to every other node
// on the bus. They answer with error frames, and a tool that keeps
// retransmitting can push a running vehicle network into error states. So
// before the first transmission at a given bit rate the controller is put
// in listen-only mode (it drives nothing, not even ACK bits) for a short
// window, and the outcome decides what happens next:
//
//   valid frames seen      The bit rate is right and the bus is alive.
//                          Normal transmission is allowed.
//   only bus errors seen   There is traffic, but not at this bit rate.
//                          Refuse to transmit (CANLINK_ERR_BITRATE).
//   nothing at all         Either the bus is idle (common on the diagnostic
//                          connector behind a gateway, which stays silent
//                          until a tester speaks) or it runs at this rate
//                          but nobody is talking. This cannot be told apart
//                          without sending, so sending is allowed, but only
//                          in single-shot mode: the controller makes one
//                          attempt and does not retransmit. If the rate was
//                          wrong the bus sees a single bad frame, which CAN
//                          error handling absorbs without consequence.
//
// `verified` records that the rate is known good. canlink_send() switches
// from single-shot to normal retransmission once it is set.
canlink_status_t canlink_open(canlink_t *link, uint32_t bitrate)
{
    if (link->bitrate == bitrate && !link->listen_only) {
        return CANLINK_OK;
    }

    // Coming from monitoring at the same, already confirmed rate: only the
    // controller mode needs to change.
    bool known_good = (link->bitrate == bitrate) && link->verified;
    canlink_close(link);

    if (!known_good) {
        if (!start(link, bitrate, true)) {
            return CANLINK_ERR_HW;
        }
        uint32_t t0 = canlink_now(link);
        unsigned valid = 0;
        // Two valid frames are proof enough; otherwise use the whole window.
        while (valid < 2) {
            uint32_t elapsed = canlink_now(link) - t0;
            if (elapsed >= CANLINK_SNIFF_MS) {
                break;
            }
            can_frame_t f;
            if (link->hal->receive(link->hal->ctx, &f, CANLINK_SNIFF_MS - elapsed)) {
                valid++;
            }
        }
        can_stats_t st = {0};
        link->hal->get_stats(link->hal->ctx, &st);
        canlink_close(link);
        if (valid == 0 && st.bus_errors > 0) {
            return CANLINK_ERR_BITRATE;
        }
        known_good = valid > 0;
    }

    if (!start(link, bitrate, false)) {
        return CANLINK_ERR_HW;
    }
    link->verified = known_good;
    return CANLINK_OK;
}

canlink_status_t canlink_open_listen(canlink_t *link, uint32_t bitrate)
{
    if (link->bitrate == bitrate && link->listen_only) {
        return CANLINK_OK;
    }
    bool known_good = (link->bitrate == bitrate) && link->verified;
    canlink_close(link);
    if (!start(link, bitrate, true)) {
        return CANLINK_ERR_HW;
    }
    link->verified = known_good;
    return CANLINK_OK;
}

canlink_status_t canlink_send(canlink_t *link, const can_frame_t *frame)
{
    if (link->bitrate == 0 || link->listen_only) {
        return CANLINK_ERR_CLOSED;
    }
    can_tx_result_t r = link->hal->send(link->hal->ctx, frame, !link->verified,
                                        CANLINK_TX_TIMEOUT_MS);
    if (r == CAN_TX_OK) {
        link->verified = true;
        link->tx_frames++;
        return CANLINK_OK;
    }
    // The frame was not acknowledged, or the controller gave up. Closing
    // aborts any retransmission still in progress and clears the error
    // counters (including bus-off). The next canlink_open() starts over
    // with the listen window, because a bus that stopped answering may
    // have changed state (ignition off, different vehicle).
    canlink_close(link);
    return CANLINK_ERR_NO_ACK;
}

bool canlink_receive(canlink_t *link, can_frame_t *frame, uint32_t timeout_ms)
{
    if (link->bitrate == 0) {
        return false;
    }
    if (!link->hal->receive(link->hal->ctx, frame, timeout_ms)) {
        return false;
    }
    link->verified = true;
    link->rx_frames++;
    return true;
}

uint32_t canlink_now(const canlink_t *link)
{
    return link->hal->now_ms(link->hal->ctx);
}

void canlink_delay(const canlink_t *link, uint32_t ms)
{
    link->hal->delay_ms(link->hal->ctx, ms);
}

uint32_t canlink_rx_lost(const canlink_t *link)
{
    if (link->bitrate == 0) {
        return 0;
    }
    can_stats_t st = {0};
    link->hal->get_stats(link->hal->ctx, &st);
    return st.rx_lost;
}
