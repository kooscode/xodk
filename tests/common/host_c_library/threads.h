// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// <threads.h> for the host tests on a C library without C11 threads (macOS, MinGW): the mutex type, so the SDK's
// sources that only declare one compile there. The tests' compilers search this folder after the system's own
// (-idirafter, from `make host_tests`), so a C library that has <threads.h> keeps its own.
#ifndef XODK_HOST_TESTS_THREADS_H
#define XODK_HOST_TESTS_THREADS_H

typedef struct mtx_t {
    void *handle;
} mtx_t;

#endif
