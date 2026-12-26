// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profiler's render target records (xodk::profile::EventType::TARGET) and the per-frame depth compression hazard
// counts: a target's size, colour and depth formats, samples, and its depth buffer's tiling, compression tags, power-of-
// two (swizzled) layout and source; and the depth-only clears that left stencil written.

#pragma once

namespace xodk::graphics::gl {

struct Context;

// Before a draw: writes a TARGET record when the target changed since the last one recorded (or the recording
// restarted). Cheap when nothing changed.
void RecordTargetForProfile(Context &context);

// A depth clear that cleared depth but not stencil while the target's stencil had been written (StencilContent).
void NoteDepthOnlyClearAfterStencil(Context &context);

// At the swap while recording: the frame's depth-only clear count as a COUNT event, then clears it.
void RecordTargetFrameForProfile(Context &context);

}  // namespace xodk::graphics::gl
