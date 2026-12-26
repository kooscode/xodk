// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Reports (<xodk/graphics/gpu.hpp>): the slots NV097_GET_REPORT writes the 3D engine's pixel count into (a title's, then
// the profiler's), uncached pages the report DMA object covers (start_and_stop.cpp binds it as the 3D class's report
// object). A slot is 16 bytes: a 64-bit time stamp, the count, a word the GPU writes 0 into (nxdk_pgraph_tests' zpass
// tests). The GPU never writes a time stamp of 0, so 0 marks a slot not written yet. And the GPU's timer, PTIMER
// (envytools' PTIMER page: TIME_0 holds the low 32 bits, TIME_1 the high ones).

#include "graphics/gpu/driver.h"

namespace xodk::graphics::gpu {

namespace {

volatile uint32_t *SlotWords(uint32_t slot)
{
    return driver.reportBuffer + ReportOffset(slot) / 4;
}

}  // namespace

uint32_t ReportOffset(uint32_t slot)
{
    return (slot % (REPORT_SLOTS + PROFILE_REPORT_SLOTS)) * REPORT_SLOT_BYTES;
}

void ClearReport(uint32_t slot)
{
    if (driver.reportBuffer == nullptr)
        return;
    volatile uint32_t *words = SlotWords(slot);
    for (int word = 0; word < 4; word++)
        words[word] = 0;
}

bool IsReportWritten(uint32_t slot)
{
    if (driver.reportBuffer == nullptr)
        return true;
    volatile uint32_t *words = SlotWords(slot);
    return words[0] != 0 || words[1] != 0;
}

uint32_t ReadReport(uint32_t slot)
{
    if (driver.reportBuffer == nullptr)
        return 0;
    // The count is the slot's third word, after the time stamp.
    return SlotWords(slot)[2];
}

uint64_t ReadReportTime(uint32_t slot)
{
    if (driver.reportBuffer == nullptr)
        return 0;
    volatile uint32_t *words = SlotWords(slot);
    return (static_cast<uint64_t>(words[1]) << 32) | words[0];
}

uint64_t GetGpuTime()
{
    // The two halves are separate registers: the high one is read again until the low one was read between two equal
    // readings of it, so a carry between the reads is never mixed in.
    uint32_t high = Register32(NV_PTIMER_TIME_1);
    for (;;) {
        uint32_t low = Register32(NV_PTIMER_TIME_0);
        uint32_t highAgain = Register32(NV_PTIMER_TIME_1);
        if (highAgain == high)
            return (static_cast<uint64_t>(high) << 32) | low;
        high = highAgain;
    }
}

}  // namespace xodk::graphics::gpu
