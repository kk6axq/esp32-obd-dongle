// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// OBD scanner firmware for the XIAO ESP32-C6 OBD-II dongle.
//
// Start-up only brings up radios and servers. Nothing is transmitted on
// the CAN bus, and the CAN controller is not even started, until a client
// asks for something.

#include "ble_serial.h"
#include "board.h"
#include "bus.h"
#include "dns_server.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "http_server.h"
#include "nvs_flash.h"
#include "tcp_serial.h"
#include "wifi_ap.h"

static const char *TAG = "main";

#define LED_TICK_MS 50

// Status LED:
//   short flash every two seconds   powered, nobody connected
//   on                              a Wi-Fi station, BLE or TCP client is connected
//   flicker                         frames are moving on the CAN bus
static void status_task(void *arg)
{
    uint32_t last_frames = 0;
    unsigned tick = 0;
    bool flicker = false;

    for (;;) {
        bus_housekeeping();

        bool connected = wifi_ap_station_count() > 0 || ble_serial_connected() ||
                         tcp_serial_connected();
        uint32_t frames = bus_frame_count();
        bool on;
        if (frames != last_frames) {
            last_frames = frames;
            flicker = !flicker;
            on = flicker;
        } else if (connected) {
            on = true;
        } else {
            on = (tick % (2000 / LED_TICK_MS)) < 2;
        }
        board_led(on);
        tick++;
        vTaskDelay(pdMS_TO_TICKS(LED_TICK_MS));
    }
}

void app_main(void)
{
    board_init();
    ESP_LOGI(TAG, "OBD scanner %s", esp_app_get_description()->version);

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    bus_init();
    wifi_ap_start();
    dns_server_start();
    http_server_start();
    tcp_serial_start();
    ble_serial_start();

    xTaskCreate(status_task, "status", 2560, NULL, 3, NULL);
}
