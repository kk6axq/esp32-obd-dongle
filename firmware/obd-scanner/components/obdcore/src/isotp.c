// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "isotp.h"

#include <string.h>

#define PCI_SF 0x00
#define PCI_FF 0x10
#define PCI_CF 0x20
#define PCI_FC 0x30

// Upper bound for discarding queued frames before a request. On a busy bus
// frames keep arriving, so this cannot be "until empty".
#define ISOTP_MAX_STALE_FRAMES 128

void isotp_config_defaults(isotp_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->send_fc = true;
    cfg->pad = true;
    cfg->pad_byte = 0x00;
    cfg->response_timeout_ms = 200;
    cfg->idle_timeout_ms = 60;
    cfg->cf_timeout_ms = 1000;
}

uint32_t isotp_fc_id_for(uint32_t rx_id, bool ext)
{
    if (ext) {
        // Normal fixed addressing: swap target and source address.
        uint32_t sa = rx_id & 0xFF;
        uint32_t ta = (rx_id >> 8) & 0xFF;
        return (rx_id & 0x1FFF0000u) | (sa << 8) | ta;
    }
    // Legislated OBD: the physical request ID is the response ID minus 8.
    return (rx_id - 8) & 0x7FF;
}

static bool matches(const isotp_config_t *cfg, const can_frame_t *f)
{
    return f->ext == cfg->ext && ((f->id ^ cfg->rx_id) & cfg->rx_mask) == 0;
}

static canlink_status_t send_frame(canlink_t *link, const isotp_config_t *cfg,
                                   uint32_t id, const uint8_t *bytes, uint8_t len)
{
    can_frame_t f = { .id = id, .ext = cfg->ext, .dlc = len };
    memcpy(f.data, bytes, len);
    if (cfg->pad && len < 8) {
        memset(f.data + len, cfg->pad_byte, 8 - len);
        f.dlc = 8;
    }
    return canlink_send(link, &f);
}

static canlink_status_t send_flow_control(canlink_t *link, const isotp_config_t *cfg,
                                          uint32_t responder_id)
{
    // Default: continue to send, no block size limit, no separation time.
    uint8_t data[8] = { PCI_FC, 0x00, 0x00 };
    uint8_t len = 3;
    uint32_t id = isotp_fc_id_for(responder_id, cfg->ext);

    if (cfg->fc_data_len > 0) {
        len = cfg->fc_data_len;
        memcpy(data, cfg->fc_data, len);
    }
    if (cfg->fc_id_set) {
        id = cfg->fc_id;
    }
    return send_frame(link, cfg, id, data, len);
}

// Separation time requested by the receiver, rounded up to whole
// milliseconds (values 0xF1..0xF9 mean 100..900 microseconds).
static uint32_t stmin_to_ms(uint8_t stmin)
{
    if (stmin <= 0x7F) {
        return stmin;
    }
    if (stmin >= 0xF1 && stmin <= 0xF9) {
        return 1;
    }
    return 127;  // reserved values: use the longest valid time
}

static isotp_status_t send_request(canlink_t *link, const isotp_config_t *cfg,
                                   const uint8_t *req, size_t len)
{
    uint8_t buf[8];

    if (cfg->raw) {
        if (len > 8) {
            return ISOTP_ERR_TOO_LONG;
        }
        return send_frame(link, cfg, cfg->tx_id, req, (uint8_t)len) == CANLINK_OK
                   ? ISOTP_OK : ISOTP_ERR_TX;
    }
    if (len == 0 || len > ISOTP_MAX_REQUEST) {
        return ISOTP_ERR_TOO_LONG;
    }
    if (len <= 7) {
        buf[0] = PCI_SF | (uint8_t)len;
        memcpy(buf + 1, req, len);
        return send_frame(link, cfg, cfg->tx_id, buf, (uint8_t)(len + 1)) == CANLINK_OK
                   ? ISOTP_OK : ISOTP_ERR_TX;
    }

    // Segmented request: first frame, then consecutive frames paced by the
    // receiver's flow control.
    buf[0] = PCI_FF | (uint8_t)(len >> 8);
    buf[1] = (uint8_t)len;
    memcpy(buf + 2, req, 6);
    if (send_frame(link, cfg, cfg->tx_id, buf, 8) != CANLINK_OK) {
        return ISOTP_ERR_TX;
    }

    size_t sent = 6;
    uint8_t sn = 1;
    unsigned block_left = 0;   // frames allowed before the next FC; 0 = need FC
    bool unlimited = false;
    uint32_t st_ms = 0;
    unsigned waits = 0;

    while (sent < len) {
        if (!unlimited && block_left == 0) {
            uint32_t t0 = canlink_now(link);
            bool got_fc = false;
            while (!got_fc) {
                uint32_t elapsed = canlink_now(link) - t0;
                if (elapsed >= ISOTP_FC_WAIT_MS) {
                    break;
                }
                can_frame_t f;
                if (!canlink_receive(link, &f, ISOTP_FC_WAIT_MS - elapsed)) {
                    continue;
                }
                if (!matches(cfg, &f) || f.dlc < 3 || (f.data[0] & 0xF0) != PCI_FC) {
                    continue;
                }
                if (cfg->on_frame) {
                    isotp_frame_info_t info = { .kind = ISOTP_FRAME_FLOW,
                                                .payload = f.data + 1,
                                                .payload_len = (uint8_t)(f.dlc - 1) };
                    cfg->on_frame(cfg->cb_ctx, &f, &info);
                }
                uint8_t fs = f.data[0] & 0x0F;
                if (fs == 1) {              // wait: the receiver is not ready yet
                    if (++waits > 10) {
                        return ISOTP_ERR_FC;
                    }
                    t0 = canlink_now(link);
                    continue;
                }
                if (fs != 0) {              // overflow or reserved
                    return ISOTP_ERR_FC;
                }
                unlimited = (f.data[1] == 0);
                block_left = f.data[1];
                st_ms = stmin_to_ms(f.data[2]);
                got_fc = true;
            }
            if (!got_fc) {
                return ISOTP_ERR_FC;
            }
        } else if (st_ms > 0) {
            canlink_delay(link, st_ms);
        }

        size_t n = len - sent;
        if (n > 7) {
            n = 7;
        }
        buf[0] = PCI_CF | sn;
        memcpy(buf + 1, req + sent, n);
        if (send_frame(link, cfg, cfg->tx_id, buf, (uint8_t)(n + 1)) != CANLINK_OK) {
            return ISOTP_ERR_TX;
        }
        sent += n;
        sn = (sn + 1) & 0x0F;
        if (!unlimited) {
            block_left--;
        }
    }
    return ISOTP_OK;
}

static isotp_message_t *new_message(isotp_result_t *r, uint32_t id, uint16_t length)
{
    if (r->count >= ISOTP_MAX_RESPONSES) {
        return NULL;
    }
    isotp_message_t *m = &r->msg[r->count++];
    m->id = id;
    m->length = length;
    m->stored = 0;
    m->received = 0;
    m->next_sn = 1;
    m->complete = false;
    return m;
}

static isotp_message_t *open_message(isotp_result_t *r, uint32_t id)
{
    for (unsigned i = 0; i < r->count; i++) {
        isotp_message_t *m = &r->msg[i];
        if (m->id == id && !m->complete && m->length != 0) {
            return m;
        }
    }
    return NULL;
}

static void append(isotp_message_t *m, const uint8_t *data, uint16_t n)
{
    if (n > m->length - m->received) {
        n = m->length - m->received;
    }
    uint16_t room = ISOTP_MAX_PAYLOAD - m->stored;
    uint16_t keep = n < room ? n : room;
    memcpy(m->data + m->stored, data, keep);
    m->stored += keep;
    m->received += n;
    if (m->received >= m->length) {
        m->complete = true;
    }
}

// Abandon a message that can no longer complete (sequence error). Setting
// the length to zero takes it out of open_message() without disturbing the
// slots of other responders.
static void drop(isotp_message_t *m)
{
    m->length = 0;
    m->stored = 0;
    m->complete = false;
}

static void tally(const isotp_result_t *r, unsigned *open, unsigned *done)
{
    *open = 0;
    *done = 0;
    for (unsigned i = 0; i < r->count; i++) {
        if (r->msg[i].complete) {
            (*done)++;
        } else if (r->msg[i].length != 0) {
            (*open)++;
        }
    }
}

// Remove `id` from a list of IDs; returns whether it was there.
static bool forget(uint32_t *ids, unsigned *count, uint32_t id)
{
    for (unsigned i = 0; i < *count; i++) {
        if (ids[i] == id) {
            ids[i] = ids[--(*count)];
            return true;
        }
    }
    return false;
}

isotp_status_t isotp_transact(canlink_t *link, const isotp_config_t *cfg,
                              const uint8_t *request, size_t request_len,
                              isotp_result_t *result)
{
    result->count = 0;
    result->frames = 0;
    result->first_frame_ms = 0;
    result->last_frame_ms = 0;

    // Frames still queued from before this request (late answers to an
    // earlier one, in particular) must not be taken for answers to it.
    can_frame_t stale;
    for (unsigned i = 0; i < ISOTP_MAX_STALE_FRAMES && canlink_receive(link, &stale, 0); i++) {
    }

    isotp_status_t st = send_request(link, cfg, request, request_len);
    if (st != ISOTP_OK || cfg->no_response) {
        return st;
    }

    const uint32_t start = canlink_now(link);
    uint32_t deadline = cfg->response_timeout_ms;   // relative to start

    // Nodes that announced "response pending" and have not answered yet.
    // While there are any, answers from other nodes must not shorten the wait.
    uint32_t waiting_for[ISOTP_MAX_RESPONSES];
    unsigned waiting = 0;
    uint32_t waiting_deadline = 0;

    // Raw mode: payload bytes still expected after the last first frame.
    // While a multi-frame message is in progress the gap between frames is
    // bounded by cf_timeout_ms, not by the (possibly much shorter) idle wait.
    uint32_t raw_remaining = 0;

    for (;;) {
        uint32_t elapsed = canlink_now(link) - start;
        if (elapsed >= deadline || elapsed >= ISOTP_MAX_TRANSACTION_MS) {
            break;
        }
        if (cfg->should_abort && cfg->should_abort(cfg->cb_ctx)) {
            return ISOTP_ABORTED;
        }

        // Wake up regularly so an abort request is noticed while waiting.
        uint32_t wait = deadline - elapsed;
        if (cfg->should_abort && wait > 20) {
            wait = 20;
        }
        can_frame_t f;
        if (!canlink_receive(link, &f, wait) || !matches(cfg, &f)) {
            continue;
        }
        elapsed = canlink_now(link) - start;
        if (result->frames++ == 0) {
            result->first_frame_ms = elapsed;
        }
        result->last_frame_ms = elapsed;

        isotp_frame_info_t info = { .kind = ISOTP_FRAME_RAW,
                                    .payload = f.data, .payload_len = f.dlc };
        if (cfg->raw) {
            if (cfg->on_frame) {
                cfg->on_frame(cfg->cb_ctx, &f, &info);
            }
            // Flow control stays automatic in raw mode (it is a separate
            // setting), otherwise a multi-frame sender would stall.
            if (cfg->send_fc && f.dlc == 8 && (f.data[0] & 0xF0) == PCI_FF) {
                if (send_flow_control(link, cfg, f.id) != CANLINK_OK) {
                    return ISOTP_ERR_TX;
                }
            }
            if (cfg->max_responses && result->frames >= cfg->max_responses) {
                break;
            }
            uint8_t raw_pci = f.dlc > 0 ? (f.data[0] & 0xF0) : 0xFF;
            if (raw_pci == PCI_FF && f.dlc == 8) {
                uint16_t n = (uint16_t)(((f.data[0] & 0x0F) << 8) | f.data[1]);
                raw_remaining = n > 7 ? n - 6u : 0;
            } else if (raw_pci == PCI_CF && raw_remaining > 0) {
                raw_remaining = raw_remaining > 7 ? raw_remaining - 7u : 0;
            }
            deadline = elapsed + (raw_remaining > 0 ? cfg->cf_timeout_ms
                                                    : cfg->idle_timeout_ms);
            continue;
        }

        uint8_t pci = f.dlc > 0 ? (f.data[0] & 0xF0) : 0xFF;
        bool pending = false;

        if (pci == PCI_SF) {
            uint8_t n = f.data[0] & 0x0F;
            if (n >= 1 && n <= 7 && n < f.dlc) {
                info.kind = ISOTP_FRAME_SINGLE;
                info.payload = f.data + 1;
                info.payload_len = n;
                info.total_len = n;
                pending = cfg->handle_pending && n == 3 &&
                          f.data[1] == 0x7F && f.data[3] == 0x78;
                if (pending) {
                    forget(waiting_for, &waiting, f.id);
                    if (waiting < ISOTP_MAX_RESPONSES) {
                        waiting_for[waiting++] = f.id;
                    }
                    waiting_deadline = elapsed + ISOTP_PENDING_WAIT_MS;
                } else {
                    forget(waiting_for, &waiting, f.id);
                    isotp_message_t *m = new_message(result, f.id, n);
                    if (m) {
                        append(m, f.data + 1, n);
                    }
                }
            }
        } else if (pci == PCI_FF) {
            uint16_t n = (uint16_t)(((f.data[0] & 0x0F) << 8) | f.data[1]);
            if (f.dlc == 8 && n > 7) {
                info.kind = ISOTP_FRAME_FIRST;
                info.payload = f.data + 2;
                info.payload_len = 6;
                info.total_len = n;
                // A new first frame from a node that had a message open
                // replaces the unfinished one.
                isotp_message_t *old = open_message(result, f.id);
                if (old) {
                    drop(old);
                }
                forget(waiting_for, &waiting, f.id);
                isotp_message_t *m = new_message(result, f.id, n);
                if (m) {
                    append(m, f.data + 2, 6);
                }
            }
        } else if (pci == PCI_CF) {
            isotp_message_t *m = open_message(result, f.id);
            if (f.dlc >= 2) {
                info.kind = ISOTP_FRAME_CONSECUTIVE;
                info.payload = f.data + 1;
                info.payload_len = (uint8_t)(f.dlc - 1);
                info.sequence = f.data[0] & 0x0F;
                if (m) {
                    if (info.sequence == m->next_sn) {
                        m->next_sn = (m->next_sn + 1) & 0x0F;
                        append(m, f.data + 1, info.payload_len);
                    } else {
                        drop(m);
                    }
                }
            }
        } else if (pci == PCI_FC) {
            info.kind = ISOTP_FRAME_FLOW;
            info.payload = f.data + 1;
            info.payload_len = (uint8_t)(f.dlc - 1);
        }

        if (cfg->on_frame) {
            cfg->on_frame(cfg->cb_ctx, &f, &info);
        }
        if (info.kind == ISOTP_FRAME_FIRST && cfg->send_fc) {
            if (send_flow_control(link, cfg, f.id) != CANLINK_OK) {
                return ISOTP_ERR_TX;
            }
        }

        unsigned open, done;
        tally(result, &open, &done);
        elapsed = canlink_now(link) - start;
        if (open > 0) {
            deadline = elapsed + cfg->cf_timeout_ms;
        } else if (done > 0) {
            if (cfg->max_responses && done >= cfg->max_responses) {
                break;
            }
            deadline = elapsed + cfg->idle_timeout_ms;
        }
        if (waiting > 0 && deadline < waiting_deadline) {
            deadline = waiting_deadline;
        }
    }
    return ISOTP_OK;
}
