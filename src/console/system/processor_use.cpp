// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// How busy the CPU is, from the kernel's own bookkeeping: at each clock tick (1 ms) the kernel adds one to the running
// thread's KernelTime, the idle thread's too, and KeTickCount counts the ticks. The idle thread is in the processor
// block (fs:[0x20]) at offset 8, as in every Windows NT kernel of the console's time.

#include <xodk/console/system.hpp>
#include "runtime/kernel/kernel.h"

namespace xodk::console::system {

namespace {

constexpr uint32_t PROCESSOR_BLOCK_IN_CONTROL_REGION = 0x20;
constexpr uint32_t IDLE_THREAD_IN_PROCESSOR_BLOCK = 0x08;

const volatile KTHREAD *IdleThread()
{
    uintptr_t processorBlock;
    __asm__ __volatile__("movl %%fs:%c1, %0" : "=r"(processorBlock) : "i"(PROCESSOR_BLOCK_IN_CONTROL_REGION));
    return *reinterpret_cast<KTHREAD *const *>(processorBlock + IDLE_THREAD_IN_PROCESSOR_BLOCK);
}

}  // namespace

ProcessorTimes GetProcessorTimes()
{
    return ProcessorTimes{KeTickCount, IdleThread()->KernelTime};
}

float GetProcessorUse(const ProcessorTimes &earlier, const ProcessorTimes &later)
{
    uint32_t elapsed = later.elapsedMilliseconds - earlier.elapsedMilliseconds;
    uint32_t idle = later.idleMilliseconds - earlier.idleMilliseconds;
    if (elapsed == 0 || idle >= elapsed)
        return 0.0f;
    return 100.0f * static_cast<float>(elapsed - idle) / static_cast<float>(elapsed);
}

}  // namespace xodk::console::system
