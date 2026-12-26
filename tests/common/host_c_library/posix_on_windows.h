// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The POSIX calls the SDK's sources make that MinGW's C library leaves out, for the host tests on Windows (included
// ahead of every source there by `make host_tests`). On the console picolibc has them, on Linux and macOS the system.
#ifndef XODK_HOST_TESTS_WINDOWS_H
#define XODK_HOST_TESTS_WINDOWS_H

#include <io.h>
#include <stdlib.h>
#include <time.h>

// NTFS's longest file name.
#define _PC_NAME_MAX 4
static inline long pathconf(const char *path, int name)
{
    (void)path;
    return name == _PC_NAME_MAX ? 255 : -1;
}

static inline int fsync(int descriptor)
{
    return _commit(descriptor);
}

static inline struct tm *localtime_r(const time_t *time, struct tm *local)
{
    return localtime_s(local, time) == 0 ? local : NULL;
}

#endif
