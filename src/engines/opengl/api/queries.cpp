// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// State queries and errors (GL 1.5 §2.5, §6.1): glGetError, glGetString, and glGetBooleanv, glGetIntegerv, glGetFloatv,
// glGetDoublev and glGetInteger64v (ARB_timer_query) for the state the context keeps (the api files' own state through
// state_value.h), each value converted to the type asked for as §6.1.2 says.

#include "engines/opengl/api/api.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <initializer_list>

namespace xodk::graphics::gl {

namespace {

constexpr const char *VENDOR = "XODK";
constexpr const char *RENDERER = "NV2A";
constexpr const char *VERSION = "1.5.0 XODK";
// The extensions of the textures and buffers.
constexpr const char *EXTENSIONS = "GL_ARB_multitexture GL_ARB_texture_env_add GL_ARB_texture_env_combine GL_ARB_texture_env_crossbar "
                                   "GL_ARB_texture_env_dot3 GL_EXT_texture_env_add GL_EXT_texture_env_combine GL_EXT_texture_env_dot3 "
                                   "GL_ARB_texture_cube_map GL_EXT_texture_cube_map GL_EXT_texture3D GL_ARB_texture_border_clamp "
                                   "GL_ARB_texture_mirrored_repeat GL_SGIS_texture_edge_clamp GL_EXT_texture_edge_clamp "
                                   "GL_EXT_texture_filter_anisotropic GL_EXT_texture_lod_bias GL_ARB_texture_compression "
                                   "GL_EXT_texture_compression_s3tc GL_EXT_paletted_texture GL_EXT_shared_texture_palette "
                                   "GL_ARB_texture_rectangle GL_EXT_texture_rectangle GL_NV_texture_rectangle GL_SGIS_generate_mipmap "
                                   "GL_EXT_bgra GL_EXT_packed_pixels GL_ARB_vertex_buffer_object GL_ARB_map_buffer_range GL_EXT_draw_range_elements "
                                   "GL_EXT_compiled_vertex_array GL_EXT_multi_draw_arrays GL_EXT_vertex_array "
                                   // Points: sprites replace the coordinates of texture units 0 and 3 only (emit/fixed_function.cpp).
                                   "GL_ARB_point_parameters GL_EXT_point_parameters GL_ARB_point_sprite "
                                   // The pixel pipeline (register_combiners.cpp, texture_shader.cpp).
                                   "GL_NV_register_combiners GL_NV_register_combiners2 GL_NV_texture_shader GL_NV_texture_shader2 "
                                   // The vertex programs.
                                   "GL_ARB_vertex_program GL_NV_vertex_program GL_NV_vertex_program1_1 "
                                   // The framebuffers, shadows, multisampling, queries and fences.
                                   "GL_EXT_framebuffer_object GL_EXT_packed_depth_stencil GL_ARB_depth_texture GL_SGIX_depth_texture "
                                   "GL_ARB_shadow GL_ARB_multisample GL_NV_multisample_filter_hint GL_ARB_occlusion_query "
                                   "GL_NV_occlusion_query GL_EXT_timer_query GL_ARB_timer_query GL_NV_fence";

using Kind = StateValue::Kind;

// The state of a client array: whether it is on, its size, type and stride.
bool QueryArray(const ClientArray &array, GLenum name, GLenum sizeName, GLenum typeName, GLenum strideName, StateValue &value)
{
    if (name == sizeName && sizeName != 0)
        value.Set(Kind::INTEGER, {static_cast<double>(array.size)});
    else if (name == typeName)
        value.Set(Kind::INTEGER, {static_cast<double>(array.type)});
    else if (name == strideName)
        value.Set(Kind::INTEGER, {static_cast<double>(array.stride)});
    else
        return false;
    return true;
}

// The framebuffer's attributes (table 6.37): the surface's that draws go to (the window's or a framebuffer object's).
bool QueryFramebuffer(const Context &context, GLenum name, StateValue &value)
{
    const ContextAttributes &attributes = context.attributes;
    const Surface &surface = context.surface;
    bool window = surface.bottomUp;
    switch (name) {
    case GL_RED_BITS:
        value.Set(Kind::INTEGER, {static_cast<double>(surface.redBits)});
        return true;
    case GL_GREEN_BITS:
        value.Set(Kind::INTEGER, {static_cast<double>(surface.greenBits)});
        return true;
    case GL_BLUE_BITS:
        value.Set(Kind::INTEGER, {static_cast<double>(surface.blueBits)});
        return true;
    case GL_ALPHA_BITS:
        value.Set(Kind::INTEGER, {static_cast<double>(surface.alphaBits)});
        return true;
    case GL_DEPTH_BITS:
        value.Set(Kind::INTEGER, {static_cast<double>(surface.depthBits)});
        return true;
    case GL_STENCIL_BITS:
        value.Set(Kind::INTEGER, {static_cast<double>(surface.stencilBits)});
        return true;
    // ARB_multisample: the window's multisampled buffers (framebuffer objects have none).
    case GL_SAMPLE_BUFFERS:
        value.Set(Kind::INTEGER, {window && attributes.samples > 1 ? 1.0 : 0.0});
        return true;
    case GL_SAMPLES:
        value.Set(Kind::INTEGER, {window && attributes.samples > 1 ? static_cast<double>(attributes.samples) : 0.0});
        return true;
    case GL_SAMPLE_COVERAGE_VALUE:
        value.Set(Kind::FLOAT, {context.state.multisample.coverageValue});
        return true;
    case GL_SAMPLE_COVERAGE_INVERT:
        value.Set(Kind::BOOLEAN, {context.state.multisample.coverageInvert ? 1.0 : 0.0});
        return true;
    case GL_MULTISAMPLE_FILTER_HINT_NV:
        value.Set(Kind::INTEGER, {static_cast<double>(context.state.multisample.filterHint)});
        return true;
    case GL_DOUBLEBUFFER:
        value.Set(Kind::BOOLEAN, {attributes.framebufferCount > 1 ? 1.0 : 0.0});
        return true;
    case GL_STEREO:
        value.Set(Kind::BOOLEAN, {0.0});
        return true;
    case GL_ACCUM_RED_BITS:
    case GL_ACCUM_GREEN_BITS:
    case GL_ACCUM_BLUE_BITS:
    case GL_ACCUM_ALPHA_BITS:
    case GL_AUX_BUFFERS:
    case GL_INDEX_BITS:
        value.Set(Kind::INTEGER, {0.0});
        return true;
    default:
        return false;
    }
}

// The implementation's limits (tables 6.32 to 6.36).
bool QueryLimits(GLenum name, StateValue &value)
{
    switch (name) {
    case GL_MAX_MODELVIEW_STACK_DEPTH:
        value.Set(Kind::INTEGER, {MODEL_VIEW_STACK_DEPTH});
        return true;
    case GL_MAX_PROJECTION_STACK_DEPTH:
        value.Set(Kind::INTEGER, {PROJECTION_STACK_DEPTH});
        return true;
    case GL_MAX_TEXTURE_STACK_DEPTH:
        value.Set(Kind::INTEGER, {TEXTURE_STACK_DEPTH});
        return true;
    case GL_MAX_VIEWPORT_DIMS:
        value.Set(Kind::INTEGER, {MAX_VIEWPORT_SIDE, MAX_VIEWPORT_SIDE});
        return true;
    case GL_MAX_TEXTURE_SIZE:
        value.Set(Kind::INTEGER, {MAX_TEXTURE_SIZE});
        return true;
    case GL_MAX_LIGHTS:
        value.Set(Kind::INTEGER, {MAX_LIGHTS});
        return true;
    case GL_MAX_TEXTURE_UNITS:
        value.Set(Kind::INTEGER, {TEXTURE_UNITS});
        return true;
    case GL_SUBPIXEL_BITS:
        value.Set(Kind::INTEGER, {SUBPIXEL_BITS});
        return true;
    default:
        return false;
    }
}

// The transformation state (table 6.4) and the current values (table 6.5).
bool QueryTransform(const Context &context, GLenum name, StateValue &value)
{
    const TransformState &transform = context.state.transform;
    const CurrentValues &current = context.state.current;
    switch (name) {
    case GL_VIEWPORT:
        value.Set(Kind::INTEGER, {static_cast<double>(transform.viewport[0]), static_cast<double>(transform.viewport[1]),
                                  static_cast<double>(transform.viewport[2]), static_cast<double>(transform.viewport[3])});
        return true;
    case GL_DEPTH_RANGE:
        value.Set(Kind::NORMALIZED, {transform.depthRange[0], transform.depthRange[1]});
        return true;
    case GL_MATRIX_MODE:
        value.Set(Kind::INTEGER, {static_cast<double>(transform.matrixMode)});
        return true;
    case GL_MODELVIEW_MATRIX:
        value.SetMatrix(transform.modelView.Top());
        return true;
    case GL_PROJECTION_MATRIX:
        value.SetMatrix(transform.projection.Top());
        return true;
    case GL_TEXTURE_MATRIX:
        value.SetMatrix(transform.texture[transform.activeTextureUnit].Top());
        return true;
    case GL_MODELVIEW_STACK_DEPTH:
        value.Set(Kind::INTEGER, {static_cast<double>(transform.modelView.depth)});
        return true;
    case GL_PROJECTION_STACK_DEPTH:
        value.Set(Kind::INTEGER, {static_cast<double>(transform.projection.depth)});
        return true;
    case GL_TEXTURE_STACK_DEPTH:
        value.Set(Kind::INTEGER, {static_cast<double>(transform.texture[transform.activeTextureUnit].depth)});
        return true;
    case GL_CURRENT_COLOR:
        value.Set(Kind::NORMALIZED, {current.color[0], current.color[1], current.color[2], current.color[3]});
        return true;
    case GL_CURRENT_NORMAL:
        value.Set(Kind::NORMALIZED, {current.normal[0], current.normal[1], current.normal[2]});
        return true;
    default:
        return false;
    }
}

// The rasterisation and framebuffer control state (tables 6.9, 6.11 to 6.13) and the vertex arrays (table 6.6).
bool QueryRasterAndBuffers(const Context &context, GLenum name, StateValue &value)
{
    const State &state = context.state;
    const GLfloat *clear = state.color.clearColor;
    const bool *mask = state.color.colorMask;
    const GLint *box = state.scissor.box;
    switch (name) {
    case GL_COLOR_CLEAR_VALUE:
        value.Set(Kind::NORMALIZED, {clear[0], clear[1], clear[2], clear[3]});
        return true;
    case GL_COLOR_WRITEMASK:
        value.Set(Kind::BOOLEAN, {mask[0] ? 1.0 : 0.0, mask[1] ? 1.0 : 0.0, mask[2] ? 1.0 : 0.0, mask[3] ? 1.0 : 0.0});
        return true;
    case GL_DEPTH_CLEAR_VALUE:
        value.Set(Kind::NORMALIZED, {state.depth.clearValue});
        return true;
    case GL_DEPTH_FUNC:
        value.Set(Kind::INTEGER, {static_cast<double>(state.depth.function)});
        return true;
    case GL_DEPTH_WRITEMASK:
        value.Set(Kind::BOOLEAN, {state.depth.writeMask ? 1.0 : 0.0});
        return true;
    case GL_STENCIL_CLEAR_VALUE:
        value.Set(Kind::INTEGER, {static_cast<double>(state.stencil.clearValue)});
        return true;
    case GL_STENCIL_WRITEMASK:
        value.Set(Kind::INTEGER, {static_cast<double>(state.stencil.writeMask)});
        return true;
    case GL_SCISSOR_BOX:
        value.Set(Kind::INTEGER, {static_cast<double>(box[0]), static_cast<double>(box[1]), static_cast<double>(box[2]), static_cast<double>(box[3])});
        return true;
    case GL_CULL_FACE_MODE:
        value.Set(Kind::INTEGER, {static_cast<double>(state.polygon.cullFaceMode)});
        return true;
    case GL_FRONT_FACE:
        value.Set(Kind::INTEGER, {static_cast<double>(state.polygon.frontFace)});
        return true;
    case GL_SHADE_MODEL:
        value.Set(Kind::INTEGER, {static_cast<double>(state.polygon.shadeModel)});
        return true;
    default:
        break;
    }
    const VertexArrayState &arrays = state.arrays;
    return QueryArray(arrays.vertex, name, GL_VERTEX_ARRAY_SIZE, GL_VERTEX_ARRAY_TYPE, GL_VERTEX_ARRAY_STRIDE, value)
           || QueryArray(arrays.color, name, GL_COLOR_ARRAY_SIZE, GL_COLOR_ARRAY_TYPE, GL_COLOR_ARRAY_STRIDE, value)
           || QueryArray(arrays.normal, name, 0, GL_NORMAL_ARRAY_TYPE, GL_NORMAL_ARRAY_STRIDE, value);
}

// The value of name, or false (GL_INVALID_ENUM) when the context does not keep it.
bool QueryState(Context &context, GLenum name, StateValue &value)
{
    bool enabled = false;
    if (IsEnabled(context, name, &enabled)) {
        value.Set(Kind::BOOLEAN, {enabled ? 1.0 : 0.0});
        return true;
    }
    return QueryFramebuffer(context, name, value) || QueryLimits(name, value) || QueryTransform(context, name, value)
           || QueryRasterAndBuffers(context, name, value) || QueryFixedFunction(context, name, value) || QueryTextureState(context, name, value)
           || QueryBufferState(context, name, value) || QueryDisplayListState(context, name, value)
           // The register combiners (register_combiners.cpp).
           || QueryPixelPipeline(context, name, value)
           // The vertex programs (vertex_programs.cpp).
           || QueryVertexProgramState(context, name, value)
           // The framebuffer objects, queries and fences (framebuffer_objects.cpp, occlusion_queries.cpp).
           || QueryFramebufferObjectState(context, name, value) || QueryOcclusionQueryState(context, name, value)
           || QueryRasterState(context, name, value);
}

// A value read as an integer: normalised values map -1..1 onto the whole range, others round (§6.1.2).
GLint ToInteger(const StateValue &value, int index)
{
    double number = value.values[index];
    if (value.kind == Kind::NORMALIZED) {
        double scaled = std::clamp(number, -1.0, 1.0) * (static_cast<double>(INT_MAX) + 0.5) - 0.5;
        return static_cast<GLint>(std::llround(scaled));
    }
    return static_cast<GLint>(std::llround(number));
}

// The value of name for glGet*v, written by store(index, value); GL_INVALID_ENUM when there is none.
template <typename Store>
void Query(GLenum name, Store store)
{
    Context *context = CurrentContext();
    if (context == nullptr || IsInsideBeginEnd(*context))
        return;
    StateValue value;
    if (!QueryState(*context, name, value)) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    for (int index = 0; index < value.count; index++)
        store(index, value);
}

}  // namespace

bool IsInsideBeginEnd(Context &context)
{
    if (!context.immediate.inside)
        return false;
    RecordError(context, GL_INVALID_OPERATION);
    return true;
}

// --- Errors and strings

// glGetError between glBegin and glEnd is an error itself, which it then returns.
extern "C" GLenum APIENTRY glGetError()
{
    Context *context = CurrentContext();
    if (context == nullptr)
        return GL_NO_ERROR;
    static_cast<void>(IsInsideBeginEnd(*context));
    GLenum error = context->error;
    context->error = GL_NO_ERROR;
    return error;
}

extern "C" const GLubyte *APIENTRY glGetString(GLenum name)
{
    Context *context = CurrentContext();
    if (context == nullptr)
        return nullptr;
    if (IsInsideBeginEnd(*context))
        return nullptr;
    const char *text = nullptr;
    switch (name) {
    case GL_VENDOR:
        text = VENDOR;
        break;
    case GL_RENDERER:
        text = RENDERER;
        break;
    case GL_VERSION:
        text = VERSION;
        break;
    case GL_EXTENSIONS:
        text = EXTENSIONS;
        break;
    case GL_PROGRAM_ERROR_STRING_ARB:
        text = context->vertexProgram.errorString.c_str();
        break;
    default:
        RecordError(*context, GL_INVALID_ENUM);
        return nullptr;
    }
    return reinterpret_cast<const GLubyte *>(text);
}

// --- glGet

extern "C" void APIENTRY glGetBooleanv(GLenum name, GLboolean *values)
{
    Query(name, [values](int index, const StateValue &value) {
        values[index] = value.values[index] != 0.0 ? GL_TRUE : GL_FALSE;
    });
}

extern "C" void APIENTRY glGetIntegerv(GLenum name, GLint *values)
{
    Query(name, [values](int index, const StateValue &value) {
        values[index] = ToInteger(value, index);
    });
}

extern "C" void APIENTRY glGetFloatv(GLenum name, GLfloat *values)
{
    Query(name, [values](int index, const StateValue &value) {
        values[index] = static_cast<GLfloat>(value.values[index]);
    });
}

extern "C" void APIENTRY glGetDoublev(GLenum name, GLdouble *values)
{
    Query(name, [values](int index, const StateValue &value) {
        values[index] = value.values[index];
    });
}

// GL_TIMESTAMP (ARB_timer_query) is the GPU's time now in nanoseconds (gpu::GetGpuTime), on the clock of glQueryCounter's
// time stamps; the other names are glGetIntegerv's values.
extern "C" void APIENTRY glGetInteger64v(GLenum name, GLint64 *values)
{
    if (name == GL_TIMESTAMP) {
        Context *context = CurrentContext();
        if (context == nullptr || IsInsideBeginEnd(*context))
            return;
        values[0] = static_cast<GLint64>(gpu::GetGpuTime());
        return;
    }
    Query(name, [values](int index, const StateValue &value) {
        values[index] = value.kind == Kind::NORMALIZED ? ToInteger(value, index) : std::llround(value.values[index]);
    });
}

}  // namespace xodk::graphics::gl
