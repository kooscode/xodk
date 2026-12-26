// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Frame statistics for any title: frame time, CPU time and GPU time a frame (split into the title's passes), draws,
// push buffer waits and free memory, reported as one line every few seconds to the debug output and to a file the
// title gives (a log on E: for runs without a debugger). The C API is <xodk/graphics/gl/frame_statistics.h>.
//
//     gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 5.0f});
//     for (;;) {
//         gl::BeginFrame(statistics);
//         gl::BeginPass(statistics, "floor");
//         ... the floor's draws ...
//         gl::BeginPass(statistics, "glow");
//         ... the glow's draws ...
//         gl::EndPass(statistics);
//         ... the rest of the frame ...
//         gl::EndFrame(statistics);
//         gl::SwapBuffers();
//     }
//
// prints every five seconds:
//
//     frames: 60.0 fps, frame 16.67 ms (longest 17.20), cpu 5.12 ms (longest 7.80), gpu 9.40 ms (longest 11.02;
//     floor 3.50, glow 1.20, untimed 4.70), 212 draws, push buffer waits 0.0 (0.00 ms), staging waits 0.0 (0.00 ms),
//     free memory 38.4 MB, GPU heap 9.1 of 11.0 MB
//
// (on one line). GPU times come from GL_TIMESTAMP queries (glQueryCounter) at BeginFrame, at EndFrame and at each
// pass's start and end, with an OpenGL context current. They are read two or three frames later, once the GPU has
// written them, so measuring never waits for the GPU; a title's own timer queries may run at the same time. "untimed"
// is the frame's GPU time outside every pass. xemu writes no GPU times: there the line says "gpu -". Titles without
// OpenGL (SDL's renderer, the GPU API) get the rest of the line.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace xodk::graphics::gl {

// The statistics being gathered (CreateFrameStatistics).
struct FrameStatistics;

// The most pass names a report holds (a name that comes again in a frame adds to its pass).
inline constexpr int MAX_FRAME_PASSES = 32;
// The most BeginPass calls a frame is measured in (a name used twice is two calls).
inline constexpr int MAX_PASS_CALLS = 32;

struct FrameStatisticsSettings {
    float reportSeconds = 5.0f;       // a report at the first EndFrame this long after the last one
    bool printToDebugOutput = true;   // each report's line to the debug output
    std::FILE *file = nullptr;        // and to this file (opened by the title, flushed after each line); null: none
    const char *name = "frames";      // the line's first word; the text must outlive the statistics (a string literal)
    bool measureGpu = true;           // GL_TIMESTAMP queries at each frame's and each pass's start and end
    // A frame longer than this (from its BeginFrame to the next) gets a line of its own: its time, CPU time, draws and
    // waits, then its GPU time and passes when the GPU has written them (two or three frames later). Averages hide a
    // spike every few frames or a stall of seconds; this line names the frame. 0: off.
    float slowFrameMilliseconds = 0.0f;
};

// One pass's GPU time in a report.
struct PassReport {
    const char *name;                  // BeginPass's name
    uint32_t frames;                   // the measured frames it ran in (0: none in this period)
    float averageMilliseconds;         // its GPU time, averaged over those frames
    float longestMilliseconds;
};

// One report: the frames between two reports.
struct FrameReport {
    uint32_t frames;                   // frames ended (EndFrame) in the period
    float seconds;                     // the period's length
    float framesPerSecond;
    float averageFrameMilliseconds;    // from one BeginFrame to the next
    float longestFrameMilliseconds;
    float averageCpuMilliseconds;      // from BeginFrame to EndFrame: the frame's work on the CPU
    float longestCpuMilliseconds;
    uint32_t gpuFrames;                // frames whose GPU time was read (0: none, as in xemu)
    float averageGpuMilliseconds;      // of those frames: the GPU's time for the draws between BeginFrame and EndFrame
    float longestGpuMilliseconds;
    float drawsPerFrame;               // the GL's draws (GetDrawCount)
    float pushBufferWaitsPerFrame;     // the CPU's waits for room in the push buffer (gpu::GetPushBufferStatistics)
    float pushBufferWaitMilliseconds;  // their time, a frame
    float stagingWaitsPerFrame;        // the draws' waits for room in the staging ring (GetStagingStatistics)
    float stagingWaitMilliseconds;     // their time, a frame
    uint32_t freeMemoryBytes;          // the console's free memory at the report (runtime::memory::GetAvailableMemoryBytes)
    uint32_t gpuHeapUsedBytes;         // the GPU heap's use and size at the report (gpu::GetMemoryStatistics)
    uint32_t gpuHeapReservedBytes;
    float averageUntimedGpuMilliseconds;  // of the measured frames: the GPU time outside every pass
    uint32_t passCount;                // the entries of passes used, in the order their names first came
    PassReport passes[MAX_FRAME_PASSES];
};

// Starts gathering; the first period starts at the first BeginFrame. Null when there is no memory.
[[nodiscard]] FrameStatistics *CreateFrameStatistics(const FrameStatisticsSettings &settings = {});

// Frees the statistics and their timer queries (with the context they were made in current, else only the memory).
void DestroyFrameStatistics(FrameStatistics *statistics);

// The frame starts: its CPU time and its GPU time begin. Call it at the top of the frame, before its draws.
void BeginFrame(FrameStatistics *statistics);

// A pass starts: the GPU time of the draws from here to EndPass, the next BeginPass or EndFrame goes to name (a string
// literal: the text must outlive the statistics). A name that comes again in a frame adds to its pass. Outside
// BeginFrame and EndFrame it does nothing. Up to MAX_FRAME_PASSES names and MAX_PASS_CALLS calls a frame are timed; a
// pass past either counts as untimed, and the first one dropped is said once in the debug output.
void BeginPass(FrameStatistics *statistics, const char *name);

// The pass BeginPass started ends; what follows is untimed until the next BeginPass.
void EndPass(FrameStatistics *statistics);

// The frame's work is done: its CPU time, its GPU time and an open pass end, and the GPU times written meanwhile are
// read. Call it before swapping. When the period has passed, makes a report, prints it as the settings say and returns
// true.
bool EndFrame(FrameStatistics *statistics);

// The last report (all 0 before the first).
[[nodiscard]] FrameReport GetLastFrameReport(const FrameStatistics *statistics);

// Writes report as one line (without a line break) into text, starting with name; returns the line's length (as
// snprintf: more than size - 1 when it was cut).
size_t FormatFrameReport(const FrameReport &report, const char *name, char *text, size_t size);

}  // namespace xodk::graphics::gl
