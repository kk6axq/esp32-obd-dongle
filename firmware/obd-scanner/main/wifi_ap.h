// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// Wi-Fi access point.

#ifndef WIFI_AP_H
#define WIFI_AP_H

#include <stdint.h>

// Address of the access point; also what the captive portal redirects to.
#define WIFI_AP_IP_STR "192.168.4.1"

void wifi_ap_start(void);
int wifi_ap_station_count(void);
const char *wifi_ap_ssid(void);
// IPv4 address of the AP interface in network byte order.
uint32_t wifi_ap_ip(void);

#endif
