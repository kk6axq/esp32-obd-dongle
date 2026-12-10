// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "bus.h"

#include "board.h"
#include "can_twai.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "settings.h"

static const char *TAG = "bus";

// An ELM327 client keeps its claim on the bus this long after its last
// command. Apps poll several times a second, so a gap this long means the
// app is idle or gone.
#define CLIENT_HOLD_MS    3000
// How long to wait for another party to finish its current operation.
#define ACQUIRE_WAIT_MS   2500
// With nobody using the bus, stop the controller entirely. A dongle that
// is merely plugged in then neither acknowledges frames nor can it produce
// error frames; it is electrically a listener that is not even listening.
#define IDLE_CLOSE_MS     5000

static SemaphoreHandle_t s_mutex;
static canlink_t s_link;
static uint8_t s_selection;
static volatile uint32_t s_last_use_ms[BUS_USER_COUNT];
static volatile bool s_claimed[BUS_USER_COUNT];
static volatile uint32_t s_last_release_ms;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void apply_selection(void)
{
    if (s_selection == 1) {
        can_twai_set_pins(PIN_CAN_ALT_TX, PIN_CAN_ALT_RX);
    } else {
        can_twai_set_pins(PIN_CAN_OBD_TX, PIN_CAN_OBD_RX);
    }
}

void bus_init(void)
{
    s_mutex = xSemaphoreCreateMutex();
    s_selection = settings_get_bus();
    apply_selection();
    canlink_init(&s_link, can_twai_hal());
    ESP_LOGI(TAG, "using OBD pins %s", s_selection == 1 ? "13/12" : "6/14");
}

canlink_t *bus_link(void)
{
    return &s_link;
}

bus_user_t bus_active_client(void)
{
    static const bus_user_t clients[] = { BUS_USER_BLE, BUS_USER_TCP };
    for (size_t i = 0; i < sizeof(clients) / sizeof(clients[0]); i++) {
        bus_user_t who = clients[i];
        if (s_claimed[who] && now_ms() - s_last_use_ms[who] < CLIENT_HOLD_MS) {
            return who;
        }
    }
    return BUS_USER_NONE;
}

bool bus_acquire(bus_user_t who)
{
    if (who == BUS_USER_WEB && bus_active_client() != BUS_USER_NONE) {
        return false;
    }
    if (who != BUS_USER_WEB) {
        // Claim before waiting, so the web scanner backs off right away.
        s_last_use_ms[who] = now_ms();
        s_claimed[who] = true;
    }
    return xSemaphoreTake(s_mutex, pdMS_TO_TICKS(ACQUIRE_WAIT_MS)) == pdTRUE;
}

void bus_release(bus_user_t who)
{
    uint32_t t = now_ms();
    if (who != BUS_USER_WEB) {
        s_last_use_ms[who] = t;
    }
    s_last_release_ms = t;
    xSemaphoreGive(s_mutex);
}

void bus_client_gone(bus_user_t who)
{
    s_claimed[who] = false;
}

uint8_t bus_selection(void)
{
    return s_selection;
}

bool bus_select(uint8_t selection)
{
    if (selection > 1) {
        return false;
    }
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(ACQUIRE_WAIT_MS)) != pdTRUE) {
        return false;
    }
    if (selection != s_selection) {
        canlink_close(&s_link);
        s_selection = selection;
        apply_selection();
        settings_set_bus(selection);
        ESP_LOGI(TAG, "switched to OBD pins %s", selection == 1 ? "13/12" : "6/14");
    }
    xSemaphoreGive(s_mutex);
    return true;
}

void bus_housekeeping(void)
{
    if (s_link.bitrate == 0 || now_ms() - s_last_release_ms < IDLE_CLOSE_MS) {
        return;
    }
    // Not waiting here: if someone holds the bus, it is not idle.
    if (xSemaphoreTake(s_mutex, 0) == pdTRUE) {
        if (now_ms() - s_last_release_ms >= IDLE_CLOSE_MS) {
            canlink_close(&s_link);
            ESP_LOGI(TAG, "idle, controller stopped");
        }
        xSemaphoreGive(s_mutex);
    }
}

uint32_t bus_frame_count(void)
{
    return s_link.tx_frames + s_link.rx_frames;
}

const char *bus_user_name(bus_user_t who)
{
    switch (who) {
    case BUS_USER_WEB: return "web";
    case BUS_USER_BLE: return "ble";
    case BUS_USER_TCP: return "tcp";
    default:           return "none";
    }
}
