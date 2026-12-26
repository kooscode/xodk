// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/graphics/gl/frame_statistics.hpp>: frame, CPU and GPU time (split into passes), draws, push
// buffer waits and free memory, reported every few seconds. Each function calls its C++ twin.

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xodk_gl_frame_statistics xodk_gl_frame_statistics;

// The most pass names a report holds, and the most BeginPass calls a frame is measured in (a name used twice is two).
#define XODK_GL_MAX_FRAME_PASSES 32
#define XODK_GL_MAX_PASS_CALLS 32

typedef struct xodk_gl_pass_report {
    const char *name;
    uint32_t frames;
    float average_milliseconds;
    float longest_milliseconds;
} xodk_gl_pass_report;

typedef struct xodk_gl_frame_statistics_settings {
    float report_seconds;
    bool print_to_debug_output;
    FILE *file;
    const char *name;
    bool measure_gpu;
    float slow_frame_milliseconds;
} xodk_gl_frame_statistics_settings;

typedef struct xodk_gl_frame_report {
    uint32_t frames;
    float seconds;
    float frames_per_second;
    float average_frame_milliseconds;
    float longest_frame_milliseconds;
    float average_cpu_milliseconds;
    float longest_cpu_milliseconds;
    uint32_t gpu_frames;
    float average_gpu_milliseconds;
    float longest_gpu_milliseconds;
    float draws_per_frame;
    float push_buffer_waits_per_frame;
    float push_buffer_wait_milliseconds;
    float staging_waits_per_frame;
    float staging_wait_milliseconds;
    uint32_t free_memory_bytes;
    uint32_t gpu_heap_used_bytes;
    uint32_t gpu_heap_reserved_bytes;
    float average_untimed_gpu_milliseconds;
    uint32_t pass_count;
    xodk_gl_pass_report passes[XODK_GL_MAX_FRAME_PASSES];
} xodk_gl_frame_report;

// A report every 5 seconds to the debug output, no file, named "frames", GPU time measured.
xodk_gl_frame_statistics_settings xodk_gl_default_frame_statistics_settings(void);
// settings null takes the defaults; null when there is no memory.
xodk_gl_frame_statistics *xodk_gl_create_frame_statistics(const xodk_gl_frame_statistics_settings *settings);
void xodk_gl_destroy_frame_statistics(xodk_gl_frame_statistics *statistics);
void xodk_gl_begin_frame(xodk_gl_frame_statistics *statistics);
// name: a string literal (it must outlive the statistics).
void xodk_gl_begin_pass(xodk_gl_frame_statistics *statistics, const char *name);
void xodk_gl_end_pass(xodk_gl_frame_statistics *statistics);
// True when it made a report.
bool xodk_gl_end_frame(xodk_gl_frame_statistics *statistics);
xodk_gl_frame_report xodk_gl_get_last_frame_report(const xodk_gl_frame_statistics *statistics);
size_t xodk_gl_format_frame_report(const xodk_gl_frame_report *report, const char *name, char *text, size_t size);

#ifdef __cplusplus
}
#endif
