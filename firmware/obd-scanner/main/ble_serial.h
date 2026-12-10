// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// ELM327 over Bluetooth LE, using the GATT layout of common BLE OBD
// adapters (service FFF0) and, in parallel, the Nordic UART Service.

#ifndef BLE_SERIAL_H
#define BLE_SERIAL_H

#include <stdbool.h>

void ble_serial_start(void);
bool ble_serial_connected(void);

#endif
