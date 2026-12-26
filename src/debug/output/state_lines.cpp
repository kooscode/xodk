// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The state lines of <xodk/debug/output.hpp>: a thread of their own writes the console's free memory, the C heap's
// use and each thread's stack use at a steady period, so that the last lines before a title stands still say where
// its memory and its stacks were. The lines are built in fixed buffers: nothing is allocated.

#include <xodk/debug/output.hpp>

#include <array>
#include <cstdio>
#include <malloc.h>
#include <xodk/runtime/memory.hpp>
#include <xodk/runtime/threads.hpp>
#include "runtime/kernel/kernel.h"
#include "runtime/win32/win32.h"

namespace xodk::debug::output {

namespace {

// The stack of the thread that writes the lines: its own line shows how much of it the writing takes.
constexpr SIZE_T WRITER_STACK_BYTES = 16 * 1024;
// A line of stacks is ended before it would pass this length.
constexpr size_t STACKS_LINE_BYTES = 400;

HANDLE writer = nullptr;
KEVENT stopping;
unsigned int periodSeconds = 0;
std::array<runtime::threads::StackUse, runtime::threads::MAX_TRACKED_THREADS> uses;

DWORD WINAPI WriteLines(LPVOID)
{
    runtime::threads::NameCurrentThread("state lines");
    LARGE_INTEGER period;
    period.QuadPart = -static_cast<LONGLONG>(periodSeconds) * 10'000'000;
    while (KeWaitForSingleObject(&stopping, Executive, KernelMode, FALSE, &period) == STATUS_TIMEOUT)
        PrintState();
    return 0;
}

}  // namespace

void PrintState()
{
    struct mallinfo heap = mallinfo();
    Print("state: %u KB of memory free; C heap %u KB in use, %u KB free in it\n",
          static_cast<unsigned>(runtime::memory::GetAvailableMemoryBytes() / 1024), static_cast<unsigned>(heap.uordblks) / 1024,
          static_cast<unsigned>(heap.fordblks) / 1024);
    // The table is shared with a writer thread that runs: the two do not print at once in practice, and a line
    // mixed from two readings is still a line of true figures.
    size_t count = runtime::threads::GetStackUses(uses);
    std::array<char, STACKS_LINE_BYTES + 64> line;
    size_t length = 0;
    for (size_t index = 0; index < count; index++) {
        const runtime::threads::StackUse &use = uses[index];
        int written = std::snprintf(line.data() + length, line.size() - length, "%s %s %u of %u%s",
                                    length == 0 ? "state: stacks (bytes used of size):" : ",", use.name[0] != '\0' ? use.name.data() : "unnamed",
                                    static_cast<unsigned>(use.usedBytes), static_cast<unsigned>(use.stackBytes),
                                    use.isWholeLife ? "" : " (since first seen)");
        if (written > 0)
            length += static_cast<size_t>(written);
        if (length >= STACKS_LINE_BYTES || index + 1 == count) {
            Print("%s\n", line.data());
            length = 0;
        }
    }
}

void StartStateLines(unsigned int seconds)
{
    StopStateLines();
    if (seconds == 0)
        return;
    periodSeconds = seconds;
    KeInitializeEvent(&stopping, NotificationEvent, FALSE);
    writer = CreateThread(nullptr, WRITER_STACK_BYTES, WriteLines, nullptr, 0, nullptr);
}

void StopStateLines()
{
    if (writer == nullptr)
        return;
    KeSetEvent(&stopping, IO_NO_INCREMENT, FALSE);
    WaitForSingleObject(writer, INFINITE);
    CloseHandle(writer);
    writer = nullptr;
}

}  // namespace xodk::debug::output
