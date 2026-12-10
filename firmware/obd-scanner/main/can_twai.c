// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "can_twai.h"

#include "driver/gpio.h"
#include "driver/twai.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "can";

// Large enough to hold a burst of bus traffic while the protocol code is
// busy writing to a slow client (ATMA over BLE).
#define RX_QUEUE_LEN 96

static struct {
    int  tx_gpio;
    int  rx_gpio;
    bool installed;
} s_can = { .tx_gpio = -1, .rx_gpio = -1 };

static uint32_t hal_now(void *ctx)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void hal_delay(void *ctx, uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}

static void hal_close(void *ctx);

static bool hal_open(void *ctx, uint32_t bitrate, bool listen_only)
{
    if (s_can.installed) {
        hal_close(ctx);     // a previous close did not go through; try again
    }
    if (s_can.installed || s_can.tx_gpio < 0) {
        return false;
    }

    twai_general_config_t general = TWAI_GENERAL_CONFIG_DEFAULT(
        s_can.tx_gpio, s_can.rx_gpio,
        listen_only ? TWAI_MODE_LISTEN_ONLY : TWAI_MODE_NORMAL);
    general.rx_queue_len = RX_QUEUE_LEN;
    general.tx_queue_len = 4;
    general.alerts_enabled = TWAI_ALERT_TX_SUCCESS | TWAI_ALERT_TX_FAILED | TWAI_ALERT_BUS_OFF;

    twai_timing_config_t timing;
    if (bitrate == 500000) {
        timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_500KBITS();
    } else if (bitrate == 250000) {
        timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_250KBITS();
    } else {
        return false;
    }
    // Acceptance filtering is done in software; the protocol code needs to
    // see every frame to judge whether the bit rate is right.
    twai_filter_config_t filter = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    esp_err_t err = twai_driver_install(&general, &timing, &filter);
    if (err == ESP_OK) {
        err = twai_start();
        if (err != ESP_OK) {
            twai_driver_uninstall();
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TWAI start failed: %s", esp_err_to_name(err));
        return false;
    }
    s_can.installed = true;
    ESP_LOGD(TAG, "open %u bit/s%s", (unsigned)bitrate, listen_only ? ", listen-only" : "");
    return true;
}

static void hal_close(void *ctx)
{
    if (!s_can.installed) {
        return;
    }
    // twai_stop() aborts a transmission that is still being retried and
    // fails harmlessly if the controller is already bus-off. Uninstalling
    // resets the peripheral, which is what clears the error counters.
    twai_stop();
    esp_err_t err = twai_driver_uninstall();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TWAI uninstall failed: %s", esp_err_to_name(err));
        return;
    }
    s_can.installed = false;
    // Back to a passive, recessive TXD line (see board_init).
    gpio_reset_pin(s_can.tx_gpio);
    gpio_set_pull_mode(s_can.tx_gpio, GPIO_PULLUP_ONLY);
}

static can_tx_result_t hal_send(void *ctx, const can_frame_t *frame, bool single_shot,
                                uint32_t timeout_ms)
{
    if (!s_can.installed || frame->dlc > 8) {
        return CAN_TX_ERROR;
    }
    twai_message_t msg = {
        .identifier = frame->id,
        .data_length_code = frame->dlc,
    };
    msg.extd = frame->ext;
    msg.ss = single_shot;
    for (int i = 0; i < frame->dlc; i++) {
        msg.data[i] = frame->data[i];
    }

    // Discard alerts left over from an earlier frame.
    uint32_t alerts;
    twai_read_alerts(&alerts, 0);

    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    if (twai_transmit(&msg, pdMS_TO_TICKS(timeout_ms)) != ESP_OK) {
        return CAN_TX_ERROR;
    }
    // The frame is queued. Wait for the controller to report its fate. A
    // frame without ACK is retried by the controller for as long as we let
    // it (unless single-shot); the caller ends that by closing.
    for (;;) {
        int64_t left_us = deadline - esp_timer_get_time();
        if (left_us <= 0) {
            return CAN_TX_NO_ACK;
        }
        TickType_t ticks = pdMS_TO_TICKS((left_us + 999) / 1000);
        if (twai_read_alerts(&alerts, ticks) != ESP_OK) {
            continue;
        }
        if (alerts & TWAI_ALERT_TX_SUCCESS) {
            return CAN_TX_OK;
        }
        if (alerts & (TWAI_ALERT_TX_FAILED | TWAI_ALERT_BUS_OFF)) {
            return CAN_TX_NO_ACK;
        }
    }
}

static bool hal_receive(void *ctx, can_frame_t *frame, uint32_t timeout_ms)
{
    if (!s_can.installed) {
        vTaskDelay(pdMS_TO_TICKS(timeout_ms));
        return false;
    }
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    TickType_t ticks = pdMS_TO_TICKS(timeout_ms);
    for (;;) {
        twai_message_t msg;
        if (twai_receive(&msg, ticks) != ESP_OK) {
            return false;
        }
        if (!msg.rtr && msg.data_length_code <= 8) {
            frame->id = msg.identifier;
            frame->ext = msg.extd;
            frame->dlc = msg.data_length_code;
            for (int i = 0; i < frame->dlc; i++) {
                frame->data[i] = msg.data[i];
            }
            return true;
        }
        // Remote frames carry no data and mean nothing to the protocols here.
        int64_t left_us = deadline - esp_timer_get_time();
        ticks = left_us > 0 ? pdMS_TO_TICKS(left_us / 1000) : 0;
    }
}

static void hal_get_stats(void *ctx, can_stats_t *stats)
{
    twai_status_info_t info;
    *stats = (can_stats_t){ 0 };
    if (s_can.installed && twai_get_status_info(&info) == ESP_OK) {
        stats->bus_errors = info.bus_error_count;
        stats->rx_lost = info.rx_missed_count + info.rx_overrun_count;
        stats->bus_off = info.state == TWAI_STATE_BUS_OFF;
    }
}

const can_hal_t *can_twai_hal(void)
{
    static const can_hal_t hal = {
        .open = hal_open,
        .close = hal_close,
        .send = hal_send,
        .receive = hal_receive,
        .get_stats = hal_get_stats,
        .now_ms = hal_now,
        .delay_ms = hal_delay,
    };
    return &hal;
}

void can_twai_set_pins(int tx_gpio, int rx_gpio)
{
    if (!s_can.installed) {
        s_can.tx_gpio = tx_gpio;
        s_can.rx_gpio = rx_gpio;
    }
}
