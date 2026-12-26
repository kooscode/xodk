// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What OpenGL tells the profiler at each swap while it records (<xodk/profile/profile.hpp>): the frame's counters (the
// GPU heap, the staging ring's and the push buffer's use; their highest values are the high-water marks) and, when a
// snapshot was asked for, every texture, buffer, renderbuffer and display list with its size and shape.

#pragma once

namespace xodk::graphics::gl {

struct Context;

// At the swap, after the frame's last draw: the counters, and the resources when a snapshot is due.
void RecordFrameForProfile(Context &context);

}  // namespace xodk::graphics::gl
