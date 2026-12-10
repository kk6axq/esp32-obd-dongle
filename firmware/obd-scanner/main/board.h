// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// Pin assignment of the OBD-II dongle PCB with a Seeed XIAO ESP32-C6.

#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>

// CAN transceiver U4, wired to OBD pins 6 (CAN-H) / 14 (CAN-L).
#define PIN_CAN_OBD_TX   0    // XIAO D0
#define PIN_CAN_OBD_RX   1    // XIAO D1
// CAN transceiver U3, wired to OBD pins 13 (CAN-H) / 12 (CAN-L).
#define PIN_CAN_ALT_TX   2    // XIAO D2
#define PIN_CAN_ALT_RX   21   // XIAO D3

#define PIN_LED          17   // active high

// On the XIAO module itself.
#define PIN_RF_SWITCH_EN 3    // low = RF switch powered
#define PIN_ANTENNA_SEL  14   // low = ceramic antenna, high = U.FL

void board_init(void);
void board_led(bool on);

#endif
