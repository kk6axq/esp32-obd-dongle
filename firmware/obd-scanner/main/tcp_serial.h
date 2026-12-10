// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// ELM327 over TCP ("Wi-Fi ELM327" adapters use port 35000).

#ifndef TCP_SERIAL_H
#define TCP_SERIAL_H

#include <stdbool.h>

void tcp_serial_start(void);
bool tcp_serial_connected(void);

#endif
