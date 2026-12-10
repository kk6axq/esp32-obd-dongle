// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// Settings that survive a power cycle (NVS).

#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdint.h>

// CAN bus selection: 0 = OBD pins 6/14, 1 = OBD pins 13/12.
uint8_t settings_get_bus(void);
void settings_set_bus(uint8_t bus);

#endif
