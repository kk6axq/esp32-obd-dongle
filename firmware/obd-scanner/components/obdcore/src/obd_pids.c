// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// Decoders for service 01 / 02 PIDs with a single numeric value.
// Formulas follow SAE J1979. PIDs that carry bit fields or several
// unrelated values (fuel system status, O2 sensor trims, ...) are left out
// or reduced to their main value.

#include "obd.h"

#define PCT   (100.0f / 255.0f)
#define TRIM  (100.0f / 128.0f)

static const obd_pid_info_t PIDS[] = {
    // pid  len field         scale        offset  dec name                                unit
    { 0x04, 1, OBD_FIELD_A,   PCT,          0,     0, "Calculated engine load",           "%" },
    { 0x05, 1, OBD_FIELD_A,   1,          -40,     0, "Coolant temperature",              "°C" },
    { 0x06, 1, OBD_FIELD_A,   TRIM,      -100,     1, "Short term fuel trim, bank 1",     "%" },
    { 0x07, 1, OBD_FIELD_A,   TRIM,      -100,     1, "Long term fuel trim, bank 1",      "%" },
    { 0x08, 1, OBD_FIELD_A,   TRIM,      -100,     1, "Short term fuel trim, bank 2",     "%" },
    { 0x09, 1, OBD_FIELD_A,   TRIM,      -100,     1, "Long term fuel trim, bank 2",      "%" },
    { 0x0A, 1, OBD_FIELD_A,   3,            0,     0, "Fuel pressure (gauge)",            "kPa" },
    { 0x0B, 1, OBD_FIELD_A,   1,            0,     0, "Intake manifold pressure",         "kPa" },
    { 0x0C, 2, OBD_FIELD_AB,  0.25f,        0,     0, "Engine speed",                     "rpm" },
    { 0x0D, 1, OBD_FIELD_A,   1,            0,     0, "Vehicle speed",                    "km/h" },
    { 0x0E, 1, OBD_FIELD_A,   0.5f,       -64,     1, "Ignition timing advance",          "°" },
    { 0x0F, 1, OBD_FIELD_A,   1,          -40,     0, "Intake air temperature",           "°C" },
    { 0x10, 2, OBD_FIELD_AB,  0.01f,        0,     2, "Mass air flow",                    "g/s" },
    { 0x11, 1, OBD_FIELD_A,   PCT,          0,     0, "Throttle position",                "%" },
    { 0x14, 2, OBD_FIELD_A,   0.005f,       0,     3, "O2 sensor voltage, bank 1 sensor 1", "V" },
    { 0x15, 2, OBD_FIELD_A,   0.005f,       0,     3, "O2 sensor voltage, bank 1 sensor 2", "V" },
    { 0x1F, 2, OBD_FIELD_AB,  1,            0,     0, "Time since engine start",          "s" },
    { 0x21, 2, OBD_FIELD_AB,  1,            0,     0, "Distance with MIL on",             "km" },
    { 0x22, 2, OBD_FIELD_AB,  0.079f,       0,     1, "Fuel rail pressure (vs. manifold)", "kPa" },
    { 0x23, 2, OBD_FIELD_AB,  10,           0,     0, "Fuel rail pressure (gauge)",       "kPa" },
    { 0x2C, 1, OBD_FIELD_A,   PCT,          0,     0, "Commanded EGR",                    "%" },
    { 0x2D, 1, OBD_FIELD_A,   TRIM,      -100,     1, "EGR error",                        "%" },
    { 0x2E, 1, OBD_FIELD_A,   PCT,          0,     0, "Commanded evaporative purge",      "%" },
    { 0x2F, 1, OBD_FIELD_A,   PCT,          0,     0, "Fuel level",                       "%" },
    { 0x30, 1, OBD_FIELD_A,   1,            0,     0, "Warm-ups since codes cleared",     "" },
    { 0x31, 2, OBD_FIELD_AB,  1,            0,     0, "Distance since codes cleared",     "km" },
    { 0x33, 1, OBD_FIELD_A,   1,            0,     0, "Barometric pressure",              "kPa" },
    { 0x3C, 2, OBD_FIELD_AB,  0.1f,       -40,     0, "Catalyst temperature, bank 1 sensor 1", "°C" },
    { 0x3D, 2, OBD_FIELD_AB,  0.1f,       -40,     0, "Catalyst temperature, bank 2 sensor 1", "°C" },
    { 0x42, 2, OBD_FIELD_AB,  0.001f,       0,     2, "Control module voltage",           "V" },
    { 0x43, 2, OBD_FIELD_AB,  PCT,          0,     0, "Absolute load",                    "%" },
    { 0x44, 2, OBD_FIELD_AB,  1.0f / 32768, 0,     3, "Commanded air-fuel equivalence ratio", "λ" },
    { 0x45, 1, OBD_FIELD_A,   PCT,          0,     0, "Relative throttle position",       "%" },
    { 0x46, 1, OBD_FIELD_A,   1,          -40,     0, "Ambient air temperature",          "°C" },
    { 0x47, 1, OBD_FIELD_A,   PCT,          0,     0, "Absolute throttle position B",     "%" },
    { 0x49, 1, OBD_FIELD_A,   PCT,          0,     0, "Accelerator pedal position D",     "%" },
    { 0x4A, 1, OBD_FIELD_A,   PCT,          0,     0, "Accelerator pedal position E",     "%" },
    { 0x4C, 1, OBD_FIELD_A,   PCT,          0,     0, "Commanded throttle actuator",      "%" },
    { 0x4D, 2, OBD_FIELD_AB,  1,            0,     0, "Engine run time with MIL on",      "min" },
    { 0x4E, 2, OBD_FIELD_AB,  1,            0,     0, "Time since codes cleared",         "min" },
    { 0x52, 1, OBD_FIELD_A,   PCT,          0,     0, "Ethanol fuel share",               "%" },
    { 0x59, 2, OBD_FIELD_AB,  10,           0,     0, "Fuel rail pressure (absolute)",    "kPa" },
    { 0x5A, 1, OBD_FIELD_A,   PCT,          0,     0, "Relative accelerator pedal position", "%" },
    { 0x5B, 1, OBD_FIELD_A,   PCT,          0,     0, "Hybrid battery pack remaining life", "%" },
    { 0x5C, 1, OBD_FIELD_A,   1,          -40,     0, "Engine oil temperature",           "°C" },
    { 0x5D, 2, OBD_FIELD_AB,  1.0f / 128, -210,    1, "Fuel injection timing",            "°" },
    { 0x5E, 2, OBD_FIELD_AB,  0.05f,        0,     1, "Engine fuel rate",                 "L/h" },
    { 0x61, 1, OBD_FIELD_A,   1,         -125,     0, "Driver demand engine torque",      "%" },
    { 0x62, 1, OBD_FIELD_A,   1,         -125,     0, "Actual engine torque",             "%" },
    { 0x63, 2, OBD_FIELD_AB,  1,            0,     0, "Engine reference torque",          "Nm" },
};

const obd_pid_info_t *obd_pid_table(size_t *count)
{
    *count = sizeof(PIDS) / sizeof(PIDS[0]);
    return PIDS;
}

const obd_pid_info_t *obd_pid_info(uint8_t pid)
{
    for (size_t i = 0; i < sizeof(PIDS) / sizeof(PIDS[0]); i++) {
        if (PIDS[i].pid == pid) {
            return &PIDS[i];
        }
    }
    return NULL;
}

bool obd_pid_decode(const obd_pid_info_t *info, const uint8_t *data, size_t len,
                    double *value)
{
    if (len < info->len) {
        return false;
    }
    uint32_t raw;
    switch (info->field) {
    case OBD_FIELD_A:
        raw = data[0];
        break;
    case OBD_FIELD_B:
        if (len < 2) return false;
        raw = data[1];
        break;
    case OBD_FIELD_AB:
        if (len < 2) return false;
        raw = ((uint32_t)data[0] << 8) | data[1];
        break;
    case OBD_FIELD_CD:
        if (len < 4) return false;
        raw = ((uint32_t)data[2] << 8) | data[3];
        break;
    default:
        return false;
    }
    *value = (double)raw * (double)info->scale + (double)info->offset;
    return true;
}
