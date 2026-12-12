// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// When the GPU is done with an object's memory: each draw marks the textures,
// buffers and stored geometry it reads as in use; a fence after them (one per swap, or when the CPU needs the memory)
// says when they are free again. Changing memory the GPU may still read waits for its fence, or frees it once the fence
// has passed and takes new memory instead.

#pragma once

#include "engines/opengl/state/state.h"

namespace xodk::graphics::gl {

// A draw (emitted already, or about to be) reads use's memory.
void MarkUsed(Context &context, GpuUse &use);

// Inserts a fence after every draw so far and gives it to the objects drawn with since the last one; returns it.
uint32_t FenceUses(Context &context);

// The fence after use's last draw (inserting it when that draw has none yet); 0 when it was never drawn with.
[[nodiscard]] uint32_t FenceOf(Context &context, GpuUse &use);

// Whether the GPU may still read use's memory.
[[nodiscard]] bool IsInUse(Context &context, GpuUse &use);

// Waits until the GPU is done with use's memory (with a timeout and a note on the debug output when it runs out).
void WaitUntilUnused(Context &context, GpuUse &use);

// Frees GPU memory of an object whose use is use once the GPU is done with it, and forgets the use; null does nothing.
void FreeAfterUse(Context &context, GpuUse &use, void *memory);

// An object with use goes away: it is no longer waiting for a fence.
void ForgetUse(Context &context, GpuUse &use);

}  // namespace xodk::graphics::gl
