// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// glEnable, glDisable and glIsEnabled; glEnableClientState and glDisableClientState; glHint (GL 1.5 §2.8, §5.6, the
// enables of chapter 6). Applied: the depth and scissor tests, culling and normalisation, the
// fixed function's (fixed_function_capabilities.cpp), the texture targets (textures.cpp) and every client array; the
// others are recorded (state/capabilities.cpp).

#include "engines/opengl/api/api.h"

#include "engines/opengl/state/display_lists.h"
#include <xodk/debug/output.hpp>

namespace xodk::graphics::gl {

namespace {

// The recorded capabilities a note was printed for (once each).
RecordedCapabilities notedCapabilities = 0;

// The bool state behind a capability applied here, or null.
bool *AppliedCapability(Context &context, GLenum capability, Dirty *group)
{
    State &state = context.state;
    switch (capability) {
    case GL_DEPTH_TEST:
        *group = Dirty::DEPTH;
        return &state.depth.test;
    case GL_SCISSOR_TEST:
        *group = Dirty::SCISSOR;
        return &state.scissor.test;
    case GL_CULL_FACE:
        *group = Dirty::RASTER;
        return &state.polygon.cullFace;
    case GL_NORMALIZE:
        *group = Dirty::TRANSFORM;
        return &state.transform.normalize;
    case GL_MULTISAMPLE:
        // ARB_multisample: the window's multisampled buffers' antialiasing.
        *group = Dirty::RASTER;
        return &state.multisample.enabled;
    case GL_SAMPLE_ALPHA_TO_COVERAGE:
        *group = Dirty::RASTER;
        return &state.multisample.alphaToCoverage;
    case GL_SAMPLE_ALPHA_TO_ONE:
        *group = Dirty::RASTER;
        return &state.multisample.alphaToOne;
    case GL_SAMPLE_COVERAGE:
        *group = Dirty::RASTER;
        return &state.multisample.coverage;
    default:
        // The fixed function's (fixed_function_capabilities.cpp).
        return FixedFunctionCapability(context, capability, group);
    }
}

void SetCapability(GLenum capability, bool enabled)
{
    Context *context = CurrentContext();
    if (context == nullptr || IsInsideBeginEnd(*context))
        return;
    // The texture targets and the shared palette (api/textures.cpp).
    if (SetTextureCapability(*context, capability, enabled))
        return;
    // The register combiners and texture shaders (api/register_combiners.cpp).
    if (SetPixelPipelineCapability(*context, capability, enabled))
        return;
    // The vertex program enables (api/vertex_programs.cpp).
    if (SetVertexProgramCapability(*context, capability, enabled))
        return;
    Dirty group = Dirty::SURFACE;
    if (bool *applied = AppliedCapability(*context, capability, &group)) {
        if (*applied != enabled) {
            *applied = enabled;
            context->MarkDirty(group);
        }
        return;
    }
    RecordedCapabilities bit = RecordedCapabilityBit(capability);
    if (bit == 0) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (enabled) {
        context->state.recordedCapabilities |= bit;
    } else {
        context->state.recordedCapabilities &= ~bit;
    }
    if (enabled && (notedCapabilities & bit) == 0) {
        notedCapabilities |= bit;
        debug::output::Print("OpenGL: capability 0x%04X is recorded but not applied\n", capability);
    }
}

// The client array of array (the texture coordinates of the client active unit), or null for another value.
ClientArray *FindClientArray(Context &context, GLenum array)
{
    VertexArrayState &arrays = context.state.arrays;
    switch (array) {
    case GL_VERTEX_ARRAY:
        return &arrays.vertex;
    case GL_COLOR_ARRAY:
        return &arrays.color;
    case GL_NORMAL_ARRAY:
        return &arrays.normal;
    case GL_SECONDARY_COLOR_ARRAY:
        return &arrays.secondaryColor;
    case GL_FOG_COORD_ARRAY:
        return &arrays.fogCoordinate;
    case GL_TEXTURE_COORD_ARRAY:
        return &arrays.textureCoordinates[arrays.clientActiveUnit];
    case GL_EDGE_FLAG_ARRAY:
        return &arrays.edgeFlag;
    default:
        // NV_vertex_program's generic arrays.
        if (array >= GL_VERTEX_ATTRIB_ARRAY0_NV && array < GL_VERTEX_ATTRIB_ARRAY0_NV + GENERIC_ATTRIBUTES)
            return &arrays.generic[array - GL_VERTEX_ATTRIB_ARRAY0_NV];
        return nullptr;
    }
}

// Colour index arrays are taken and ignored (XODK has RGBA framebuffers only).
void SetClientArray(GLenum array, bool enabled)
{
    Context *context = CurrentContext();
    if (context == nullptr || IsInsideBeginEnd(*context))
        return;
    if (ClientArray *found = FindClientArray(*context, array)) {
        found->enabled = enabled;
        return;
    }
    if (array != GL_INDEX_ARRAY)
        RecordError(*context, GL_INVALID_ENUM);
}

}  // namespace

bool IsEnabled(Context &context, GLenum capability, bool *enabled)
{
    if (IsTextureCapabilityEnabled(context, capability, enabled))
        return true;
    if (IsPixelPipelineCapabilityEnabled(context, capability, enabled))
        return true;
    if (IsVertexProgramCapabilityEnabled(context, capability, enabled))
        return true;
    Dirty group = Dirty::SURFACE;
    if (bool *applied = AppliedCapability(context, capability, &group)) {
        *enabled = *applied;
        return true;
    }
    if (ClientArray *array = FindClientArray(context, capability)) {
        *enabled = array->enabled;
        return true;
    }
    RecordedCapabilities bit = RecordedCapabilityBit(capability);
    if (bit == 0)
        return false;
    *enabled = (context.state.recordedCapabilities & bit) != 0;
    return true;
}

// --- The entry points

extern "C" void APIENTRY glEnable(GLenum capability)
{
    if (RecordInList([=] { glEnable(capability); }))
        return;
    SetCapability(capability, true);
}

extern "C" void APIENTRY glDisable(GLenum capability)
{
    if (RecordInList([=] { glDisable(capability); }))
        return;
    SetCapability(capability, false);
}

extern "C" GLboolean APIENTRY glIsEnabled(GLenum capability)
{
    Context *context = CurrentContext();
    if (context == nullptr)
        return GL_FALSE;
    if (IsInsideBeginEnd(*context))
        return GL_FALSE;
    bool enabled = false;
    if (!IsEnabled(*context, capability, &enabled)) {
        RecordError(*context, GL_INVALID_ENUM);
        return GL_FALSE;
    }
    return enabled ? GL_TRUE : GL_FALSE;
}

extern "C" void APIENTRY glEnableClientState(GLenum array)
{
    SetClientArray(array, true);
}

extern "C" void APIENTRY glDisableClientState(GLenum array)
{
    SetClientArray(array, false);
}

// Hints change nothing on the NV2A but GL_MULTISAMPLE_FILTER_HINT_NV, which picks the filter that reduces the window's
// multisampled buffers (framebuffer/multisample.cpp); the target and mode are checked.
extern "C" void APIENTRY glHint(GLenum target, GLenum mode)
{
    if (RecordInList([=] { glHint(target, mode); }))
        return;
    Context *context = CurrentContext();
    if (context == nullptr)
        return;
    if (IsInsideBeginEnd(*context))
        return;
    bool validTarget = target == GL_PERSPECTIVE_CORRECTION_HINT || target == GL_POINT_SMOOTH_HINT || target == GL_LINE_SMOOTH_HINT
                       || target == GL_POLYGON_SMOOTH_HINT || target == GL_FOG_HINT || target == GL_GENERATE_MIPMAP_HINT
                       || target == GL_TEXTURE_COMPRESSION_HINT || target == GL_MULTISAMPLE_FILTER_HINT_NV;
    bool validMode = mode == GL_FASTEST || mode == GL_NICEST || mode == GL_DONT_CARE;
    if (!validTarget || !validMode) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (target == GL_MULTISAMPLE_FILTER_HINT_NV) {
        if (context->state.multisample.filterHint != mode)
            context->profileTargets.dirty = true;
        context->state.multisample.filterHint = mode;
    }
}

}  // namespace xodk::graphics::gl
