// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "tcp_serial.h"

#include "config.h"

#if OBD_TCP_ENABLE

#include <errno.h>
#include <string.h>

#include "bus.h"
#include "elm327.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#define ELM_TASK_STACK 6144

static const char *TAG = "tcp";

// A client that stops reading must not stall the interpreter (and with it
// the CAN bus) for longer than this.
#define SEND_TIMEOUT_S 2

static elm_t s_elm;
static int s_client = -1;
static volatile bool s_connected;
static bool s_client_failed;

static void elm_write(void *ctx, const char *data, size_t len)
{
    while (len > 0 && !s_client_failed) {
        int n = send(s_client, data, len, 0);
        if (n <= 0) {
            s_client_failed = true;
            return;
        }
        data += n;
        len -= (size_t)n;
    }
}

static int elm_poll_input(void *ctx)
{
    if (s_client_failed) {
        return ELM_INPUT_CLOSED;
    }
    uint8_t byte;
    int n = recv(s_client, &byte, 1, MSG_DONTWAIT);
    if (n == 1) {
        return byte;
    }
    if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
        s_client_failed = true;
        return ELM_INPUT_CLOSED;
    }
    return ELM_INPUT_NONE;
}

static bool elm_bus_acquire(void *ctx)
{
    return bus_acquire(BUS_USER_TCP);
}

static void elm_bus_release(void *ctx)
{
    bus_release(BUS_USER_TCP);
}

static int listen_socket(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        return -1;
    }
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(OBD_TCP_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 1) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

// Prepare a freshly accepted connection and start a clean ELM327 session.
static void adopt_client(int fd)
{
    s_client = fd;
    s_client_failed = false;
    elm_reset(&s_elm);

    struct timeval tv = { .tv_sec = SEND_TIMEOUT_S };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int yes = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
}

static void serve(int listener)
{
    uint8_t buf[128];

    while (!s_client_failed) {
        // Watch the listener too: a new connection replaces the current
        // one. Apps that crashed or lost Wi-Fi leave half-open connections
        // behind, and waiting for those to time out would lock everyone out.
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(s_client, &fds);
        FD_SET(listener, &fds);
        int maxfd = s_client > listener ? s_client : listener;
        if (select(maxfd + 1, &fds, NULL, NULL, NULL) < 0) {
            break;
        }
        if (FD_ISSET(listener, &fds)) {
            int next = accept(listener, NULL, NULL);
            if (next >= 0) {
                ESP_LOGI(TAG, "new client replaces the current one");
                close(s_client);
                adopt_client(next);
                continue;
            }
        }
        if (FD_ISSET(s_client, &fds)) {
            int n = recv(s_client, buf, sizeof(buf), 0);
            if (n <= 0) {
                break;
            }
            elm_feed(&s_elm, buf, (size_t)n);
        }
    }
}

static void tcp_task(void *arg)
{
    int listener = -1;
    while (listener < 0) {
        listener = listen_socket();
        if (listener < 0) {
            ESP_LOGE(TAG, "cannot listen on port %d, retrying", OBD_TCP_PORT);
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }
    ESP_LOGI(TAG, "ELM327 on TCP port %d", OBD_TCP_PORT);

    for (;;) {
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        ESP_LOGI(TAG, "client connected");
        adopt_client(fd);
        s_connected = true;
        serve(listener);
        s_connected = false;
        close(s_client);
        s_client = -1;
        bus_client_gone(BUS_USER_TCP);
        ESP_LOGI(TAG, "client disconnected");
    }
}

void tcp_serial_start(void)
{
    static const elm_io_t io = {
        .write = elm_write,
        .poll_input = elm_poll_input,
        .bus_acquire = elm_bus_acquire,
        .bus_release = elm_bus_release,
        .voltage = OBD_ELM_VOLTAGE,
    };
    elm_init(&s_elm, bus_link(), &io);
    xTaskCreate(tcp_task, "elm_tcp", ELM_TASK_STACK, NULL, 5, NULL);
}

bool tcp_serial_connected(void)
{
    return s_connected;
}

#else // !OBD_TCP_ENABLE

void tcp_serial_start(void) {}
bool tcp_serial_connected(void) { return false; }

#endif
