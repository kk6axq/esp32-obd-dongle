// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "wifi_ap.h"

#include <stdio.h>
#include <string.h>

#include "config.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"

static const char *TAG = "wifi";

static char s_ssid[33];
static volatile int s_stations;
static esp_netif_t *s_netif;

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == WIFI_EVENT_AP_STACONNECTED) {
        s_stations++;
        ESP_LOGI(TAG, "station joined (%d connected)", s_stations);
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
        if (s_stations > 0) {
            s_stations--;
        }
        ESP_LOGI(TAG, "station left (%d connected)", s_stations);
    }
}

void wifi_ap_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    // The default AP interface is 192.168.4.1/24 with a DHCP server that
    // hands out its own address as gateway and DNS server. The DNS part is
    // what lets dns_server.c steer captive-portal checks to this device.
    s_netif = esp_netif_create_default_wifi_ap();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        on_wifi_event, NULL, NULL));

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_ssid, sizeof(s_ssid), "%s-%02X%02X", OBD_AP_SSID_PREFIX, mac[4], mac[5]);

    wifi_config_t cfg = {
        .ap = {
            .channel = OBD_AP_CHANNEL,
            .max_connection = OBD_AP_MAX_CLIENTS,
            .authmode = sizeof(OBD_AP_PASSWORD) > 1 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN,
        },
    };
    strlcpy((char *)cfg.ap.ssid, s_ssid, sizeof(cfg.ap.ssid));
    cfg.ap.ssid_len = (uint8_t)strlen(s_ssid);
    strlcpy((char *)cfg.ap.password, OBD_AP_PASSWORD, sizeof(cfg.ap.password));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "access point \"%s\" on channel %d, %s", s_ssid, OBD_AP_CHANNEL,
             sizeof(OBD_AP_PASSWORD) > 1 ? "WPA2" : "open");
}

int wifi_ap_station_count(void)
{
    return s_stations;
}

const char *wifi_ap_ssid(void)
{
    return s_ssid;
}

uint32_t wifi_ap_ip(void)
{
    esp_netif_ip_info_t info;
    if (s_netif && esp_netif_get_ip_info(s_netif, &info) == ESP_OK) {
        return info.ip.addr;
    }
    return 0;
}
