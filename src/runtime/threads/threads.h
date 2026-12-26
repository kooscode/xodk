// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/runtime/threads.hpp>: thread priorities and the threads' stacks. Each function calls its C++
// twin.

#pragma once

#include <stddef.h>
#include <stdint.h>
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

#define XODK_RUNTIME_MAX_THREAD_NAME_BYTES 28
#define XODK_RUNTIME_MAX_TRACKED_THREADS 48

// A thread's stack: its size and the most of it that has been in use. A stack that overflows stops the console
// without a bug check.
typedef struct xodk_runtime_stack_use {
    uint32_t thread_id;
    size_t stack_bytes;
    size_t used_bytes;
    bool is_whole_life;  // counted from the thread's start; false: from the first time the thread was asked about
    char name[XODK_RUNTIME_MAX_THREAD_NAME_BYTES];
} xodk_runtime_stack_use;

// The calling thread's stack.
void xodk_runtime_get_current_stack_use(xodk_runtime_stack_use *use);

// The stacks of the threads that run and, last, the stack the kernel runs every DPC on (thread_id 0, named "DPC"),
// capacity at most; returns how many were written.
size_t xodk_runtime_get_stack_uses(xodk_runtime_stack_use *uses, size_t capacity);

// Names the calling thread (at most 27 bytes are kept).
void xodk_runtime_name_current_thread(const char *name);

#ifdef __cplusplus
}
#endif
