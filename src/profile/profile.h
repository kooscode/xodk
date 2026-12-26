// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/profile/profile.hpp>: the profiler's recorder. Names are string literals.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XODK_PROFILE_DEFAULT_RING_BYTES (2 * 1024 * 1024)

typedef enum xodk_profile_start_result {
    XODK_PROFILE_START_SUCCESS,
    XODK_PROFILE_START_ALREADY_RECORDING,
    XODK_PROFILE_START_OUT_OF_MEMORY,
} xodk_profile_start_result;

// ring_bytes 0: the default ring.
xodk_profile_start_result xodk_profile_start(size_t ring_bytes);
const char *xodk_profile_describe_start_result(xodk_profile_start_result result);
void xodk_profile_stop(void);
void xodk_profile_set_frame_trigger(uint32_t milliseconds, uint32_t frames_after);
void xodk_profile_freeze(void);
bool xodk_profile_is_recording(void);
void xodk_profile_begin_scope(const char *name);
void xodk_profile_end_scope(const char *name);
void xodk_profile_mark(const char *name, int64_t value);
void xodk_profile_count(const char *name, int64_t value);
void xodk_profile_end_frame(void);
void xodk_profile_snapshot(void);
void xodk_profile_name_thread(const char *name);

#ifdef __cplusplus
}
#endif
