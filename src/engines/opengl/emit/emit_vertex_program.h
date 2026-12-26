// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Vertex programs as NV2A methods: the bound program's microcode when the GPU does
// not hold it, the transform mode, the constants it reads (state bindings, environment, local and program parameters,
// tracked matrices) where they changed, the viewport transform's constants, and the colour outputs' switches.
// emitter.cpp calls WriteVertexProgram last, so its methods win over the fixed-function groups' in the same block.

#pragma once

#include "engines/opengl/state/state.h"

namespace xodk::graphics::gl {

// Whether draws run a vertex program: GL_VERTEX_PROGRAM_ARB on and the bound program loaded.
[[nodiscard]] bool VertexProgramActive(const Context &context);

// The compiled program a draw runs (the clip-plane variant when the clip planes take stages), or null.
[[nodiscard]] const CompiledVertexProgram *ActiveVertexProgram(const Context &context);

// Whether a draw may go on: false, with GL_INVALID_OPERATION recorded, while vertex programs are on and the bound
// program did not load (ARB_vertex_program §2.14.1).
[[nodiscard]] bool CheckVertexProgramForDraw(Context &context);

// The attributes a draw does not send: the generic attributes only vertex programs read, while none runs.
[[nodiscard]] AttributeMask UnusedAttributes(const Context &context);

// The most words WriteVertexProgram writes for context's state.
[[nodiscard]] size_t VertexProgramWords(const Context &context);

// With a program running: its microcode if the GPU does not hold it, the program mode, its changed constants, the
// viewport transform's constants and the colour switches. Without one, only forgets what the GPU held when another
// client may have changed it.
void WriteVertexProgram(Context &context, gpu::PushBuffer &push);

// Writes NV_vertex_program's tracked matrices into the environment parameters (draws and queries see them there).
void UpdateTrackedMatrices(Context &context);

// Vertex programs turned on or off, another program bound or loaded: the program and its constants are sent again,
// the fixed-function groups the program mode overrides too when draws start or stop running a program, and the generic
// arrays are used or not.
void VertexProgramModeChanged(Context &context);

}  // namespace xodk::graphics::gl
