// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// <utime.h>: picolibc's struct utimbuf, plus the utime function its header leaves to the system (src/runtime/c/files.cpp).
#pragma once

#include_next <utime.h>

#ifdef __cplusplus
extern "C" {
#endif

// Sets path's last access and last write times; times null: both become the time now.
int utime(const char *path, const struct utimbuf *times);

#ifdef __cplusplus
}
#endif
