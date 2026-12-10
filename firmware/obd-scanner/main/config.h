// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// User configuration. Every option can be changed here, or overridden from
// platformio.ini without touching this file:
//
//   build_flags =
//       '-DOBD_AP_PASSWORD="correct horse"'
//       -DOBD_DEFAULT_BUS=1

#ifndef CONFIG_H
#define CONFIG_H

// --- Wi-Fi access point -------------------------------------------------------

// The SSID is this prefix plus the last two bytes of the MAC address,
// e.g. "OBD-Scanner-3F9A".
#ifndef OBD_AP_SSID_PREFIX
#define OBD_AP_SSID_PREFIX "OBD-Scanner"
#endif

// WPA2 password, 8 to 63 characters. Empty = open network: anyone in radio
// range can join, read codes and clear them. See the README.
#ifndef OBD_AP_PASSWORD
#define OBD_AP_PASSWORD ""
#endif

#ifndef OBD_AP_CHANNEL
#define OBD_AP_CHANNEL 6
#endif

// Simultaneous Wi-Fi clients.
#ifndef OBD_AP_MAX_CLIENTS
#define OBD_AP_MAX_CLIENTS 4
#endif

// --- Bluetooth LE ELM327 -------------------------------------------------------

#ifndef OBD_BLE_ENABLE
#define OBD_BLE_ENABLE 1
#endif

// Advertised device name. Apps often look for "OBDII".
#ifndef OBD_BLE_NAME
#define OBD_BLE_NAME "OBDII"
#endif

// 0 = no pairing, which is what OBD apps expect. A six-digit number makes
// the serial characteristics require an encrypted, authenticated link with
// this passkey. Most apps cannot connect in that mode.
#ifndef OBD_BLE_PASSKEY
#define OBD_BLE_PASSKEY 0
#endif

// --- ELM327 over TCP -------------------------------------------------------------

#ifndef OBD_TCP_ENABLE
#define OBD_TCP_ENABLE 1
#endif

#ifndef OBD_TCP_PORT
#define OBD_TCP_PORT 35000
#endif

// --- CAN bus ---------------------------------------------------------------------

// Bus used until a different one is chosen on the web page:
//   0 = OBD pins 6 / 14, the standard diagnostic CAN (transceiver U4)
//   1 = OBD pins 13 / 12, manufacturer-specific (transceiver U3)
#ifndef OBD_DEFAULT_BUS
#define OBD_DEFAULT_BUS 0
#endif

// --- Miscellaneous ---------------------------------------------------------------

// 0 = on-board ceramic antenna, 1 = U.FL connector.
#ifndef OBD_ANTENNA_EXTERNAL
#define OBD_ANTENNA_EXTERNAL 0
#endif

// Reply to ATRV. The board has no voltage divider on the 12 V rail, so the
// battery voltage cannot be measured. Apps that ask get this fixed value.
#ifndef OBD_ELM_VOLTAGE
#define OBD_ELM_VOLTAGE "12.0V"
#endif

// --- Checks ----------------------------------------------------------------------

_Static_assert(sizeof(OBD_AP_PASSWORD) == 1 ||
               (sizeof(OBD_AP_PASSWORD) >= 9 && sizeof(OBD_AP_PASSWORD) <= 64),
               "OBD_AP_PASSWORD must be empty or 8..63 characters");
_Static_assert(sizeof(OBD_AP_SSID_PREFIX) <= 28, "OBD_AP_SSID_PREFIX is too long");
_Static_assert(OBD_AP_CHANNEL >= 1 && OBD_AP_CHANNEL <= 13, "OBD_AP_CHANNEL must be 1..13");
_Static_assert(OBD_DEFAULT_BUS == 0 || OBD_DEFAULT_BUS == 1, "OBD_DEFAULT_BUS must be 0 or 1");
_Static_assert(OBD_BLE_PASSKEY >= 0 && OBD_BLE_PASSKEY <= 999999,
               "OBD_BLE_PASSKEY must be 0 or a six-digit number");

#endif // CONFIG_H
