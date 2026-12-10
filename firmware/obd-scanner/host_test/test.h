// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// Minimal test harness: CHECK macros that count and report, no framework.

#ifndef TEST_H
#define TEST_H

#include <stdio.h>
#include <string.h>

#include "sim_bus.h"

extern int g_checks;
extern int g_failures;

void test_fail_str(const char *file, int line, const char *what,
                   const char *actual, const char *expected);

#define CHECK(cond)                                                        \
    do {                                                                   \
        g_checks++;                                                        \
        if (!(cond)) {                                                     \
            g_failures++;                                                  \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
        }                                                                  \
    } while (0)

#define CHECK_EQ(actual, expected)                                         \
    do {                                                                   \
        long long a_ = (long long)(actual), e_ = (long long)(expected);    \
        g_checks++;                                                        \
        if (a_ != e_) {                                                    \
            g_failures++;                                                  \
            printf("  FAIL %s:%d: %s = %lld (0x%llX), expected %lld (0x%llX)\n", \
                   __FILE__, __LINE__, #actual, a_, a_, e_, e_);           \
        }                                                                  \
    } while (0)

#define CHECK_STR(actual, expected)                                        \
    do {                                                                   \
        const char *a_ = (actual), *e_ = (expected);                       \
        g_checks++;                                                        \
        if (strcmp(a_, e_) != 0) {                                         \
            g_failures++;                                                  \
            test_fail_str(__FILE__, __LINE__, #actual, a_, e_);            \
        }                                                                  \
    } while (0)

#define RUN(fn)                    \
    do {                           \
        printf("%s\n", #fn);       \
        fn();                      \
    } while (0)

// Test vehicles (vehicle.c). Two ECUs: engine and transmission.
#define ENGINE(bus)        (&(bus)->ecu[0])
#define TRANSMISSION(bus)  (&(bus)->ecu[1])
#define TEST_VIN           "1G1JC5444R7252367"
void vehicle_init(sim_bus_t *bus, uint32_t bitrate, bool ext);

void run_link_tests(void);
void run_isotp_tests(void);
void run_obd_tests(void);
void run_elm_tests(void);

#endif
