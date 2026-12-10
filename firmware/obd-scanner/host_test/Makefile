# SPDX-License-Identifier: MIT
# Host tests for the platform-independent core (components/obdcore).
#
#   make        build and run
#   make clean
#
# Needs only a C compiler. The sanitizers catch out-of-bounds access in the
# protocol code, which matters more here than on the target.

CC      ?= cc
CORE    := ../components/obdcore
CFLAGS  := -std=c11 -O1 -g -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion \
           -fsanitize=address,undefined -fno-omit-frame-pointer \
           -I$(CORE)/include -I.
BUILD   := build

SRCS := $(wildcard $(CORE)/src/*.c) $(wildcard *.c)
HDRS := $(wildcard $(CORE)/include/*.h) $(wildcard *.h)

.PHONY: test clean
test: $(BUILD)/run_tests
	./$(BUILD)/run_tests

$(BUILD)/run_tests: $(SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(SRCS)

clean:
	rm -rf $(BUILD)
