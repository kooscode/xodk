// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The calloc Mbed TLS is built with in a host test that counts heap allocations (HOST_TEST_COUNTED_CALLOC in
// tests/common/host_test.mk includes this ahead of each of Mbed TLS's sources): the test defines it, counts the call
// and takes the memory from the C library's calloc. Valid C: Mbed TLS includes it.
#ifndef XODK_HOST_TESTS_COUNTED_CALLOC_H
#define XODK_HOST_TESTS_COUNTED_CALLOC_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void *xodk_host_test_calloc(size_t count, size_t size);

#ifdef __cplusplus
}
#endif

#endif
