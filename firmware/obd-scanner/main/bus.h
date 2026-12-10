// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// Shared access to the one CAN controller.
//
// Three parties can want the bus: an ELM327 client on BLE, one on TCP, and
// the web scanner. Each of them takes the bus for one operation at a time
// (one ELM327 command, one HTTP request). ELM327 clients have priority,
// because OBD apps poll continuously and do not cope with a tool that
// answers late; the web scanner is told who is using the bus and shows
// that to the user.

#ifndef BUS_H
#define BUS_H

#include <stdbool.h>
#include <stdint.h>

#include "canlink.h"

typedef enum {
    BUS_USER_NONE = 0,
    BUS_USER_WEB,
    BUS_USER_BLE,
    BUS_USER_TCP,
    BUS_USER_COUNT,
} bus_user_t;

void bus_init(void);

// The link all protocol sessions run on. Use only between acquire/release.
canlink_t *bus_link(void);

// Take the bus for one operation. Returns false if it is not available:
// for the web scanner when an ELM327 client is active, for anyone when the
// current holder does not finish in time.
bool bus_acquire(bus_user_t who);
void bus_release(bus_user_t who);

// The ELM327 client that currently keeps the web scanner off the bus, or
// BUS_USER_NONE.
bus_user_t bus_active_client(void);
// Called when a BLE/TCP client disconnects, so the web scanner does not
// have to wait for its claim to time out.
void bus_client_gone(bus_user_t who);

// Which transceiver is in use: 0 = OBD pins 6/14, 1 = OBD pins 13/12.
uint8_t bus_selection(void);
bool bus_select(uint8_t selection);

// Close the controller when nobody has used it for a while. Call periodically.
void bus_housekeeping(void);

// Total frames sent and received; changes while there is traffic.
uint32_t bus_frame_count(void);

const char *bus_user_name(bus_user_t who);

#endif
