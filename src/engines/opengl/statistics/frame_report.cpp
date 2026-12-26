// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The frame statistics' reports (frame_period.h, FormatFrameReport): sums of the passes, averages of a period's sums,
// and the report's line. No GL: tests/gl_text_statistics_host runs it on the build machine.

#include "engines/opengl/statistics/frame_period.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace xodk::graphics::gl {

namespace {

constexpr double BYTES_PER_MEGABYTE = 1024.0 * 1024.0;
constexpr double NANOSECONDS_PER_MILLISECOND = 1000000.0;

float Average(double sum, uint32_t count)
{
    return count != 0 ? static_cast<float>(sum / count) : 0.0f;
}

float Milliseconds(uint64_t nanoseconds)
{
    return static_cast<float>(static_cast<double>(nanoseconds) / NANOSECONDS_PER_MILLISECOND);
}

double Megabytes(uint32_t bytes)
{
    return static_cast<double>(bytes) / BYTES_PER_MEGABYTE;
}

// Appends "<separator><name> <milliseconds>" to the length characters in line (cut at size, counted as snprintf
// counts); returns the new length.
size_t AppendTime(char *line, size_t size, size_t length, const char *separator, const char *name, float milliseconds)
{
    if (length >= size)
        return length;
    int added = std::snprintf(line + length, size - length, "%s%s %.2f", separator, name, static_cast<double>(milliseconds));
    return added > 0 ? length + static_cast<size_t>(added) : length;
}

}  // namespace

// --- Passes

int FindPass(FramePeriod &period, const char *name)
{
    if (name == nullptr)
        return -1;
    for (int index = 0; index < period.passCount; index++) {
        if (std::strcmp(period.passes[index].name, name) == 0)
            return index;
    }
    if (period.passCount == MAX_FRAME_PASSES)
        return -1;
    period.passes[period.passCount].name = name;
    return period.passCount++;
}

void AddGpuFrame(FramePeriod &period, uint64_t frameNanoseconds, const int *passIndex, const uint64_t *passNanoseconds, int passes)
{
    period.gpuFrames++;
    period.gpuNanoseconds += frameNanoseconds;
    period.longestGpuNanoseconds = std::max(period.longestGpuNanoseconds, frameNanoseconds);
    // A pass that came twice in the frame is one pass of the frame: its times are summed before they count.
    uint64_t frameSums[MAX_FRAME_PASSES] = {};
    bool ran[MAX_FRAME_PASSES] = {};
    uint64_t timed = 0;
    for (int pass = 0; pass < passes; pass++) {
        int index = passIndex[pass];
        if (index < 0 || index >= period.passCount)
            continue;
        frameSums[index] += passNanoseconds[pass];
        ran[index] = true;
        timed += passNanoseconds[pass];
    }
    for (int index = 0; index < period.passCount; index++) {
        if (!ran[index])
            continue;
        PassPeriod &pass = period.passes[index];
        pass.frames++;
        pass.nanoseconds += frameSums[index];
        pass.longestNanoseconds = std::max(pass.longestNanoseconds, frameSums[index]);
    }
    period.untimedGpuNanoseconds += frameNanoseconds > timed ? frameNanoseconds - timed : 0;
}

FramePeriod KeepPassNames(const FramePeriod &period)
{
    FramePeriod next;
    next.passCount = period.passCount;
    for (int index = 0; index < period.passCount; index++)
        next.passes[index].name = period.passes[index].name;
    return next;
}

// --- Reports

#if defined(__clang__)
// LLVM 21.1.8's x86 instruction selection crashes on this function at -O2 with 32-pass reports.
__attribute__((optnone))
#endif
FrameReport MakeFrameReport(const FramePeriod &period, double seconds, uint32_t freeMemoryBytes, uint32_t gpuHeapUsedBytes, uint32_t gpuHeapReservedBytes)
{
    FrameReport report;
    std::memset(&report, 0, sizeof(report));
    report.frames = period.frames;
    report.seconds = static_cast<float>(seconds);
    report.framesPerSecond = seconds > 0.0 ? static_cast<float>(period.frames / seconds) : 0.0f;
    report.averageFrameMilliseconds = Average(period.frameMilliseconds, period.timedFrames);
    report.longestFrameMilliseconds = static_cast<float>(period.longestFrameMilliseconds);
    report.averageCpuMilliseconds = Average(period.cpuMilliseconds, period.frames);
    report.longestCpuMilliseconds = static_cast<float>(period.longestCpuMilliseconds);
    report.gpuFrames = period.gpuFrames;
    report.averageGpuMilliseconds = Average(static_cast<double>(period.gpuNanoseconds) / NANOSECONDS_PER_MILLISECOND, period.gpuFrames);
    report.longestGpuMilliseconds = Milliseconds(period.longestGpuNanoseconds);
    report.drawsPerFrame = Average(static_cast<double>(period.draws), period.frames);
    report.pushBufferWaitsPerFrame = Average(static_cast<double>(period.pushBufferWaits), period.frames);
    report.pushBufferWaitMilliseconds = Average(static_cast<double>(period.pushBufferWaitCycles) / CPU_CYCLES_PER_MILLISECOND, period.frames);
    report.stagingWaitsPerFrame = Average(static_cast<double>(period.stagingWaits), period.frames);
    report.stagingWaitMilliseconds = Average(static_cast<double>(period.stagingWaitCycles) / CPU_CYCLES_PER_MILLISECOND, period.frames);
    report.freeMemoryBytes = freeMemoryBytes;
    report.gpuHeapUsedBytes = gpuHeapUsedBytes;
    report.gpuHeapReservedBytes = gpuHeapReservedBytes;
    report.averageUntimedGpuMilliseconds = Average(static_cast<double>(period.untimedGpuNanoseconds) / NANOSECONDS_PER_MILLISECOND, period.gpuFrames);
    report.passCount = static_cast<uint32_t>(period.passCount);
    // Bounded by passCount: LLVM 21.1.8 crashes compiling a loop over the whole MAX_FRAME_PASSES array for the
    // Pentium III at -O2 (in x86 instruction selection). The unused entries stay 0 from the memset.
    for (int index = 0; index < period.passCount; index++) {
        const PassPeriod &pass = period.passes[index];
        PassReport &entry = report.passes[index];
        entry.name = pass.name;
        entry.frames = pass.frames;
        entry.averageMilliseconds = Average(static_cast<double>(pass.nanoseconds) / NANOSECONDS_PER_MILLISECOND, pass.frames);
        entry.longestMilliseconds = Milliseconds(pass.longestNanoseconds);
    }
    return report;
}

size_t FormatFrameReport(const FrameReport &report, const char *name, char *text, size_t size)
{
    // The GPU part: the frame, then each pass that ran and the untimed rest when a pass ran.
    char gpu[320] = "gpu -";
    if (report.gpuFrames != 0) {
        int start = std::snprintf(gpu, sizeof(gpu), "gpu %.2f ms (longest %.2f", static_cast<double>(report.averageGpuMilliseconds),
                                  static_cast<double>(report.longestGpuMilliseconds));
        size_t length = start > 0 ? static_cast<size_t>(start) : 0;
        bool anyPass = false;
        for (uint32_t index = 0; index < report.passCount && index < MAX_FRAME_PASSES; index++) {
            const PassReport &pass = report.passes[index];
            if (pass.frames == 0)
                continue;
            length = AppendTime(gpu, sizeof(gpu), length, anyPass ? ", " : "; ", pass.name, pass.averageMilliseconds);
            anyPass = true;
        }
        if (anyPass)
            length = AppendTime(gpu, sizeof(gpu), length, ", ", "untimed", report.averageUntimedGpuMilliseconds);
        if (length + 1 < sizeof(gpu)) {
            gpu[length] = ')';
            gpu[length + 1] = '\0';
        }
    }
    int length = std::snprintf(text, size,
                               "%s: %.1f fps, frame %.2f ms (longest %.2f), cpu %.2f ms (longest %.2f), %s, %.0f draws, push buffer waits %.1f (%.2f ms), "
                               "staging waits %.1f (%.2f ms), free memory %.1f MB, GPU heap %.1f of %.1f MB",
                               name != nullptr ? name : "frames", static_cast<double>(report.framesPerSecond),
                               static_cast<double>(report.averageFrameMilliseconds), static_cast<double>(report.longestFrameMilliseconds),
                               static_cast<double>(report.averageCpuMilliseconds), static_cast<double>(report.longestCpuMilliseconds), gpu,
                               static_cast<double>(report.drawsPerFrame), static_cast<double>(report.pushBufferWaitsPerFrame),
                               static_cast<double>(report.pushBufferWaitMilliseconds), static_cast<double>(report.stagingWaitsPerFrame),
                               static_cast<double>(report.stagingWaitMilliseconds), Megabytes(report.freeMemoryBytes),
                               Megabytes(report.gpuHeapUsedBytes), Megabytes(report.gpuHeapReservedBytes));
    return length > 0 ? static_cast<size_t>(length) : 0;
}

}  // namespace xodk::graphics::gl
