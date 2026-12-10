// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// Phones decide that a network has a captive portal by fetching a known
// URL (connectivitycheck.gstatic.com, captive.apple.com, ...) and looking
// at the answer. For that request to reach the HTTP server here, every
// host name has to resolve to this device. This is the whole purpose of
// the server: it understands one question per packet and answers A queries
// with the access point's address. Nothing is ever forwarded.

#include "dns_server.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "wifi_ap.h"

static const char *TAG = "dns";

#define DNS_PORT        53
#define DNS_HEADER_LEN  12
#define DNS_MAX_PACKET  512     // classic DNS over UDP limit
#define ANSWER_LEN      16
#define ANSWER_TTL_S    30

#define FLAG_RESPONSE   0x8000
#define FLAG_OPCODE     0x7800
#define FLAG_AUTHORITY  0x0400
#define FLAG_RD         0x0100
#define RCODE_NOTIMP    0x0004
#define TYPE_A          1
#define CLASS_IN        1

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

// Turn the query in `pkt` (length `len`) into a response in place.
// Returns the response length, or 0 to send nothing.
static size_t build_response(uint8_t *pkt, size_t len, size_t capacity)
{
    if (len < DNS_HEADER_LEN) {
        return 0;
    }
    uint16_t flags = get16(pkt + 2);
    if (flags & FLAG_RESPONSE) {
        return 0;
    }
    uint16_t qdcount = get16(pkt + 4);
    uint16_t out_flags = FLAG_RESPONSE | FLAG_AUTHORITY | (flags & FLAG_RD);

    if ((flags & FLAG_OPCODE) != 0 || qdcount != 1) {
        put16(pkt + 2, out_flags | RCODE_NOTIMP);
        put16(pkt + 4, 0);
        put16(pkt + 6, 0);
        put16(pkt + 8, 0);
        put16(pkt + 10, 0);
        return DNS_HEADER_LEN;
    }

    // Walk the labels of the question name. Compression pointers do not
    // occur in questions; treat one as malformed.
    size_t pos = DNS_HEADER_LEN;
    for (;;) {
        if (pos >= len) {
            return 0;
        }
        uint8_t label = pkt[pos];
        if (label == 0) {
            pos++;
            break;
        }
        if (label > 63) {
            return 0;
        }
        pos += 1u + label;
    }
    if (pos + 4 > len) {
        return 0;
    }
    uint16_t qtype = get16(pkt + pos);
    uint16_t qclass = get16(pkt + pos + 2);
    pos += 4;

    // Drop anything after the question (EDNS records and the like).
    put16(pkt + 2, out_flags);
    put16(pkt + 6, 0);
    put16(pkt + 8, 0);
    put16(pkt + 10, 0);

    // Only IPv4 address queries get an answer. Others (AAAA, HTTPS, ...)
    // get an empty "no such record" response, so the client falls back to
    // IPv4 quickly instead of waiting for a timeout.
    if (qtype != TYPE_A || qclass != CLASS_IN || pos + ANSWER_LEN > capacity) {
        return pos;
    }
    uint8_t *a = pkt + pos;
    put16(a, 0xC000 | DNS_HEADER_LEN);    // name: pointer to the question
    put16(a + 2, TYPE_A);
    put16(a + 4, CLASS_IN);
    put16(a + 6, 0);
    put16(a + 8, ANSWER_TTL_S);
    put16(a + 10, 4);
    uint32_t ip = wifi_ap_ip();
    memcpy(a + 12, &ip, 4);
    put16(pkt + 6, 1);
    return pos + ANSWER_LEN;
}

static void dns_task(void *arg)
{
    static uint8_t pkt[DNS_MAX_PACKET];

    for (;;) {
        int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        struct sockaddr_in addr = {
            .sin_family = AF_INET,
            .sin_port = htons(DNS_PORT),
            .sin_addr.s_addr = htonl(INADDR_ANY),
        };
        if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            ESP_LOGE(TAG, "cannot bind UDP port %d, retrying", DNS_PORT);
            if (fd >= 0) {
                close(fd);
            }
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        for (;;) {
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            int n = recvfrom(fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&from, &from_len);
            if (n < 0) {
                break;
            }
            size_t out = build_response(pkt, (size_t)n, sizeof(pkt));
            if (out > 0) {
                sendto(fd, pkt, out, 0, (struct sockaddr *)&from, from_len);
            }
        }
        close(fd);
    }
}

void dns_server_start(void)
{
    xTaskCreate(dns_task, "dns", 3072, NULL, 4, NULL);
}
