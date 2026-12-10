// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// OBD-II diagnostic services (SAE J1979 / ISO 15031-5) over ISO 15765-4 CAN.

#ifndef OBD_H
#define OBD_H

#include "isotp.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OBD_MAX_ECUS        8
#define OBD_MAX_DTCS        64   // per list (stored / pending / permanent)
#define OBD_FF_MAX_VALUES   32

// The numeric values are the ELM327 protocol numbers for the same thing.
typedef enum {
    OBD_PROTO_NONE       = 0,
    OBD_PROTO_CAN_11_500 = 6,
    OBD_PROTO_CAN_29_500 = 7,
    OBD_PROTO_CAN_11_250 = 8,
    OBD_PROTO_CAN_29_250 = 9,
} obd_protocol_t;

typedef enum {
    OBD_OK = 0,
    OBD_ERR_NOT_CONNECTED,  // no protocol detected yet; call obd_detect()
    OBD_ERR_NO_RESPONSE,    // request went out, no ECU gave a positive answer
    OBD_ERR_BUS,            // request could not be sent
} obd_status_t;

typedef struct {
    canlink_t     *link;
    obd_protocol_t protocol;
    uint32_t       ecu_ids[OBD_MAX_ECUS];  // responders to the detection probe
    uint8_t        ecu_count;
    uint8_t        request[3];             // start of the last request, for matching
    uint8_t        request_len;
    isotp_result_t rx;                     // responses to the last request
} obd_t;

bool        obd_protocol_valid(int protocol);
bool        obd_protocol_is_29bit(obd_protocol_t p);
uint32_t    obd_protocol_bitrate(obd_protocol_t p);
const char *obd_protocol_name(obd_protocol_t p);

void obd_init(obd_t *obd, canlink_t *link);

// Find out which protocol the vehicle speaks; see obd.c for the procedure.
obd_status_t obd_detect(obd_t *obd);
// Forget the detected protocol.
void obd_disconnect(obd_t *obd);

// Send a functional request and collect the answers of all ECUs.
obd_status_t obd_request(obd_t *obd, const uint8_t *req, size_t len);
// Step through the positive responses to the last request. Start with
// *iter = 0; returns NULL when there are no more.
const isotp_message_t *obd_next_response(const obd_t *obd, unsigned *iter);

// --- Service 01 PID 01: MIL, DTC count, readiness monitors ---------------

// Monitor bit numbers used in `available` / `incomplete`.
// 0..2  continuous monitors: misfire, fuel system, comprehensive components
// 8..15 non-continuous monitors; meaning depends on the ignition type
typedef struct {
    uint32_t ecu;
    bool     mil;
    uint8_t  dtc_count;
    bool     compression_ignition;
    uint16_t available;
    uint16_t incomplete;
} obd_monitor_status_t;

obd_status_t obd_read_monitor_status(obd_t *obd, obd_monitor_status_t *out,
                                     size_t max, size_t *count);
// Name of a monitor bit, or NULL for bits that are reserved.
const char *obd_monitor_name(bool compression_ignition, unsigned bit);

// --- Services 03 / 07 / 0A: trouble codes, service 04: clear --------------

typedef struct {
    uint32_t ecu;
    uint16_t code;   // two raw bytes as transmitted; see dtc_format()
} obd_dtc_t;

obd_status_t obd_read_dtcs(obd_t *obd, uint8_t service, obd_dtc_t *out,
                           size_t max, size_t *count);

typedef struct {
    uint32_t ecu;
    bool     ok;
    uint8_t  nrc;    // negative response code when !ok
} obd_clear_result_t;

obd_status_t obd_clear_dtcs(obd_t *obd, obd_clear_result_t *out,
                            size_t max, size_t *count);

// Five-character text form, e.g. 0x0133 -> "P0133", 0xC100 -> "U0100".
void dtc_format(uint16_t code, char out[6]);

// --- Services 01 / 02: PIDs -----------------------------------------------

// Bitmap of supported PIDs, 0x01..0xFF. `service` is 0x01, 0x02 (freeze
// frame 0) or 0x09. The union over all responding ECUs.
obd_status_t obd_read_supported_pids(obd_t *obd, uint8_t service, uint8_t bitmap[32]);
bool obd_pid_supported(const uint8_t bitmap[32], uint8_t pid);

typedef struct {
    uint32_t ecu;
    uint8_t  len;
    uint8_t  data[8];
} obd_pid_raw_t;

obd_status_t obd_read_pid(obd_t *obd, uint8_t pid, obd_pid_raw_t *out,
                          size_t max, size_t *count);
// Same, but returns as soon as the first ECU has answered. For polling live
// data, where waiting for possible further ECUs would halve the rate.
obd_status_t obd_read_pid_first(obd_t *obd, uint8_t pid, obd_pid_raw_t *out);

// Which bytes of the PID data hold the value.
typedef enum {
    OBD_FIELD_A,     // first byte, unsigned
    OBD_FIELD_B,     // second byte, unsigned
    OBD_FIELD_AB,    // first two bytes, big-endian unsigned
    OBD_FIELD_CD,    // third and fourth byte, big-endian unsigned
} obd_field_t;

// value = raw * scale + offset
typedef struct {
    uint8_t     pid;
    uint8_t     len;       // data bytes the ECU returns for this PID
    obd_field_t field;
    float       scale;
    float       offset;
    uint8_t     decimals;  // sensible number of decimals to display
    const char *name;
    const char *unit;
} obd_pid_info_t;

const obd_pid_info_t *obd_pid_table(size_t *count);
const obd_pid_info_t *obd_pid_info(uint8_t pid);
bool obd_pid_decode(const obd_pid_info_t *info, const uint8_t *data, size_t len,
                    double *value);

// --- Service 02: freeze frame ---------------------------------------------

typedef struct {
    uint8_t pid;
    double  value;
} obd_ff_value_t;

typedef struct {
    bool           present;
    uint32_t       ecu;
    uint16_t       dtc;       // the code that caused the frame to be stored
    obd_ff_value_t values[OBD_FF_MAX_VALUES];
    uint8_t        value_count;
} obd_freeze_frame_t;

obd_status_t obd_read_freeze_frame(obd_t *obd, obd_freeze_frame_t *ff);

// --- Service 09: vehicle information ----------------------------------------

typedef struct {
    uint32_t ecu;
    char     text[72];
} obd_info_t;

// PID 0x02 VIN, 0x04 calibration IDs, 0x0A ECU name. Non-printable bytes
// are dropped; multiple items are separated by ", ".
obd_status_t obd_read_info(obd_t *obd, uint8_t pid, obd_info_t *out,
                           size_t max, size_t *count);
obd_status_t obd_read_vin(obd_t *obd, char vin[18]);

// --- Everything the "Scan" button needs -------------------------------------

typedef struct {
    obd_monitor_status_t status[OBD_MAX_ECUS];
    size_t status_count;
    obd_dtc_t stored[OBD_MAX_DTCS];
    size_t stored_count;
    obd_dtc_t pending[OBD_MAX_DTCS];
    size_t pending_count;
    obd_dtc_t permanent[OBD_MAX_DTCS];
    size_t permanent_count;
    // False when no ECU answered that service at all (service 0A does not
    // exist on older vehicles), as opposed to answering "zero codes".
    bool stored_answered;
    bool pending_answered;
    bool permanent_answered;
    obd_freeze_frame_t freeze;
} obd_scan_t;

obd_status_t obd_scan(obd_t *obd, obd_scan_t *scan);

#ifdef __cplusplus
}
#endif

#endif // OBD_H
