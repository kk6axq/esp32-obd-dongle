// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "settings.h"

#include "config.h"
#include "esp_log.h"
#include "nvs.h"

#define NVS_NAMESPACE "obd"
#define KEY_BUS       "bus"

static const char *TAG = "settings";

uint8_t settings_get_bus(void)
{
    uint8_t bus = OBD_DEFAULT_BUS;
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, KEY_BUS, &bus);
        nvs_close(h);
    }
    return bus <= 1 ? bus : OBD_DEFAULT_BUS;
}

void settings_set_bus(uint8_t bus)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, KEY_BUS, bus);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "could not save bus selection: %s", esp_err_to_name(err));
    }
}
