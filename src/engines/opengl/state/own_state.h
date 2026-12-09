// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The helpers that draw for the title (text, transitions) in a GL state of their own: the title's state is copied
// aside, GL's initial state set up for the helper, and the copy put back after it, as the GL's own passes do
// (framebuffer/internal_passes.cpp).

#pragma once

#include "engines/opengl/state/display_lists.h"
#include "engines/opengl/state/state.h"

namespace xodk::graphics::gl {

// The groups a helper's state changes: all but the vertex programs' residency, as the helpers load no program.
inline constexpr uint64_t OWN_STATE_DIRTY = ALL_DIRTY & ~static_cast<uint64_t>(Dirty::PROGRAM_RESIDENCY);

// Runs work in GL's initial state for the surface (the textures bound as they are, no vertex program, a projection of
// the surface's pixels from the top left), not recorded in a display list being compiled, then puts the title's state
// back into the context. saved holds the title's state meanwhile.
template <typename Work>
void InOwnState(Context &context, State &saved, Work &&work)
{
    saved = context.state;
    bool programEnabled = context.vertexProgram.enabled;
    auto width = static_cast<int>(context.surface.width);
    auto height = static_cast<int>(context.surface.height);
    InitializeState(context.state, width, height);
    for (int unit = 0; unit < TEXTURE_UNITS; unit++) {
        for (int target = 0; target < TEXTURE_TARGETS; target++)
            context.state.texture.units[unit].bound[target] = saved.texture.units[unit].bound[target];
    }
    glm_ortho(0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, -1.0f, 1.0f, context.state.transform.projection.Top());
    context.vertexProgram.enabled = false;
    context.dirty |= OWN_STATE_DIRTY;
    DisplayListState &lists = *context.objects.lists;
    lists.executionDepth++;
    work();
    lists.executionDepth--;
    context.state = saved;
    context.vertexProgram.enabled = programEnabled;
    context.dirty |= OWN_STATE_DIRTY;
}

}  // namespace xodk::graphics::gl
