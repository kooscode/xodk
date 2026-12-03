// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/console/system.hpp>: the running kernel's version and its exports, the temperatures, the CPU's use. Each function calls its C++ twin.

#pragma once

#ifndef __cplusplus
#include <stdbool.h>
#endif
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// A kernel version (xodk::console::system::KernelVersion).
typedef struct xodk_console_kernel_version {
    uint16_t major;
    uint16_t minor;
    uint16_t build;
    uint16_t qfe;
} xodk_console_kernel_version;

xodk_console_kernel_version xodk_console_get_kernel_version(void);
// Writes "major.minor.build.qfe" and a terminator into text (size bytes; 24 always fit); returns its length.
size_t xodk_console_format_kernel_version(const xodk_console_kernel_version *version, char *text, size_t size);
void *xodk_console_find_kernel_export(uint32_t ordinal);

// The temperatures in whole degrees Celsius (xodk::console::system::Temperatures).
typedef struct xodk_console_temperatures {
    int cpu;
    int board;
} xodk_console_temperatures;

// Fills temperatures and returns true, or returns false when no sensor answers.
bool xodk_console_get_temperatures(xodk_console_temperatures *temperatures);

// Milliseconds since boot and those spent idle (xodk::console::system::ProcessorTimes).
typedef struct xodk_console_processor_times {
    uint32_t elapsedMilliseconds;
    uint32_t idleMilliseconds;
} xodk_console_processor_times;

xodk_console_processor_times xodk_console_get_processor_times(void);
// The CPU's use between two readings, in percent.
float xodk_console_get_processor_use(const xodk_console_processor_times *earlier, const xodk_console_processor_times *later);

#ifdef __cplusplus
}
#endif
