// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The what-if run's own GPU frame time (whatif_timing.h): four slots of two GL_TIMESTAMP queries (the frame's start,
// issued at the end of the swap before it, and its end, issued at the swap that ends it), read once the GPU has written
// them and never waited for. A GPU_FRAME event ("what-if", the frame's profiler number in extra) updates the frame
// summary ring like FrameStatistics' own events.

#include "engines/opengl/statistics/whatif_timing.h"

#include "engines/opengl/state/state.h"
#include <GL/gl.h>
#include <GL/glext.h>
#include <cstdint>
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

constexpr int TIMING_SLOTS = 4;

// Reads a pending slot once both stamps arrived; writes its GPU_FRAME event when it belongs to the recording now on.
void CollectSlot(WhatIfTiming &timing, int index)
{
    if (!timing.pending[index])
        return;
    GLuint available[2] = {GL_FALSE, GL_FALSE};
    for (int stamp = 0; stamp < 2; stamp++)
        glGetQueryObjectuiv(timing.stamps[index][stamp], GL_QUERY_RESULT_AVAILABLE, &available[stamp]);
    if (available[0] != GL_TRUE || available[1] != GL_TRUE)
        return;
    GLuint64 times[2] = {};
    for (int stamp = 0; stamp < 2; stamp++)
        glGetQueryObjectui64v(timing.stamps[index][stamp], GL_QUERY_RESULT, &times[stamp]);
    timing.pending[index] = false;
    if (times[1] > times[0] && timing.epoch[index] != 0 && timing.epoch[index] == profile::RecordingEpoch() && profile::IsRecording()) {
        profile::detail::Write(profile::EventType::GPU_FRAME, "what-if", static_cast<int64_t>(times[1] - times[0]),
                               timing.frame[index]);
    }
}

}  // namespace

void NoteWhatIfSwap(Context &context)
{
    WhatIfTiming &timing = context.whatIfTiming;
    if (!profile::IsRecording()) {
        // A frame in flight has no recording to land in; its results are collected and dropped by the next recording.
        timing.activeSlot = -1;
        return;
    }
    if (!timing.generated) {
        GLuint names[TIMING_SLOTS * 2] = {};
        glGenQueries(TIMING_SLOTS * 2, names);
        for (int slot = 0; slot < TIMING_SLOTS; slot++) {
            timing.stamps[slot][0] = names[slot * 2];
            timing.stamps[slot][1] = names[slot * 2 + 1];
        }
        timing.generated = true;
    }
    for (int slot = 0; slot < TIMING_SLOTS; slot++)
        CollectSlot(timing, slot);
    // A title running FrameStatistics writes GPU_FRAME events for its own frames.
    if (context.frameStatistics != nullptr || profile::WhatIfEpoch() == 0) {
        timing.activeSlot = -1;
        return;
    }
    uint32_t epoch = profile::RecordingEpoch();
    // The frame that just ended gets its end stamp and waits to be read.
    if (timing.activeSlot >= 0) {
        int slot = timing.activeSlot;
        timing.activeSlot = -1;
        glQueryCounter(timing.stamps[slot][1], GL_TIMESTAMP);
        timing.pending[slot] = true;
        timing.frame[slot] = timing.pendingFrame;
        timing.epoch[slot] = epoch;
    }
    // The start stamp for the frame that draws next (the profiler's next frame number). A slot still waiting for the
    // GPU four frames on leaves this frame unmeasured rather than waiting for it.
    int slot = timing.nextSlot;
    if (timing.pending[slot]) {
        CollectSlot(timing, slot);
        if (timing.pending[slot])
            return;
    }
    uint64_t nextFrame = profile::GetStatistics().frames + 1;
    glQueryCounter(timing.stamps[slot][0], GL_TIMESTAMP);
    timing.activeSlot = slot;
    timing.pendingFrame = static_cast<uint16_t>(nextFrame);
    timing.nextSlot = (slot + 1) % TIMING_SLOTS;
}

}  // namespace xodk::graphics::gl
