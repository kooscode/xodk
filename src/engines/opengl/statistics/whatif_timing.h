// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The what-if run's own GPU frame time (profile.hpp): while a what-if run is on (profile::WhatIfEpoch() != 0) and the
// profiler records, two GL_TIMESTAMP queries at each swap measure the GPU time between swaps for the frame, and a
// GPU_FRAME event named "what-if" goes into the recorder's frame summary ring when the title does not run
// FrameStatistics itself. xemu's fixed time stamp gives no time (0), as with FrameStatistics.

#pragma once

namespace xodk::graphics::gl {

struct Context;

// Called at each swap after profile::EndFrame.
void NoteWhatIfSwap(Context &context);

}  // namespace xodk::graphics::gl
