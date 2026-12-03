// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Thread priorities on the Win32 subset's SetThreadPriority, which turns them into the kernel's base priority
// increments.

#include <xodk/runtime/threads.hpp>
#include "runtime/win32/win32.h"

namespace xodk::runtime::threads {

static_assert(static_cast<int>(Priority::IDLE) == THREAD_PRIORITY_IDLE);
static_assert(static_cast<int>(Priority::LOWEST) == THREAD_PRIORITY_LOWEST);
static_assert(static_cast<int>(Priority::BELOW_NORMAL) == THREAD_PRIORITY_BELOW_NORMAL);
static_assert(static_cast<int>(Priority::NORMAL) == THREAD_PRIORITY_NORMAL);
static_assert(static_cast<int>(Priority::ABOVE_NORMAL) == THREAD_PRIORITY_ABOVE_NORMAL);
static_assert(static_cast<int>(Priority::HIGHEST) == THREAD_PRIORITY_HIGHEST);
static_assert(static_cast<int>(Priority::TIME_CRITICAL) == THREAD_PRIORITY_TIME_CRITICAL);

bool SetPriority(std::thread::native_handle_type thread, Priority priority)
{
    return SetThreadPriority(static_cast<HANDLE>(thread), static_cast<int>(priority)) != FALSE;
}

bool SetCurrentThreadPriority(Priority priority)
{
    return SetThreadPriority(GetCurrentThread(), static_cast<int>(priority)) != FALSE;
}

}  // namespace xodk::runtime::threads
