// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// A scripted two-ECU vehicle used by most tests.

#include "test.h"

void vehicle_init(sim_bus_t *bus, uint32_t bitrate, bool ext)
{
    sim_init(bus, bitrate, ext);
    sim_ecu_t *eng = ext ? sim_add_ecu(bus, 0x18DA10F1, 0x18DAF110)
                         : sim_add_ecu(bus, 0x7E0, 0x7E8);
    sim_ecu_t *tcm = ext ? sim_add_ecu(bus, 0x18DA18F1, 0x18DAF118)
                         : sim_add_ecu(bus, 0x7E1, 0x7E9);

    // Supported PIDs: 01 03-07 0B-10 11 13 15 1C 1F 20 | 21 2F 31 33 40 | 42 46
    sim_reply(eng, "0100", "4100 BE3FA813");
    sim_reply(eng, "0120", "4120 8002A001");
    sim_reply(eng, "0140", "4140 44000000");
    // MIL on, 3 codes; spark ignition; evap and O2 sensor monitors incomplete.
    sim_reply(eng, "0101", "4101 83 07 E5 24");
    sim_reply(eng, "0105", "4105 7B");        // 83 °C
    sim_reply(eng, "010C", "410C 1AF8");      // 1726 rpm
    sim_reply(eng, "010D", "410D 32");        // 50 km/h
    sim_reply(eng, "0142", "4142 36B0");      // 14.000 V
    // Five stored codes: P0133 P0301 P0420 P0171 U0100 (multi-frame).
    sim_reply(eng, "03", "43 05 0133 0301 0420 0171 C100");
    sim_reply(eng, "07", "47 01 0302");
    sim_reply(eng, "0A", "4A 01 0420");
    sim_reply(eng, "04", "44");
    sim_reply(eng, "0902", "490201 3147314A4335343434523732353233 3637");
    sim_reply(eng, "0904", "490401 4A4D422A33363736313530300000 0000");
    sim_reply(eng, "090A", "490A01 45434D002D456E67696E65436F6E74726F6C0000");
    // Freeze frame for P0301: load 50 %, coolant 70 °C, 750 rpm, 0 km/h.
    sim_reply(eng, "020200", "420200 0301");
    sim_reply(eng, "020000", "420000 18180000");
    sim_reply(eng, "020400", "420400 80");
    sim_reply(eng, "020500", "420500 6E");
    sim_reply(eng, "020C00", "420C00 0BB8");
    sim_reply(eng, "020D00", "420D00 00");

    sim_reply(tcm, "0100", "4100 80000000");
    // No MIL, 1 code; only the comprehensive component monitor, complete.
    sim_reply(tcm, "0101", "4101 01 04 00 00");
    sim_reply(tcm, "010D", "410D 32");
    sim_reply(tcm, "03", "43 01 0700");
    sim_reply(tcm, "07", "47 00");
    sim_reply(tcm, "04", "44");
}
