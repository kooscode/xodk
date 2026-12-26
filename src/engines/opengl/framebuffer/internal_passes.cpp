// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The GL's own draws (framebuffer/framebuffers.h): a quad drawn by the emitter in a state of its own, the title's state
// back after it, for the multisampled buffers' resolve and some clears. The NV2A clears swizzled surfaces only as the
// linear surface of the same bytes (xemu stops on a clear of one: surface.c's "!(entry.swizzle && pg->clearing)"),
// which a scissored clear cannot be, so a swizzled surface is cleared by drawing; so is a depth-only framebuffer
// object's, whose depth buffer is also its colour buffer's stand-in (xemu clears the two as two surfaces and loses the
// depth).

#include "engines/opengl/framebuffer/framebuffers.h"

#include "engines/opengl/geometry/geometry.h"
#include "engines/opengl/state/display_lists.h"
#include "engines/opengl/statistics/profile_targets.h"
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

// A clear drawn as a quad writes its depth a millionth nearer: a quad on the far plane itself may be clipped (16777199
// for a clear depth of 1 in a 24-bit buffer).
constexpr float CLEAR_DEPTH_SCALE = 0.999999f;

}  // namespace

void DrawPassQuad(Context &context, const char *profileName, const std::function<void(State &)> &setUp, const PassQuad &quad)
{
    profile::Scope span(profileName);
    context.whatIfSuspended++;
    State *saved = context.savedForPass.get();
    *saved = context.state;
    bool programEnabled = context.vertexProgram.enabled;
    InitializeState(context.state, static_cast<int>(context.surface.width), static_cast<int>(context.surface.height));
    // The units keep the textures bound to them (the pass enables what it samples).
    for (int unit = 0; unit < TEXTURE_UNITS; unit++) {
        for (int target = 0; target < TEXTURE_TARGETS; target++)
            context.state.texture.units[unit].bound[target] = saved->texture.units[unit].bound[target];
    }
    glm_ortho(0.0f, static_cast<float>(context.surface.width), 0.0f, static_cast<float>(context.surface.height), -1.0f, 1.0f,
              context.state.transform.projection.Top());
    setUp(context.state);
    context.vertexProgram.enabled = false;
    context.dirty = ALL_DIRTY;

    // A list being compiled does not take the pass.
    DisplayListState &lists = *context.objects.lists;
    lists.executionDepth++;
    BeginPrimitive(context, GL_QUADS);
    context.immediate.changed = quad.textured ? MaskOf(Attribute::TEXTURE0) : 0;
    for (int corner = 0; corner < 4; corner++) {
        GLfloat *coordinates = context.state.current.textureCoordinates[0];
        coordinates[0] = quad.textureCoordinates[corner][0];
        coordinates[1] = quad.textureCoordinates[corner][1];
        AddVertex(context, quad.corners[corner][0], quad.corners[corner][1], quad.z, 1.0f);
    }
    EndPrimitive(context);
    lists.executionDepth--;

    context.state = *saved;
    context.vertexProgram.enabled = programEnabled;
    context.dirty = ALL_DIRTY;
    context.whatIfSuspended--;
}

void ClearByDrawing(Context &context, GLbitfield mask)
{
    const State &state = context.state;
    const Surface &surface = context.surface;
    const bool *colorMask = state.color.colorMask;
    bool color = (mask & GL_COLOR_BUFFER_BIT) != 0 && surface.hasColor && (colorMask[0] || colorMask[1] || colorMask[2] || colorMask[3]);
    bool depth = (mask & GL_DEPTH_BUFFER_BIT) != 0 && surface.hasDepth && state.depth.writeMask;
    bool stencil = (mask & GL_STENCIL_BUFFER_BIT) != 0 && surface.hasStencil && (state.stencil.writeMask & 0xFF) != 0;
    if (!color && !depth && !stencil)
        return;
    if (depth && !stencil && surface.hasStencil) {
        StencilContent *content = TargetStencilContent(context);
        if (content != nullptr && !content->uniform)
            NoteDepthOnlyClearAfterStencil(context);
    }
    // The title's scissor, write masks and clear values; everything else off. glOrtho's -1 to 1 puts z = 1 - 2 d at depth d.
    ScissorState scissor = state.scissor;
    bool savedColorMask[4] = {colorMask[0], colorMask[1], colorMask[2], colorMask[3]};
    GLfloat clearColor[4] = {state.color.clearColor[0], state.color.clearColor[1], state.color.clearColor[2], state.color.clearColor[3]};
    GLuint stencilWriteMask = state.stencil.writeMask;
    GLint stencilValue = state.stencil.clearValue;
    float clearDepth = state.depth.clearValue;
    auto setUp = [&](State &pass) {
        pass.scissor = scissor;
        for (int channel = 0; channel < 4; channel++) {
            pass.color.colorMask[channel] = color && savedColorMask[channel];
            pass.current.color[channel] = clearColor[channel];
        }
        pass.color.dither = false;
        pass.depth.test = depth;
        pass.depth.function = GL_ALWAYS;
        pass.depth.writeMask = depth;
        pass.stencil.test = stencil;
        pass.stencil.writeMask = stencilWriteMask;
        StencilFace &front = pass.fixedFunction.stencil.faces[STENCIL_FRONT];
        front.function = GL_ALWAYS;
        front.reference = stencilValue;
        front.depthPass = GL_REPLACE;
        front.depthFail = GL_REPLACE;
        front.fail = GL_REPLACE;
        pass.fixedFunction.stencil.faces[STENCIL_BACK] = front;
    };
    auto width = static_cast<float>(surface.width);
    auto height = static_cast<float>(surface.height);
    PassQuad quad{{{0.0f, 0.0f}, {width, 0.0f}, {width, height}, {0.0f, height}}, 1.0f - 2.0f * clearDepth * CLEAR_DEPTH_SCALE, {}, false};
    DrawPassQuad(context, "OpenGL: clear drawn as a quad", setUp, quad);
}

}  // namespace xodk::graphics::gl
