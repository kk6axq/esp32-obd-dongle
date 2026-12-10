// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "obd.h"

// SAE J2012 packs a trouble code into two bytes: two bits for the system
// letter, two bits for the first digit, then three hexadecimal digits.
void dtc_format(uint16_t code, char out[6])
{
    static const char hex[] = "0123456789ABCDEF";
    out[0] = "PCBU"[(code >> 14) & 0x3];
    out[1] = hex[(code >> 12) & 0x3];
    out[2] = hex[(code >> 8) & 0xF];
    out[3] = hex[(code >> 4) & 0xF];
    out[4] = hex[code & 0xF];
    out[5] = '\0';
}
