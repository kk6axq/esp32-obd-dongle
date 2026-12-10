# SPDX-License-Identifier: MIT
idf_component_register(
    SRCS
        "main.c"
        "board.c"
        "bus.c"
        "can_twai.c"
        "settings.c"
        "wifi_ap.c"
        "dns_server.c"
        "http_server.c"
        "tcp_serial.c"
        "ble_serial.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "../web/index.html"
)
