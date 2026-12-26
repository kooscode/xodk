// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the frame statistics sum between two reports, and the report made of it (frame_report.cpp): plain arithmetic
// without the GL, so that tests/gl_text_statistics_host checks it on the build machine.

#pragma once

#include <cstdint>
#include <xodk/graphics/gl/frame_statistics.hpp>

namespace xodk::graphics::gl {

// The processor's clock: the push buffer's wait cycles in milliseconds (a 733 MHz Pentium III).
inline constexpr double CPU_CYCLES_PER_MILLISECOND = 733333.0;

// One named pass's sums over the measured frames it ran in.
struct PassPeriod {
    const char *name = nullptr;
    uint32_t frames = 0;
    uint64_t nanoseconds = 0;
    uint64_t longestNanoseconds = 0;
};

// One period's sums and longest values. Frame times are counted from the second frame on (a frame time needs the
// BeginFrame before it). The pass names stay from one period to the next (KeepPassNames), so their order on the line
// does not change.
struct FramePeriod {
    uint32_t frames = 0;
    uint32_t timedFrames = 0;
    double frameMilliseconds = 0.0;
    double longestFrameMilliseconds = 0.0;
    double cpuMilliseconds = 0.0;
    double longestCpuMilliseconds = 0.0;
    uint32_t gpuFrames = 0;
    uint64_t gpuNanoseconds = 0;
    uint64_t longestGpuNanoseconds = 0;
    uint64_t untimedGpuNanoseconds = 0;
    uint64_t draws = 0;
    uint64_t pushBufferWaits = 0;
    uint64_t pushBufferWaitCycles = 0;
    uint64_t stagingWaits = 0;
    uint64_t stagingWaitCycles = 0;
    int passCount = 0;
    PassPeriod passes[MAX_FRAME_PASSES];
};

// The entry of passes named name (the same text), added when it is new; -1 when every entry has another name.
[[nodiscard]] int FindPass(FramePeriod &period, const char *name);

// One measured frame: its GPU time, and the GPU time of each of its passes (passNanoseconds[index] for the entry
// passIndex[index], the same entry more than once adding up).
void AddGpuFrame(FramePeriod &period, uint64_t frameNanoseconds, const int *passIndex, const uint64_t *passNanoseconds, int passes);

// A new period with the pass names of period and no sums.
[[nodiscard]] FramePeriod KeepPassNames(const FramePeriod &period);

// The report of a period seconds long, with the memory figures as read at its end.
[[nodiscard]] FrameReport MakeFrameReport(const FramePeriod &period, double seconds, uint32_t freeMemoryBytes, uint32_t gpuHeapUsedBytes,
                                          uint32_t gpuHeapReservedBytes);

}  // namespace xodk::graphics::gl
