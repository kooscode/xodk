// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/debug/output.hpp>: text for the debugger, safe to print anywhere.

#pragma once

#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XODK_DEBUG_OUTPUT_LINE_BYTES 512

void xodk_debug_output_print(const char *format, ...) __attribute__((format(printf, 1, 2)));
void xodk_debug_output_print_arguments(const char *format, va_list arguments) __attribute__((format(printf, 1, 0)));

// State lines: every seconds, free memory, the C heap's use and each thread's stack use, each line starting "state: ".
// 0 seconds stops them.
void xodk_debug_output_start_state_lines(unsigned int seconds);
void xodk_debug_output_stop_state_lines(void);
// The same lines once, now.
void xodk_debug_output_print_state(void);

#ifdef __cplusplus
}
#endif
