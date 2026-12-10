# SPDX-License-Identifier: MIT
# Platform-independent protocol code. No ESP-IDF dependencies: the same
# sources are compiled for the host by host_test/Makefile.
idf_component_register(
    SRCS "src/canlink.c" "src/isotp.c" "src/obd.c" "src/obd_pids.c" "src/dtc.c" "src/elm327.c"
    INCLUDE_DIRS "include"
)
