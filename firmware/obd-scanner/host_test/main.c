// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "test.h"

int g_checks;
int g_failures;

static void print_escaped(const char *s)
{
    for (; *s; s++) {
        if (*s == '\r') {
            printf("\\r");
        } else if (*s == '\n') {
            printf("\\n");
        } else {
            putchar(*s);
        }
    }
}

void test_fail_str(const char *file, int line, const char *what,
                   const char *actual, const char *expected)
{
    printf("  FAIL %s:%d: %s\n    actual:   \"", file, line, what);
    print_escaped(actual);
    printf("\"\n    expected: \"");
    print_escaped(expected);
    printf("\"\n");
}

int main(void)
{
    run_link_tests();
    run_isotp_tests();
    run_obd_tests();
    run_elm_tests();
    printf("\n%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
