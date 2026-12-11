// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "sim_bus.h"

#include <assert.h>
#include <ctype.h>
#include <string.h>

size_t sim_hex(const char *hex, uint8_t *out, size_t max)
{
    size_t n = 0;
    int hi = -1;
    for (; *hex; hex++) {
        if (!isxdigit((unsigned char)*hex)) {
            continue;
        }
        int v = isdigit((unsigned char)*hex) ? *hex - '0'
                                              : toupper((unsigned char)*hex) - 'A' + 10;
        if (hi < 0) {
            hi = v;
        } else {
            assert(n < max);
            out[n++] = (uint8_t)((hi << 4) | v);
            hi = -1;
        }
    }
    return n;
}

static void enqueue(sim_bus_t *bus, uint32_t t, const can_frame_t *f)
{
    assert(bus->queue_len < SIM_QUEUE_LEN);
    size_t i = bus->queue_len;
    while (i > 0 && bus->queue[i - 1].t > t) {
        bus->queue[i] = bus->queue[i - 1];
        i--;
    }
    bus->queue[i].t = t;
    bus->queue[i].frame = *f;
    bus->queue_len++;
}

static void ecu_send(sim_bus_t *bus, sim_ecu_t *ecu, uint32_t t, const uint8_t *data, size_t n)
{
    can_frame_t f = { .id = ecu->resp_id, .ext = bus->ext, .dlc = 8 };
    memset(f.data, ecu->pad, 8);
    memcpy(f.data, data, n);
    enqueue(bus, t, &f);
}

static void ecu_start_reply(sim_bus_t *bus, sim_ecu_t *ecu, const sim_reply_t *r, uint32_t t)
{
    uint8_t d[8];
    if (r->resp_len <= 7) {
        d[0] = (uint8_t)r->resp_len;
        memcpy(d + 1, r->resp, r->resp_len);
        ecu_send(bus, ecu, t, d, r->resp_len + 1);
        return;
    }
    d[0] = (uint8_t)(0x10 | (r->resp_len >> 8));
    d[1] = (uint8_t)r->resp_len;
    memcpy(d + 2, r->resp, 6);
    ecu_send(bus, ecu, t, d, 8);
    ecu->tx = r;
    ecu->tx_pos = 6;
    ecu->tx_sn = 1;
}

static void ecu_request(sim_bus_t *bus, sim_ecu_t *ecu, const uint8_t *req, size_t len)
{
    memcpy(ecu->last_request, req, len);
    ecu->last_request_len = len;
    for (size_t i = 0; i < ecu->reply_count; i++) {
        const sim_reply_t *r = &ecu->replies[i];
        if (r->req_len != len || memcmp(r->req, req, len) != 0) {
            continue;
        }
        uint32_t t = bus->now + ecu->delay_ms;
        for (unsigned k = 0; k < ecu->pending; k++) {
            uint8_t d[4] = { 0x03, 0x7F, req[0], 0x78 };
            ecu_send(bus, ecu, t, d, 4);
            t += 400;
        }
        ecu_start_reply(bus, ecu, r, t);
        return;
    }
    // No scripted answer: stay silent, as an ECU does for an unsupported
    // functionally addressed request.
}

static void ecu_frame(sim_bus_t *bus, sim_ecu_t *ecu, const can_frame_t *f, bool functional)
{
    if (f->dlc < 1) {
        return;
    }
    uint8_t pci = f->data[0] & 0xF0;
    if (pci == 0x00) {
        uint8_t n = f->data[0] & 0x0F;
        if (n >= 1 && n < f->dlc) {
            ecu_request(bus, ecu, f->data + 1, n);
        }
    } else if (pci == 0x10 && !functional && f->dlc == 8) {
        ecu->rx_len = (size_t)(((f->data[0] & 0x0F) << 8) | f->data[1]);
        assert(ecu->rx_len <= sizeof(ecu->rx));
        memcpy(ecu->rx, f->data + 2, 6);
        ecu->rx_pos = 6;
        uint8_t fc[3] = { 0x30, 0x00, 0x00 };
        ecu_send(bus, ecu, bus->now + 1, fc, 3);
    } else if (pci == 0x20 && ecu->rx_pos > 0 && ecu->rx_pos < ecu->rx_len) {
        size_t n = ecu->rx_len - ecu->rx_pos;
        if (n > 7) n = 7;
        memcpy(ecu->rx + ecu->rx_pos, f->data + 1, n);
        ecu->rx_pos += n;
        if (ecu->rx_pos >= ecu->rx_len) {
            ecu->rx_pos = 0;
            ecu_request(bus, ecu, ecu->rx, ecu->rx_len);
        }
    } else if (pci == 0x30) {
        ecu->fc_count++;
        ecu->last_fc = *f;
        if (ecu->tx == NULL || ecu->ignore_fc) {
            return;
        }
        uint32_t t = bus->now + 1;
        while (ecu->tx_pos < ecu->tx->resp_len) {
            uint8_t d[8];
            size_t n = ecu->tx->resp_len - ecu->tx_pos;
            if (n > 7) n = 7;
            uint8_t sn = ecu->tx_sn;
            if (ecu->skip_sn && sn == 2) {
                sn = 3;
            }
            d[0] = (uint8_t)(0x20 | sn);
            memcpy(d + 1, ecu->tx->resp + ecu->tx_pos, n);
            ecu_send(bus, ecu, t, d, n + 1);
            t += ecu->cf_gap_ms;
            ecu->tx_pos += n;
            ecu->tx_sn = (ecu->tx_sn + 1) & 0x0F;
        }
        ecu->tx = NULL;
    }
}

static bool anyone_listening(const sim_bus_t *bus)
{
    return bus->ecu_count > 0 || bus->other_nodes;
}

// --- HAL --------------------------------------------------------------------

static bool hal_open(void *ctx, uint32_t bitrate, bool listen_only)
{
    sim_bus_t *bus = ctx;
    assert(!bus->open);
    bus->open = true;
    bus->listen = listen_only;
    bus->ctrl_bitrate = bitrate;
    memset(&bus->stats, 0, sizeof(bus->stats));
    // Frames that went by while the controller was off are gone.
    size_t keep = 0;
    for (size_t i = 0; i < bus->queue_len; i++) {
        if (bus->queue[i].t >= bus->now) {
            bus->queue[keep++] = bus->queue[i];
        }
    }
    bus->queue_len = keep;
    if (bus->next_traffic < bus->now) {
        bus->next_traffic = bus->now;
    }
    return true;
}

static void hal_close(void *ctx)
{
    sim_bus_t *bus = ctx;
    bus->open = false;
}

static can_tx_result_t hal_send(void *ctx, const can_frame_t *f, bool single_shot,
                                uint32_t timeout_ms)
{
    sim_bus_t *bus = ctx;
    if (!bus->open) {
        return CAN_TX_ERROR;
    }
    if (bus->listen) {
        bus->tx_in_listen_mode++;
        return CAN_TX_ERROR;
    }
    if (bus->log_len < SIM_LOG_LEN) {
        bus->log[bus->log_len++] = *f;
    }
    bool wrong_rate = bus->ctrl_bitrate != bus->bitrate;
    if (wrong_rate || !anyone_listening(bus)) {
        bus->tx_unacked++;
        if (wrong_rate && anyone_listening(bus)) {
            bus->tx_wrong_rate++;
        }
        if (!single_shot) {
            bus->tx_retransmitting++;
            bus->now += timeout_ms;
        } else {
            bus->now += 1;
        }
        return CAN_TX_NO_ACK;
    }
    bus->tx_acked++;
    for (size_t i = 0; i < bus->ecu_count; i++) {
        sim_ecu_t *ecu = &bus->ecu[i];
        if (f->ext != bus->ext) {
            continue;
        }
        uint32_t func = bus->ext ? 0x18DB33F1u : 0x7DFu;
        if (f->id == func) {
            ecu_frame(bus, ecu, f, true);
        } else if (f->id == ecu->phys_id) {
            ecu_frame(bus, ecu, f, false);
        }
    }
    return CAN_TX_OK;
}

static bool hal_receive(void *ctx, can_frame_t *f, uint32_t timeout_ms)
{
    sim_bus_t *bus = ctx;
    if (!bus->open) {
        bus->now += timeout_ms;
        return false;
    }
    uint32_t until = bus->now + timeout_ms;
    if (bus->traffic_period_ms) {
        while (bus->next_traffic <= until) {
            can_frame_t bg = { .id = 0x245, .ext = false, .dlc = 8,
                               .data = { 1, 2, 3, 4, 5, 6, 7, 8 } };
            enqueue(bus, bus->next_traffic, &bg);
            bus->next_traffic += bus->traffic_period_ms;
        }
    }
    if (bus->ctrl_bitrate != bus->bitrate) {
        // Whatever is on the bus in this window arrives as errors.
        size_t n = 0;
        while (n < bus->queue_len && bus->queue[n].t <= until) {
            n++;
        }
        bus->stats.bus_errors += (uint32_t)n;
        memmove(bus->queue, bus->queue + n, (bus->queue_len - n) * sizeof(bus->queue[0]));
        bus->queue_len -= n;
        bus->now = until;
        return false;
    }
    if (bus->queue_len > 0 && bus->queue[0].t <= until) {
        if (bus->queue[0].t > bus->now) {
            bus->now = bus->queue[0].t;
        }
        *f = bus->queue[0].frame;
        bus->queue_len--;
        memmove(bus->queue, bus->queue + 1, bus->queue_len * sizeof(bus->queue[0]));
        return true;
    }
    bus->now = until;
    return false;
}

static void hal_get_stats(void *ctx, can_stats_t *st)
{
    *st = ((sim_bus_t *)ctx)->stats;
}

static uint32_t hal_now(void *ctx)
{
    return ((sim_bus_t *)ctx)->now;
}

static void hal_delay(void *ctx, uint32_t ms)
{
    ((sim_bus_t *)ctx)->now += ms;
}

void sim_init(sim_bus_t *bus, uint32_t bitrate, bool ext)
{
    memset(bus, 0, sizeof(*bus));
    bus->bitrate = bitrate;
    bus->ext = ext;
    bus->now = 1000;
    bus->hal = (can_hal_t){
        .ctx = bus,
        .open = hal_open,
        .close = hal_close,
        .send = hal_send,
        .receive = hal_receive,
        .get_stats = hal_get_stats,
        .now_ms = hal_now,
        .delay_ms = hal_delay,
    };
}

sim_ecu_t *sim_add_ecu(sim_bus_t *bus, uint32_t phys_id, uint32_t resp_id)
{
    assert(bus->ecu_count < SIM_MAX_ECUS);
    sim_ecu_t *ecu = &bus->ecu[bus->ecu_count++];
    ecu->phys_id = phys_id;
    ecu->resp_id = resp_id;
    ecu->delay_ms = 8;
    ecu->cf_gap_ms = 1;
    ecu->pad = 0xAA;
    return ecu;
}

void sim_reply(sim_ecu_t *ecu, const char *req_hex, const char *resp_hex)
{
    assert(ecu->reply_count < SIM_MAX_REPLIES);
    sim_reply_t *r = &ecu->replies[ecu->reply_count++];
    r->req_len = sim_hex(req_hex, r->req, sizeof(r->req));
    r->resp_len = sim_hex(resp_hex, r->resp, sizeof(r->resp));
}

void sim_inject(sim_bus_t *bus, uint32_t t, uint32_t id, bool ext, const char *data_hex)
{
    can_frame_t f = { .id = id, .ext = ext };
    f.dlc = (uint8_t)sim_hex(data_hex, f.data, 8);
    enqueue(bus, t, &f);
}
