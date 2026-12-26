// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profiler's frame capture in OpenGL (<xodk/profile/profile.hpp>, Settings::captureFrame): in the captured frame
// each draw's pixels are counted and a report written after it into the profiler's report slots (gpu.hpp
// PROFILE_REPORT_SLOTS), its time stamp marking when the GPU finished the draw; once the GPU has drawn the frame, each
// draw's time since the one before and its pixels go to the profiler (RecordDrawGpu) beside the draw's record.

#pragma once

#include <cstdint>

namespace xodk::graphics::gl {

struct Context;

// Before a draw call: in a captured frame (and no occlusion query of the title's counting, which the capture's own
// counting would disturb), the frame's first report and the pixel count started for the draw. Draws left unmeasured
// by the title's query, the report slots or a previous frame still being read are counted by cause.
void BeginCapturedDraw(Context &context);

// After the draw call, with its DRAW event (profile::RecordDraw): the report after it; with profile::NO_EVENT (the
// call drew nothing), the count stops and nothing is recorded.
void EndCapturedDraw(Context &context, uint32_t drawEvent);

// At the swap: a captured frame's reports are fenced; earlier ones that arrived are read and recorded.
void FinishCapturedFrame(Context &context);

}  // namespace xodk::graphics::gl
