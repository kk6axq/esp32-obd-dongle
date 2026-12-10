// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include <math.h>

#include "test.h"
#include "obd.h"

static sim_bus_t bus;
static canlink_t link;
static obd_t obd;

static void setup(bool ext)
{
    vehicle_init(&bus, 500000, ext);
    canlink_init(&link, &bus.hal);
    obd_init(&obd, &link);
    CHECK_EQ(obd_detect(&obd), OBD_OK);
}

static void dtc_text(void)
{
    char s[6];
    dtc_format(0x0133, s); CHECK_STR(s, "P0133");
    dtc_format(0x3456, s); CHECK_STR(s, "P3456");
    dtc_format(0x4035, s); CHECK_STR(s, "C0035");
    dtc_format(0x9234, s); CHECK_STR(s, "B1234");
    dtc_format(0xC100, s); CHECK_STR(s, "U0100");
    dtc_format(0xFFFF, s); CHECK_STR(s, "U3FFF");
    dtc_format(0x0A0F, s); CHECK_STR(s, "P0A0F");
}

static void pid_decoding(void)
{
    struct { uint8_t pid; const char *data; double expect; } cases[] = {
        { 0x04, "80",   50.196 },
        { 0x05, "7B",   83 },
        { 0x05, "00",  -40 },
        { 0x06, "80",   0 },
        { 0x07, "8D",   10.156 },
        { 0x0B, "65",   101 },
        { 0x0C, "1AF8", 1726 },
        { 0x0D, "FF",   255 },
        { 0x0E, "8C",   6 },
        { 0x0F, "3C",   20 },
        { 0x10, "01F4", 5.0 },
        { 0x11, "FF",   100 },
        { 0x14, "5AFF", 0.45 },
        { 0x1F, "0E10", 3600 },
        { 0x21, "0102", 258 },
        { 0x2F, "80",   50.196 },
        { 0x31, "FFFF", 65535 },
        { 0x33, "65",   101 },
        { 0x3C, "1194", 410 },
        { 0x42, "36B0", 14.0 },
        { 0x44, "8000", 1.0 },
        { 0x46, "28",   0 },
        { 0x5C, "82",   90 },
        { 0x5E, "00C8", 10 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint8_t data[4];
        size_t n = sim_hex(cases[i].data, data, sizeof(data));
        const obd_pid_info_t *info = obd_pid_info(cases[i].pid);
        double v = NAN;
        CHECK(info != NULL);
        CHECK(info && obd_pid_decode(info, data, n, &v));
        if (fabs(v - cases[i].expect) > 0.01) {
            printf("  PID %02X: got %f, expected %f\n", cases[i].pid, v, cases[i].expect);
        }
        CHECK(fabs(v - cases[i].expect) <= 0.01);
    }
    // Short data is rejected, unknown PIDs have no decoder.
    double v;
    uint8_t one = 0x12;
    CHECK(!obd_pid_decode(obd_pid_info(0x0C), &one, 1, &v));
    CHECK(obd_pid_info(0x01) == NULL);

    // The table must be sorted and free of duplicates (the UI relies on it).
    size_t n;
    const obd_pid_info_t *t = obd_pid_table(&n);
    for (size_t i = 1; i < n; i++) {
        CHECK(t[i].pid > t[i - 1].pid);
    }
}

static void supported_pids(void)
{
    setup(false);
    uint8_t map[32];
    CHECK_EQ(obd_read_supported_pids(&obd, 0x01, map), OBD_OK);
    static const uint8_t yes[] = { 0x01, 0x03, 0x04, 0x05, 0x0C, 0x0D, 0x10, 0x11,
                                   0x1F, 0x20, 0x21, 0x2F, 0x31, 0x33, 0x40, 0x42, 0x46 };
    static const uint8_t no[] = { 0x02, 0x08, 0x12, 0x22, 0x30, 0x41, 0x47, 0x60, 0xFF };
    for (size_t i = 0; i < sizeof(yes); i++) {
        CHECK(obd_pid_supported(map, yes[i]));
    }
    for (size_t i = 0; i < sizeof(no); i++) {
        CHECK(!obd_pid_supported(map, no[i]));
    }
    // Asked for 00, 20 and 40, and stopped there because 60 is not listed.
    CHECK_EQ(ENGINE(&bus)->last_request[1], 0x40);
}

static void monitor_status(void)
{
    setup(false);
    obd_monitor_status_t st[OBD_MAX_ECUS];
    size_t n;
    CHECK_EQ(obd_read_monitor_status(&obd, st, OBD_MAX_ECUS, &n), OBD_OK);
    CHECK_EQ(n, 2);
    CHECK_EQ(st[0].ecu, 0x7E8);
    CHECK(st[0].mil);
    CHECK_EQ(st[0].dtc_count, 3);
    CHECK(!st[0].compression_ignition);
    // Continuous monitors in bits 0..2, byte C/D monitors in bits 8..15.
    CHECK_EQ(st[0].available, 0xE507);
    CHECK_EQ(st[0].incomplete, 0x2400);
    CHECK(!st[1].mil);
    CHECK_EQ(st[1].dtc_count, 1);
    CHECK_EQ(st[1].available, 0x0004);
    CHECK_EQ(st[1].incomplete, 0);

    CHECK_STR(obd_monitor_name(false, 0), "Misfire");
    CHECK_STR(obd_monitor_name(false, 10), "Evaporative system");
    CHECK_STR(obd_monitor_name(true, 14), "Particulate filter");
    CHECK(obd_monitor_name(true, 10) == NULL);
    CHECK(obd_monitor_name(false, 5) == NULL);
}

static void compression_ignition_status(void)
{
    setup(false);
    ENGINE(&bus)->reply_count = 0;
    sim_reply(ENGINE(&bus), "0101", "4101 00 6F EB 61");
    obd_monitor_status_t st[OBD_MAX_ECUS];
    size_t n;
    CHECK_EQ(obd_read_monitor_status(&obd, st, OBD_MAX_ECUS, &n), OBD_OK);
    CHECK(st[0].compression_ignition);
    CHECK_EQ(st[0].available, 0xEB07);
    // Byte B high nibble 6 = fuel system and components incomplete.
    CHECK_EQ(st[0].incomplete, 0x6106);
}

static void read_dtcs(bool ext)
{
    setup(ext);
    obd_dtc_t d[OBD_MAX_DTCS];
    size_t n;
    char s[6];
    CHECK_EQ(obd_read_dtcs(&obd, 0x03, d, OBD_MAX_DTCS, &n), OBD_OK);
    CHECK_EQ(n, 6);
    static const char *const expect[] = { "P0133", "P0301", "P0420", "P0171", "U0100", "P0700" };
    for (size_t i = 0; i < 6 && i < n; i++) {
        dtc_format(d[i].code, s);
        CHECK_STR(s, expect[i]);
    }
    CHECK_EQ(d[0].ecu, ext ? 0x18DAF110 : 0x7E8);
    CHECK_EQ(d[5].ecu, ext ? 0x18DAF118 : 0x7E9);

    CHECK_EQ(obd_read_dtcs(&obd, 0x07, d, OBD_MAX_DTCS, &n), OBD_OK);
    CHECK_EQ(n, 1);
    dtc_format(d[0].code, s);
    CHECK_STR(s, "P0302");

    // Output array smaller than the number of codes.
    CHECK_EQ(obd_read_dtcs(&obd, 0x03, d, 4, &n), OBD_OK);
    CHECK_EQ(n, 4);
}

static void read_dtcs_11bit(void) { read_dtcs(false); }
static void read_dtcs_29bit(void) { read_dtcs(true); }

static void dtc_count_byte_is_not_trusted(void)
{
    setup(false);
    ENGINE(&bus)->reply_count = 0;
    TRANSMISSION(&bus)->reply_count = 0;
    // Claims 9 codes, carries 2 and a zero pad pair.
    sim_reply(ENGINE(&bus), "03", "43 09 0133 0000 0301");
    obd_dtc_t d[OBD_MAX_DTCS];
    size_t n;
    CHECK_EQ(obd_read_dtcs(&obd, 0x03, d, OBD_MAX_DTCS, &n), OBD_OK);
    CHECK_EQ(n, 2);
    CHECK_EQ(d[1].code, 0x0301);
}

static void vin_and_info(void)
{
    setup(false);
    char vin[18];
    CHECK_EQ(obd_read_vin(&obd, vin), OBD_OK);
    CHECK_STR(vin, TEST_VIN);

    obd_info_t info[OBD_MAX_ECUS];
    size_t n;
    CHECK_EQ(obd_read_info(&obd, 0x04, info, OBD_MAX_ECUS, &n), OBD_OK);
    CHECK_EQ(n, 1);
    CHECK_STR(info[0].text, "JMB*36761500");
    CHECK_EQ(obd_read_info(&obd, 0x0A, info, OBD_MAX_ECUS, &n), OBD_OK);
    CHECK_STR(info[0].text, "ECM-EngineControl");

    // Two calibration IDs in one response are separated.
    sim_reply(TRANSMISSION(&bus), "0904",
              "490402 41414100000000000000000000000000 42424242000000000000000000000000");
    CHECK_EQ(obd_read_info(&obd, 0x04, info, OBD_MAX_ECUS, &n), OBD_OK);
    CHECK_EQ(n, 2);
    CHECK_STR(info[1].text, "AAA, BBBB");
}

static void live_pid(void)
{
    setup(false);
    obd_pid_raw_t r[OBD_MAX_ECUS];
    size_t n;
    CHECK_EQ(obd_read_pid(&obd, 0x0C, r, OBD_MAX_ECUS, &n), OBD_OK);
    CHECK_EQ(n, 1);
    CHECK_EQ(r[0].ecu, 0x7E8);
    CHECK_EQ(r[0].len, 2);
    double v = 0;
    CHECK(obd_pid_decode(obd_pid_info(0x0C), r[0].data, r[0].len, &v));
    CHECK(fabs(v - 1726.0) < 0.01);

    CHECK_EQ(obd_read_pid(&obd, 0x0D, r, OBD_MAX_ECUS, &n), OBD_OK);
    CHECK_EQ(n, 2);     // both ECUs report vehicle speed

    // The polling variant returns at the first answer instead of waiting
    // for the second ECU.
    uint32_t t0 = bus.now;
    CHECK_EQ(obd_read_pid_first(&obd, 0x0D, r), OBD_OK);
    CHECK_EQ(r[0].ecu, 0x7E8);
    CHECK_EQ(r[0].data[0], 0x32);
    CHECK_EQ(bus.now - t0, ENGINE(&bus)->delay_ms);
    // The other ECU's late answer is not mistaken for the next PID's.
    CHECK_EQ(obd_read_pid_first(&obd, 0x05, r), OBD_OK);
    CHECK_EQ(r[0].data[0], 0x7B);

    CHECK_EQ(obd_read_pid(&obd, 0x5C, r, OBD_MAX_ECUS, &n), OBD_ERR_NO_RESPONSE);
    CHECK_EQ(obd.protocol, OBD_PROTO_CAN_11_500);   // no answer is not a bus failure
}

static void freeze_frame(void)
{
    setup(false);
    obd_freeze_frame_t ff;
    CHECK_EQ(obd_read_freeze_frame(&obd, &ff), OBD_OK);
    CHECK(ff.present);
    CHECK_EQ(ff.dtc, 0x0301);
    CHECK_EQ(ff.ecu, 0x7E8);
    CHECK_EQ(ff.value_count, 4);
    CHECK_EQ(ff.values[0].pid, 0x04);
    CHECK(fabs(ff.values[0].value - 50.196) < 0.01);
    CHECK_EQ(ff.values[1].pid, 0x05);
    CHECK(fabs(ff.values[1].value - 70.0) < 0.01);
    CHECK_EQ(ff.values[2].pid, 0x0C);
    CHECK(fabs(ff.values[2].value - 750.0) < 0.01);
    CHECK_EQ(ff.values[3].pid, 0x0D);
}

static void no_freeze_frame(void)
{
    setup(false);
    ENGINE(&bus)->reply_count = 0;
    sim_reply(ENGINE(&bus), "020200", "420200 0000");
    obd_freeze_frame_t ff;
    CHECK_EQ(obd_read_freeze_frame(&obd, &ff), OBD_OK);
    CHECK(!ff.present);
}

static void clear_codes(void)
{
    setup(false);
    obd_clear_result_t r[OBD_MAX_ECUS];
    size_t n;
    CHECK_EQ(obd_clear_dtcs(&obd, r, OBD_MAX_ECUS, &n), OBD_OK);
    CHECK_EQ(n, 2);
    CHECK(r[0].ok && r[1].ok);

    // Transmission refuses: conditions not correct.
    TRANSMISSION(&bus)->reply_count = 0;
    sim_reply(TRANSMISSION(&bus), "04", "7F0422");
    CHECK_EQ(obd_clear_dtcs(&obd, r, OBD_MAX_ECUS, &n), OBD_OK);
    CHECK_EQ(n, 2);
    CHECK(r[0].ok);
    CHECK(!r[1].ok);
    CHECK_EQ(r[1].nrc, 0x22);
    CHECK_EQ(r[1].ecu, 0x7E9);
}

static void clear_with_response_pending(void)
{
    setup(false);
    ENGINE(&bus)->pending = 1;
    obd_clear_result_t r[OBD_MAX_ECUS];
    size_t n;
    CHECK_EQ(obd_clear_dtcs(&obd, r, OBD_MAX_ECUS, &n), OBD_OK);
    CHECK_EQ(n, 2);
    CHECK(r[0].ok && r[1].ok);
}

static void full_scan(void)
{
    static obd_scan_t scan;
    setup(false);
    CHECK_EQ(obd_scan(&obd, &scan), OBD_OK);
    CHECK_EQ(scan.status_count, 2);
    CHECK_EQ(scan.stored_count, 6);
    CHECK_EQ(scan.pending_count, 1);
    CHECK_EQ(scan.permanent_count, 1);
    CHECK(scan.stored_answered && scan.pending_answered && scan.permanent_answered);
    CHECK(scan.freeze.present);
    CHECK_EQ(scan.freeze.value_count, 4);
    // Nothing but standard functional OBD requests left the dongle.
    for (size_t i = 0; i < bus.log_len; i++) {
        bool flow_control = (bus.log[i].data[0] & 0xF0) == 0x30;
        CHECK(bus.log[i].id == 0x7DF || (flow_control && bus.log[i].id == 0x7E0));
    }
}

static void scan_vehicle_without_permanent_codes_service(void)
{
    static obd_scan_t scan;
    setup(false);
    ENGINE(&bus)->reply_count = 0;
    sim_reply(ENGINE(&bus), "0101", "4101 00 07 E5 00");
    sim_reply(ENGINE(&bus), "03", "43 00");
    sim_reply(ENGINE(&bus), "07", "47 00");
    TRANSMISSION(&bus)->reply_count = 0;
    CHECK_EQ(obd_scan(&obd, &scan), OBD_OK);
    CHECK_EQ(scan.stored_count, 0);
    CHECK(scan.stored_answered);
    CHECK(!scan.permanent_answered);
    CHECK(!scan.freeze.present);
}

static void requests_before_detection(void)
{
    vehicle_init(&bus, 500000, false);
    canlink_init(&link, &bus.hal);
    obd_init(&obd, &link);
    static obd_scan_t scan;
    CHECK_EQ(obd_scan(&obd, &scan), OBD_ERR_NOT_CONNECTED);
    CHECK_EQ(bus.log_len, 0);
}

void run_obd_tests(void)
{
    RUN(dtc_text);
    RUN(pid_decoding);
    RUN(supported_pids);
    RUN(monitor_status);
    RUN(compression_ignition_status);
    RUN(read_dtcs_11bit);
    RUN(read_dtcs_29bit);
    RUN(dtc_count_byte_is_not_trusted);
    RUN(vin_and_info);
    RUN(live_pid);
    RUN(freeze_frame);
    RUN(no_freeze_frame);
    RUN(clear_codes);
    RUN(clear_with_response_pending);
    RUN(full_scan);
    RUN(scan_vehicle_without_permanent_codes_service);
    RUN(requests_before_detection);
}
