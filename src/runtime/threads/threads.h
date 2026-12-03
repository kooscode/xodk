// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/runtime/threads.hpp>: thread priorities. Each function calls its C++ twin.

#pragma once

#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum xodk_runtime_thread_priority {
    XODK_RUNTIME_THREAD_PRIORITY_IDLE = -15,
    XODK_RUNTIME_THREAD_PRIORITY_LOWEST = -2,
    XODK_RUNTIME_THREAD_PRIORITY_BELOW_NORMAL = -1,
    XODK_RUNTIME_THREAD_PRIORITY_NORMAL = 0,
    XODK_RUNTIME_THREAD_PRIORITY_ABOVE_NORMAL = 1,
    XODK_RUNTIME_THREAD_PRIORITY_HIGHEST = 2,
    XODK_RUNTIME_THREAD_PRIORITY_TIME_CRITICAL = 15,
} xodk_runtime_thread_priority;

// Sets the priority of the thread that calls it (a thrd_create thread sets its own when it starts).
bool xodk_runtime_set_current_thread_priority(xodk_runtime_thread_priority priority);

#ifdef __cplusplus
}
#endif
