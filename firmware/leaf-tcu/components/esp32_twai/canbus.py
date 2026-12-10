# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Lukas Severinghaus
"""esp32_twai: ESP32 TWAI (CAN) canbus platform for ESPHome with the extras a
car bus needs.

Differences from the stock ``esp32_can`` platform:

* ``listen_only`` (default **true**): the controller never drives the bus,
  not even ACK bits. Safe for sniffing a live vehicle bus. Can be toggled at
  runtime via ``set_mode_listen_only()`` (see ``can_ev.yaml``).
* A dedicated FreeRTOS receive task drains the driver immediately and
  timestamps every frame (microseconds), so the ~16 ms ESPHome main loop
  never drops frames. Frames are buffered in ``rx_buffer_len`` slots.
* Optional UDP streaming of every received (and transmitted) frame in a
  compact binary format to a PC, where ``tools/can_udp_recorder.py`` writes a
  candump-compatible log and/or bridges to a SocketCAN ``vcan`` interface.
  The PC can also inject frames over the same channel (only honoured when
  the controller is not in listen-only mode).
* Per-ID frame counters and an optional periodic rate table in the log.
* Bus statistics (error counters, missed frames, bus state) and a bus-off
  recovery call, exposed to YAML lambdas.
"""

import math

from esphome import pins
import esphome.codegen as cg
from esphome.components import canbus
from esphome.components.canbus import CONF_BIT_RATE, CanbusComponent, CanSpeed
from esphome.components.esp32 import get_esp32_variant
from esphome.components.esp32.const import (
    VARIANT_ESP32,
    VARIANT_ESP32C3,
    VARIANT_ESP32C6,
    VARIANT_ESP32H2,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_ID,
    CONF_PORT,
    CONF_RX_PIN,
    CONF_RX_QUEUE_LEN,
    CONF_TX_PIN,
    CONF_TX_QUEUE_LEN,
)

DEPENDENCIES = ["esp32", "network"]
AUTO_LOAD = ["socket"]

CONF_LISTEN_ONLY = "listen_only"
CONF_RX_BUFFER_LEN = "rx_buffer_len"
CONF_TX_ENQUEUE_TIMEOUT = "tx_enqueue_timeout"
CONF_UDP_PORT = "udp_port"
CONF_UDP_DESTINATION = "udp_destination"
CONF_UDP_FLUSH_INTERVAL = "udp_flush_interval"
CONF_ID_STATS_INTERVAL = "id_stats_interval"

esp32_twai_ns = cg.esphome_ns.namespace("esp32_twai")
ESP32Twai = esp32_twai_ns.class_("ESP32Twai", CanbusComponent)

CAN_SPEEDS_ESP32 = {
    "25KBPS": CanSpeed.CAN_25KBPS,
    "50KBPS": CanSpeed.CAN_50KBPS,
    "100KBPS": CanSpeed.CAN_100KBPS,
    "125KBPS": CanSpeed.CAN_125KBPS,
    "250KBPS": CanSpeed.CAN_250KBPS,
    "500KBPS": CanSpeed.CAN_500KBPS,
    "800KBPS": CanSpeed.CAN_800KBPS,
    "1000KBPS": CanSpeed.CAN_1000KBPS,
}

CAN_SPEEDS = {
    VARIANT_ESP32: CAN_SPEEDS_ESP32,
    VARIANT_ESP32S2: CAN_SPEEDS_ESP32,
    VARIANT_ESP32S3: CAN_SPEEDS_ESP32,
    VARIANT_ESP32C3: CAN_SPEEDS_ESP32,
    VARIANT_ESP32C6: CAN_SPEEDS_ESP32,
    VARIANT_ESP32H2: CAN_SPEEDS_ESP32,
}


def validate_bit_rate(value):
    variant = get_esp32_variant()
    if variant not in CAN_SPEEDS:
        raise cv.Invalid(f"{variant} is not supported by component {esp32_twai_ns}")
    value = value.upper()
    if value not in CAN_SPEEDS[variant]:
        raise cv.Invalid(f"Bit rate {value} is not supported on {variant}")
    return cv.enum(CAN_SPEEDS[variant])(value)


UDP_DESTINATION_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ADDRESS): cv.ipv4address,
        cv.Optional(CONF_PORT, default=20001): cv.port,
    }
)

CONFIG_SCHEMA = canbus.CANBUS_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(ESP32Twai),
        cv.Optional(CONF_BIT_RATE, default="500KBPS"): validate_bit_rate,
        cv.Required(CONF_RX_PIN): pins.internal_gpio_input_pin_number,
        cv.Required(CONF_TX_PIN): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_LISTEN_ONLY, default=True): cv.boolean,
        cv.Optional(CONF_RX_QUEUE_LEN, default=64): cv.int_range(min=5, max=1024),
        cv.Optional(CONF_TX_QUEUE_LEN, default=16): cv.int_range(min=1, max=256),
        cv.Optional(CONF_RX_BUFFER_LEN, default=512): cv.int_range(min=16, max=4096),
        cv.Optional(CONF_TX_ENQUEUE_TIMEOUT): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_UDP_PORT, default=20000): cv.int_range(min=0, max=65535),  # 0 disables UDP
        cv.Optional(CONF_UDP_DESTINATION): UDP_DESTINATION_SCHEMA,
        cv.Optional(
            CONF_UDP_FLUSH_INTERVAL, default="20ms"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(
            CONF_ID_STATS_INTERVAL, default="0s"
        ): cv.positive_time_period_milliseconds,
    }
)


def get_default_tx_enqueue_timeout(bit_rate):
    bit_rate_numeric = canbus.get_rate(bit_rate)
    bits_per_packet = 140  # ~max CAN message length
    ms_per_packet = bits_per_packet / bit_rate_numeric * 1000
    return int(max(min(math.ceil(10 * ms_per_packet), 1000), 1))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await canbus.register_canbus(var, config)

    cg.add(var.set_rx(config[CONF_RX_PIN]))
    cg.add(var.set_tx(config[CONF_TX_PIN]))
    cg.add(var.set_listen_only(config[CONF_LISTEN_ONLY]))
    cg.add(var.set_rx_queue_len(config[CONF_RX_QUEUE_LEN]))
    cg.add(var.set_tx_queue_len(config[CONF_TX_QUEUE_LEN]))
    cg.add(var.set_rx_buffer_len(config[CONF_RX_BUFFER_LEN]))

    if CONF_TX_ENQUEUE_TIMEOUT in config:
        tx_enqueue_timeout_ms = config[CONF_TX_ENQUEUE_TIMEOUT].total_milliseconds
    else:
        tx_enqueue_timeout_ms = get_default_tx_enqueue_timeout(config[CONF_BIT_RATE])
    cg.add(var.set_tx_enqueue_timeout_ms(tx_enqueue_timeout_ms))

    cg.add(var.set_udp_port(config[CONF_UDP_PORT]))
    if (dest := config.get(CONF_UDP_DESTINATION)) is not None:
        cg.add(var.set_udp_destination(str(dest[CONF_ADDRESS]), dest[CONF_PORT]))
    cg.add(
        var.set_udp_flush_interval_ms(config[CONF_UDP_FLUSH_INTERVAL].total_milliseconds)
    )
    cg.add(
        var.set_id_stats_interval_ms(config[CONF_ID_STATS_INTERVAL].total_milliseconds)
    )
