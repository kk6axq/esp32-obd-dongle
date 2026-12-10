// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// can_hal_t implementation on the ESP32 TWAI controller.

#ifndef CAN_TWAI_H
#define CAN_TWAI_H

#include "can_hal.h"

// The HAL for the one TWAI controller this firmware uses.
const can_hal_t *can_twai_hal(void);

// Choose the transceiver pins. Only while the controller is closed.
void can_twai_set_pins(int tx_gpio, int rx_gpio);

#endif
