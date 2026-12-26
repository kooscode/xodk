// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The emitter: turns the dirty state groups into NV2A methods inside the push
// buffer block of a draw or clear, so each draw is one block (gpu::Reserve, one EndPush).
//
// A draw or clear: ClaimGpu, reserve DirtyStateWords plus its own words, WriteDirtyState, its own methods, EndPush.

#pragma once

#include "engines/opengl/state/state.h"

namespace xodk::graphics::gl {

// The viewport transform: GL's window (origin bottom left) onto the surface (origin top left), and depth -1 to 1 onto the
// depth range in the depth buffer's units. The fixed-function composite matrix and
// a vertex program's viewport constants both come from it.
void ViewportMatrix(const Context &context, mat4 viewport);

// Takes the GPU's 3D state for context: when another client (SDL's renderer, a shader) had it, every group is dirty
// again. A dirty SURFACE sets the render target (framebuffer/framebuffers.h: in blocks of their own, before the caller
// reserves).
void ClaimGpu(Context &context);

// The what-if switches: syncs the context's mask and call site from the profiler and marks the state groups they
// change dirty; WhatIfMask is the mask draws see (0 during the GL's own internal passes).
void SyncWhatIf(Context &context);
[[nodiscard]] uint32_t WhatIfMaskOf(const Context &context);
// Whether a draw of the active call site is dropped by WHAT_IF_SKIP_DRAWS.
[[nodiscard]] bool WhatIfSkipsDraw(Context &context);

// The most words WriteDirtyState writes for context's dirty groups.
[[nodiscard]] size_t DirtyStateWords(const Context &context);

// Writes context's dirty groups in emission order and marks them clean.
void WriteDirtyState(Context &context, gpu::PushBuffer &push);

// The scissor rectangle in the surface's coordinates (top left origin), cut to the surface; the whole surface while the
// scissor test is off: what a clear writes. Empty (width or height 0) when nothing can be cleared: the hardware has no
// empty window clip, so clears (and draws, DrawClipRectangle) are skipped then.
struct SurfaceRectangle {
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
};

[[nodiscard]] SurfaceRectangle ScissorRectangle(const Context &context);

// The draws' window clip: the viewport cut to the scissor rectangle. GL clips primitives to the view volume before the
// viewport transform (OpenGL 1.5 §2.11, §2.12), so nothing is drawn outside the viewport; the NV2A clips x and y only to
// its guard band, so the window clip does it. Wide points and lines are cut at the viewport's edge too, where GL lets
// them reach past it. Empty when the draws can write nothing.
[[nodiscard]] SurfaceRectangle DrawClipRectangle(const Context &context);

// Whether a draw can write no colour, depth or stencil value: the draw is then skipped, unless an occlusion query counts
// it. The NV2A stops a draw that writes to neither surface with a colour and zeta buffer limit error,
// where GL draws nothing.
[[nodiscard]] bool WritesNothing(const Context &context);
[[nodiscard]] bool DrawWritesNothing(const Context &context);

// Whether a draw writes nothing while a query counts it: it is drawn with every colour channel written and blended as
// (0, 1), so the colour buffer keeps its values (sync/sync.h).
[[nodiscard]] bool CountsPixelsOnly(const Context &context);

// Whether a draw can reach the surface at all: the bound framebuffer object is complete (else
// GL_INVALID_FRAMEBUFFER_OPERATION_EXT is recorded), the scissor is not empty, something is written or counted.
[[nodiscard]] bool SurfaceAcceptsDraws(Context &context);

// Clears the buffers mask names (GL_COLOR_BUFFER_BIT, GL_DEPTH_BUFFER_BIT, GL_STENCIL_BUFFER_BIT) inside the scissor
// rectangle, through the colour and depth write masks, in a block of its own.
void Clear(Context &context, GLbitfield mask);

}  // namespace xodk::graphics::gl
