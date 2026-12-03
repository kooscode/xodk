// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Thread priorities for threads made with std::thread or C11's thrd_create: the console runs one CPU, and a thread
// that must keep up (audio, the network, decoding) is raised above the drawing thread, background work lowered below it.
// SDL's threads use SDL_SetCurrentThreadPriority. Each thread's stack size is set for the whole title
// (XODK_THREAD_STACK_SIZE in its Makefile). The C API is <xodk/runtime/threads.h>.

#pragma once

#include <cstdint>
#include <thread>

namespace xodk::runtime::threads {

// A thread's priority relative to the title's normal one, as Win32 names them. TIME_CRITICAL runs before everything but
// the kernel's own work; IDLE only when nothing else would.
enum class Priority : int32_t {
    IDLE = -15,
    LOWEST = -2,
    BELOW_NORMAL = -1,
    NORMAL = 0,
    ABOVE_NORMAL = 1,
    HIGHEST = 2,
    TIME_CRITICAL = 15,
};

// Sets the priority of the thread whose handle this is (std::thread::native_handle()). False when it is not a thread.
[[nodiscard]] bool SetPriority(std::thread::native_handle_type thread, Priority priority);

// Sets the priority of the thread that calls it.
[[nodiscard]] bool SetCurrentThreadPriority(Priority priority);

}  // namespace xodk::runtime::threads
