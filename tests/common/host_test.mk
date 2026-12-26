# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors

# What differs between the build machines (Linux, macOS, Windows with MinGW) for the host tests that link parts of
# Mbed TLS and run under sanitizers: tests/crypto_host, tests/live_host and tests/online_*_host include this file, after
# they have set XODK, BUILD, HOST_CXX and MBEDTLS_FLAGS.
#
#     HOST_TEST_DROP_UNUSED    the link flag that leaves unreferenced functions and data out of the program: GNU ld's and
#                              lld's --gc-sections, Apple's ld's -dead_strip
#     HOST_TEST_SANITIZERS     the address and undefined-behaviour sanitizers; the second alone on Windows, since the
#                              address sanitizer's runtime there defines operator new and delete, which the tests that
#                              count allocations define themselves (as tests/image_host does, without a sanitizer), and
#                              on an Apple Silicon Mac, where the tests are x86-64 programs under Rosetta (the top-level
#                              Makefile's HOST_TEST_FLAGS) and one built with the address sanitizer ends with an illegal
#                              instruction before main
#     HOST_TEST_COUNTED_CALLOC the flags that build Mbed TLS with xodk_host_test_calloc as its calloc (its
#                              MBEDTLS_PLATFORM_CALLOC_MACRO), for a test that counts what Mbed TLS takes from the heap
#     $(BUILD)/c/mbedtls_psa_stubs.o   tests/common/mbedtls_psa_stubs.cpp, for a test's MBEDTLS_OBJECTS

# This file's rule comes before the test's own: the test's `all` stays the goal of a plain `make`.
.PHONY: all
all:

ifeq ($(OS),Windows_NT)
HOST_TEST_SYSTEM := windows
HOST_TEST_MACHINE := x86_64
else
HOST_TEST_SYSTEM := $(shell uname -s | tr A-Z a-z)
HOST_TEST_MACHINE := $(shell uname -m)
endif

ifeq ($(HOST_TEST_SYSTEM),darwin)
HOST_TEST_DROP_UNUSED := -Wl,-dead_strip
else
HOST_TEST_DROP_UNUSED := -Wl,--gc-sections
endif

ifneq ($(filter windows darwin_arm64,$(HOST_TEST_SYSTEM) $(HOST_TEST_SYSTEM)_$(HOST_TEST_MACHINE)),)
HOST_TEST_SANITIZERS := -fsanitize=undefined -fno-sanitize-recover=undefined
else
HOST_TEST_SANITIZERS := -fsanitize=address,undefined -fno-sanitize-recover=undefined
endif

HOST_TEST_COUNTED_CALLOC := -DMBEDTLS_PLATFORM_MEMORY -DMBEDTLS_PLATFORM_CALLOC_MACRO=xodk_host_test_calloc -DMBEDTLS_PLATFORM_FREE_MACRO=free \
    -include $(XODK)/tests/common/counted_calloc.h

$(BUILD)/c/mbedtls_psa_stubs.o: $(XODK)/tests/common/mbedtls_psa_stubs.cpp $(XODK)/tests/common/host_test.mk
	@mkdir -p $(@D)
	$(HOST_CXX) -std=c++23 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -ffunction-sections $(MBEDTLS_FLAGS) \
	    -I$(XODK)/third_party/mbedtls/library -c $< -o $@
