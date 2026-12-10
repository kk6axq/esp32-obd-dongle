// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "board.h"

#include "config.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void board_init(void)
{
    // Both transceivers are permanently enabled, so a floating or low TXD
    // would put a dominant level on a vehicle bus. Hold the lines high
    // (recessive) until the TWAI driver takes one of them over.
    const gpio_num_t can_tx[] = { PIN_CAN_OBD_TX, PIN_CAN_ALT_TX };
    for (size_t i = 0; i < sizeof(can_tx) / sizeof(can_tx[0]); i++) {
        gpio_reset_pin(can_tx[i]);
        gpio_set_pull_mode(can_tx[i], GPIO_PULLUP_ONLY);
    }

    gpio_reset_pin(PIN_LED);
    gpio_set_direction(PIN_LED, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_LED, 0);

    // The antenna switch must be powered and set before the radio starts.
    gpio_reset_pin(PIN_RF_SWITCH_EN);
    gpio_set_direction(PIN_RF_SWITCH_EN, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_RF_SWITCH_EN, 0);
    vTaskDelay(pdMS_TO_TICKS(100));
    gpio_reset_pin(PIN_ANTENNA_SEL);
    gpio_set_direction(PIN_ANTENNA_SEL, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_ANTENNA_SEL, OBD_ANTENNA_EXTERNAL ? 1 : 0);
}

void board_led(bool on)
{
    gpio_set_level(PIN_LED, on ? 1 : 0);
}
