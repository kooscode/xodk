// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the title folder's files share, beside the public API (<xodk/title/title.hpp>).

#pragma once

#include <cstddef>
#include "runtime/kernel/kernel.h"

namespace xodk::title {

// The launch data page is one page of contiguous memory that survives a quick reboot.
inline constexpr size_t LAUNCH_PAGE_BYTES = 0x1000;

static_assert(sizeof(LAUNCH_DATA_PAGE) == LAUNCH_PAGE_BYTES);
static_assert(offsetof(LAUNCH_DATA_PAGE, LaunchData) == LAUNCH_PAGE_BYTES - 3072);

// The kernel's launch data page, allocated (and marked as started by the dashboard) when the title was started without
// one. Null when no memory is left.
[[nodiscard]] PLAUNCH_DATA_PAGE GetLaunchPage();

// Converts path to a kernel path in kernelPath (size bytes), with '\' separators. Takes, besides kernel paths
// ("\Device\..."), which are kept:
//   C:\folder\file          a drive path
//   \\.\C:\folder\file      a Win32 device path
//   \??\C:\folder\file      a kernel drive path
//   .\folder\file, \folder\file, folder\file
//                           relative to the running title's folder
// Forward slashes work as separators everywhere.
[[nodiscard]] bool ConvertToKernelPath(const char *path, char *kernelPath, size_t size);

// Whether a file exists at kernelPath.
[[nodiscard]] bool FileExists(const char *kernelPath);

}  // namespace xodk::title
