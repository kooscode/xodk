// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Thread priorities for threads made with std::thread or C11's thrd_create: the console runs one CPU, and a thread
// that must keep up (audio, the network, decoding) is raised above the drawing thread, background work lowered below it.
// SDL's threads use SDL_SetCurrentThreadPriority. Each thread's stack size is set for the whole title
// (XODK_THREAD_STACK_SIZE in its Makefile), and GetStackUses says how much of it each thread has used. The C API is
// <xodk/runtime/threads.h>.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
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

// --- Stacks
//
// A thread's stack has its whole size from the thread's start and does not grow; interrupts run on the stack of the
// thread they interrupt. A stack that overflows stops the console without a bug check: a title that sees one thread
// near its size gives its threads more (XODK_THREAD_STACK_SIZE, xodk_main_thread_stack_size, or the size a thread is
// made with).

inline constexpr size_t MAX_THREAD_NAME_BYTES = 28;  // with the terminating zero
inline constexpr size_t MAX_TRACKED_THREADS = 48;

struct StackUse {
    uint32_t threadId;   // as GetCurrentThreadId and std::thread::id give it
    size_t stackBytes;   // the stack's size
    size_t usedBytes;    // the most of it that has been in use, the thread's TLS block at its top included
    bool isWholeLife;    // counted from the thread's start; false: from the first time the thread was asked about
    std::array<char, MAX_THREAD_NAME_BYTES> name;  // as NameCurrentThread gave it, else empty
};

// The calling thread's stack. A thread the SDK did not start (none of std::thread, thrd_create, SDL's or
// CreateThread) is counted from this first call on. No allocation; reading a deep unused stack takes a fraction of a
// millisecond.
[[nodiscard]] StackUse GetCurrentStackUse();

// The name of the entry GetStackUses gives last: the stack the kernel runs every DPC on (the network card's, the
// audio processor's, USB's, the GPU's and the timers'), and every interrupt that arrives meanwhile. It is no thread's
// (threadId 0), is counted from the title's start, and is missing on a kernel whose processor block names none.
inline constexpr char DPC_STACK_NAME[] = "DPC";

// The stacks of the threads that run: the main thread, the SDK's own (the network's, SDL's audio and its others, the
// video player's) and the title's, MAX_TRACKED_THREADS at most, and then the DPC stack. Returns how many were
// written.
[[nodiscard]] size_t GetStackUses(std::span<StackUse> uses);

// Names the calling thread for GetStackUses and the state lines (<xodk/debug/output.hpp>); at most 27 bytes are
// kept. profile::NameThread names it here as well, and the SDK names its own threads.
void NameCurrentThread(const char *name);

}  // namespace xodk::runtime::threads
