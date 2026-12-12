// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The emitter: each dirty state group as NV2A methods, in the fixed emission
// order, with an upper bound of its words so a draw reserves its block once; and glClear. The groups not
// implemented yet are emitted in their GL initial (off) state, so state another client left behind cannot leak
// into the context's draws.

#include "engines/opengl/emit/emitter.h"

#include "engines/opengl/emit/emit_combiners.h"
#include "engines/opengl/emit/emit_textures.h"
#include "engines/opengl/emit/emit_vertex_program.h"
#include "engines/opengl/emit/fixed_function.h"
#include "engines/opengl/framebuffer/framebuffers.h"
#include "engines/opengl/sync/sync.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace xodk::graphics::gl {

namespace {

// The method that picks which vertex of a primitive gives a flat-shaded colour (not in nv2a_methods.h): the last one,
// as GL has it.
constexpr uint32_t SET_PROVOKING_VERTEX = 0x000009FC;
constexpr uint32_t PROVOKING_VERTEX_LAST = 0;

// --- Word bounds

struct GroupWords {
    Dirty group;
    size_t words;
};

// The most words each group writes.
constexpr GroupWords GROUP_WORDS[] = {
    {Dirty::VIEWPORT, 20},
    {Dirty::TRANSFORM, 57},
    {Dirty::TEXTURE_MATRICES, TEXTURE_MATRIX_WORDS},
    {Dirty::TEXTURE_GENERATION, TEXTURE_GENERATION_WORDS},
    {Dirty::LIGHTS, LIGHTING_WORDS},
    {Dirty::FOG, FOG_WORDS},
    {Dirty::TEXTURE_UNITS, TEXTURE_UNITS_WORDS},
    {Dirty::TEXTURE_BINDINGS, TEXTURE_UNITS_WORDS},
    {Dirty::COMBINERS, COMBINERS_WORDS},
    {Dirty::COMBINER_CONSTANTS, shader::PixelSetup::CONSTANT_WORDS},
    {Dirty::CLIP_PLANES, CLIP_PLANE_WORDS},
    {Dirty::RASTER, 12 + POLYGON_RASTER_WORDS},
    {Dirty::POINTS_AND_LINES, POINT_AND_LINE_WORDS},
    {Dirty::STIPPLE, STIPPLE_WORDS},
    {Dirty::BLEND, BLEND_WORDS + COUNTING_BLEND_WORDS},
    {Dirty::DEPTH, 6},
    {Dirty::STENCIL, STENCIL_WORDS},
    {Dirty::ALPHA_TEST, ALPHA_TEST_WORDS},
    {Dirty::COLOR_MASK, 2},
    {Dirty::LOGIC_OPERATION, LOGIC_OPERATION_WORDS},
    {Dirty::SCISSOR, 6},
};

// --- Window coordinates

// A box of GL's window coordinates (x, y from the bottom left, width, height: the scissor box, the viewport) in the
// surface's coordinates, cut to the surface; empty when nothing of it is on the surface.
SurfaceRectangle BoxRectangle(const Context &context, const GLint box[4])
{
    const Surface &surface = context.surface;
    auto surfaceWidth = static_cast<int64_t>(surface.width);
    auto surfaceHeight = static_cast<int64_t>(surface.height);
    int64_t left = std::clamp<int64_t>(box[0], 0, surfaceWidth);
    int64_t right = std::clamp<int64_t>(int64_t{box[0]} + box[2], 0, surfaceWidth);
    // GL's y counts up from the bottom: the window's last line, a framebuffer object's first.
    int64_t top = std::clamp<int64_t>(surfaceHeight - (int64_t{box[1]} + box[3]), 0, surfaceHeight);
    int64_t bottom = std::clamp<int64_t>(surfaceHeight - box[1], 0, surfaceHeight);
    if (!surface.bottomUp) {
        top = std::clamp<int64_t>(box[1], 0, surfaceHeight);
        bottom = std::clamp<int64_t>(int64_t{box[1]} + box[3], 0, surfaceHeight);
    }
    if (right <= left || bottom <= top)
        return SurfaceRectangle{0, 0, 0, 0};
    return SurfaceRectangle{static_cast<uint32_t>(left), static_cast<uint32_t>(top), static_cast<uint32_t>(right - left),
                            static_cast<uint32_t>(bottom - top)};
}

// --- The groups

// A cglm matrix (columns) as the NV2A takes it (rows).
void WriteTransposed(gpu::PushBuffer &push, uint32_t method, const mat4 &matrix)
{
    mat4 rows;
    glm_mat4_transpose_to(const_cast<vec4 *>(matrix), rows);
    push.Matrix4x4(method, &rows[0][0]);
}

// The depth buffer's control and the depth range as clip bounds, in the depth buffer's units. The viewport transform
// itself is all in the composite matrix (WriteTransform), so the viewport offset and scale are neutral.
void WriteViewport(const Context &context, gpu::PushBuffer &push)
{
    const TransformState &transform = context.state.transform;
    float zNear = std::min(transform.depthRange[0], transform.depthRange[1]) * context.surface.depthMaximum;
    float zFar = std::max(transform.depthRange[0], transform.depthRange[1]) * context.surface.depthMaximum;
    // Stencil writes and perspective-correct texturing; fixed-point Z depth (not W), as GL has it; no YCbCr conversion
    // (the NV2A converts YUY2 and UYVY textures to RGB only when CONTROL0 asks). Depth compression stays on: it applies
    // only to depth buffers in tiles with compression tags (gpu::AllocateDepthBuffer).
    push.SetControl0(true, false, false, true, false)
        .Method(NV097_SET_ZMIN_MAX_CONTROL, 1)
        .Method(NV097_SET_COMPRESS_ZBUFFER_EN, 1)
        .SetClipMin(zNear)
        .SetClipMax(zFar)
        .SetViewportOffset(0.0f, 0.0f, 0.0f, 0.0f)
        .SetViewportScale(1.0f, 1.0f, 1.0f, 1.0f);
}

// Fixed function: the model-view matrix and its inverse (for lighting and texture generation), and the composite
// matrix = viewport x projection x model-view (ViewportMatrix; viewport x projection kept from the last time while they
// stay the same).
void WriteTransform(Context &context, gpu::PushBuffer &push)
{
    const TransformState &transform = context.state.transform;
    mat4 viewport;
    ViewportMatrix(context, viewport);

    mat4 modelView;
    glm_mat4_copy(const_cast<vec4 *>(transform.modelView.Top()), modelView);
    ViewportProjectionMemo &memo = context.viewportProjection;
    const mat4 &projection = transform.projection.Top();
    if (!memo.known || std::memcmp(memo.viewport, viewport, sizeof(mat4)) != 0 || std::memcmp(memo.projection, projection, sizeof(mat4)) != 0) {
        glm_mat4_copy(viewport, memo.viewport);
        glm_mat4_copy(const_cast<vec4 *>(projection), memo.projection);
        glm_mat4_mul(viewport, memo.projection, memo.product);
        memo.known = true;
    }
    mat4 composite;
    glm_mat4_mul(memo.product, modelView, composite);
    mat4 inverse;
    glm_mat4_inv(modelView, inverse);

    // Fixed function runs in the privileged range, as the GPU's start leaves it and SDL's renderer, shader::UseFixedFunction
    // and nxdk_pgraph_tests send it. xemu ignores the range; the 1.6 drew nothing while the user range was sent
    // (2026-11-26; tests/gl_hw_probe tells the two apart).
    push.SetTransformMode(gpu::TransformMode::FIXED, gpu::TransformRange::PRIVATE)
        .SetSkinMode(gpu::SkinMode::OFF)
        .SetNormalizationEnabled(transform.normalize || context.state.fixedFunction.rescaleNormal);
    WriteTransposed(push, NV097_SET_MODEL_VIEW_MATRIX, modelView);
    // The inverse goes as it is: transposed twice, as the NV2A transforms normals with its transpose.
    push.SetInverseModelViewMatrix(0, &inverse[0][0]);
    WriteTransposed(push, NV097_SET_COMPOSITE_MATRIX, composite);
}

// GL's cull face, front face and shade model take the NV2A's values (the 3D class has GL's numbering). A framebuffer
// object's surface is drawn upside down to the window's, which turns the winding of front faces. GL_MULTISAMPLE is the
// antialiasing control of multisampled buffers (every sample mask bit on: GL's coverage values are not applied).
void WriteRaster(const Context &context, gpu::PushBuffer &push)
{
    const PolygonState &polygon = context.state.polygon;
    GLenum frontFace = polygon.frontFace;
    if (!context.surface.bottomUp)
        frontFace = frontFace == GL_CCW ? GL_CW : GL_CCW;
    bool antialiasing = context.state.multisample.enabled && context.surface.samples > 1;
    uint32_t antialiasingControl = NV097_SET_ANTI_ALIASING_CONTROL_SAMPLE_MASK | (antialiasing ? NV097_SET_ANTI_ALIASING_CONTROL_ENABLE : 0);
    push.SetCullFaceEnabled(polygon.cullFace)
        .SetCullFace(static_cast<gpu::CullFace>(polygon.cullFaceMode))
        .SetFrontFace(static_cast<gpu::FrontFace>(frontFace))
        .SetShadeModel(static_cast<gpu::ShadeModel>(polygon.shadeModel))
        .Method(SET_PROVOKING_VERTEX, PROVOKING_VERTEX_LAST)
        .Method(NV097_SET_ANTI_ALIASING_CONTROL, antialiasingControl);
    WritePolygonRaster(context, push);
}

// Without a depth buffer the colour buffer stands in for it, so the depth test and writes stay off.
void WriteDepth(const Context &context, gpu::PushBuffer &push)
{
    const DepthState &depth = context.state.depth;
    push.SetDepthTestEnabled(depth.test && context.surface.hasDepth)
        .SetDepthFunction(static_cast<gpu::CompareFunction>(depth.function))
        .SetDepthMask(depth.writeMask && context.surface.hasDepth);
}

// No channel without a colour buffer to draw (a draw buffer of GL_NONE: the surface's colour buffer is a stand-in);
// every channel while a query counts a draw that writes nothing (sync/sync.h).
void WriteColorMask(const Context &context, gpu::PushBuffer &push)
{
    const bool *mask = context.state.color.colorMask;
    uint32_t channels = (mask[0] ? gpu::COLOR_MASK_RED : 0) | (mask[1] ? gpu::COLOR_MASK_GREEN : 0) | (mask[2] ? gpu::COLOR_MASK_BLUE : 0)
                        | (mask[3] ? gpu::COLOR_MASK_ALPHA : 0);
    if (!context.surface.hasColor)
        channels = 0;
    if (CountsPixelsOnly(context))
        channels = gpu::COLOR_MASK_RED | gpu::COLOR_MASK_GREEN | gpu::COLOR_MASK_BLUE | gpu::COLOR_MASK_ALPHA;
    push.SetColorMask(channels);
}

// The window clip rectangle: type 0 keeps the pixels inside it; its maximum is inclusive. An empty rectangle is never
// sent (the draws are skipped instead).
void WriteWindowClip(gpu::PushBuffer &push, const SurfaceRectangle &clip)
{
    push.Method(NV097_SET_WINDOW_CLIP_TYPE, 0)
        .Method(NV097_SET_WINDOW_CLIP_HORIZONTAL, ((clip.x + clip.width - 1) << 16) | clip.x)
        .Method(NV097_SET_WINDOW_CLIP_VERTICAL, ((clip.y + clip.height - 1) << 16) | clip.y);
}

// The draws' window clip (DrawClipRectangle).
void WriteScissor(const Context &context, gpu::PushBuffer &push)
{
    SurfaceRectangle clip = DrawClipRectangle(context);
    if (clip.width == 0 || clip.height == 0)
        return;
    WriteWindowClip(push, clip);
}

// --- Clearing

// A colour channel of 0 to 1 as an integer of bits bits.
uint32_t ChannelBits(GLfloat value, int bits)
{
    float maximum = static_cast<float>((1u << bits) - 1);
    return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * maximum));
}

// The clear colour in the surface's format.
uint32_t PackColor(uint32_t surfaceFormat, const GLfloat color[4])
{
    switch (surfaceFormat) {
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5:
        return (ChannelBits(color[0], 5) << 11) | (ChannelBits(color[1], 6) << 5) | ChannelBits(color[2], 5);
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5:
        return (ChannelBits(color[0], 5) << 10) | (ChannelBits(color[1], 5) << 5) | ChannelBits(color[2], 5);
    default:
        return (ChannelBits(color[3], 8) << 24) | (ChannelBits(color[0], 8) << 16) | (ChannelBits(color[1], 8) << 8) | ChannelBits(color[2], 8);
    }
}

// The depth and stencil clear value of the 24-bit depth, 8-bit stencil buffer (or the 16-bit depth buffer).
uint32_t PackDepthStencil(const Context &context, int stencil)
{
    float maximum = context.surface.depthMaximum;
    uint32_t depth = static_cast<uint32_t>(std::lround(std::clamp(context.state.depth.clearValue, 0.0f, 1.0f) * maximum));
    if (maximum <= static_cast<float>(0xFFFF))
        return depth;
    return (depth << 8) | (static_cast<uint32_t>(stencil) & 0xFF);
}

// A depth clear of a Z24S8 buffer clears its stencil too, to the one value it holds, while GL has not let a draw write
// it: the GPU then stores the cleared buffer compressed, which a depth-only clear does not do (the hardware's
// documentation; measured in tests/gl_depth_culling). A stencil clear over the whole surface makes the stencil uniform
// again. Returns the planes to clear and sets stencil to the stencil value to clear with.
uint32_t PlanDepthStencilClear(Context &context, uint32_t planes, SurfaceRectangle rectangle, int &stencil)
{
    stencil = context.state.stencil.clearValue & 0xFF;
    StencilContent *content = context.surface.hasStencil ? TargetStencilContent(context) : nullptr;
    if (content == nullptr)
        return planes;
    if ((planes & gpu::CLEAR_STENCIL) != 0) {
        bool whole = rectangle.x == 0 && rectangle.y == 0 && rectangle.width == context.surface.width && rectangle.height == context.surface.height;
        if (whole || (content->uniform && content->value == stencil)) {
            content->uniform = true;
            content->value = stencil;
        } else {
            content->uniform = false;
        }
        return planes;
    }
    if ((planes & gpu::CLEAR_DEPTH) == 0 || !content->uniform)
        return planes;
    if (content->value < 0)
        content->value = stencil;
    stencil = content->value;
    return planes | gpu::CLEAR_STENCIL;
}

// The CLEAR_SURFACE planes for mask, through the write masks; 0 when nothing is to be cleared.
uint32_t ClearPlanes(const Context &context, GLbitfield mask)
{
    uint32_t planes = 0;
    if ((mask & GL_COLOR_BUFFER_BIT) != 0 && context.surface.hasColor) {
        const bool *colorMask = context.state.color.colorMask;
        planes |= (colorMask[0] ? gpu::CLEAR_RED : 0) | (colorMask[1] ? gpu::CLEAR_GREEN : 0) | (colorMask[2] ? gpu::CLEAR_BLUE : 0)
                  | (colorMask[3] ? gpu::CLEAR_ALPHA : 0);
    }
    if ((mask & GL_DEPTH_BUFFER_BIT) != 0 && context.state.depth.writeMask && context.surface.hasDepth)
        planes |= gpu::CLEAR_DEPTH;
    // The hardware clears all eight stencil bits: a partial write mask clears them all.
    if ((mask & GL_STENCIL_BUFFER_BIT) != 0 && context.surface.hasStencil && (context.state.stencil.writeMask & 0xFF) != 0)
        planes |= gpu::CLEAR_STENCIL;
    return planes;
}

}  // namespace

void ViewportMatrix(const Context &context, mat4 viewport)
{
    const TransformState &transform = context.state.transform;
    auto x = static_cast<float>(transform.viewport[0]);
    auto y = static_cast<float>(transform.viewport[1]);
    auto width = static_cast<float>(transform.viewport[2]);
    auto height = static_cast<float>(transform.viewport[3]);
    float zNear = transform.depthRange[0] * context.surface.depthMaximum;
    float zFar = transform.depthRange[1] * context.surface.depthMaximum;
    glm_mat4_identity(viewport);
    viewport[0][0] = width / 2.0f;
    viewport[2][2] = (zFar - zNear) / 2.0f;
    viewport[3][0] = x + width / 2.0f;
    viewport[3][2] = (zFar + zNear) / 2.0f;
    // The window's rows go down from its top; a framebuffer object's go up from its first line, as GL's do.
    if (context.surface.bottomUp) {
        viewport[1][1] = -height / 2.0f;
        viewport[3][1] = static_cast<float>(context.surface.height) - y - height / 2.0f;
    } else {
        viewport[1][1] = height / 2.0f;
        viewport[3][1] = y + height / 2.0f;
    }
}

// --- Claiming the GPU and the dirty groups

void ClaimGpu(Context &context)
{
    if (gpu::ClaimState(context.owner))
        context.dirty = ALL_DIRTY;
    ResolveFixedFunctionDependencies(context);
    // A query's counting-only draws change the colour mask and blend (sync/sync.h).
    bool countingOnly = CountsPixelsOnly(context);
    if (countingOnly != context.sync->countingOnlyEmitted) {
        context.sync->countingOnlyEmitted = countingOnly;
        context.MarkDirty(Dirty::COLOR_MASK);
        context.MarkDirty(Dirty::BLEND);
    }
    if (!context.IsDirty(Dirty::SURFACE))
        return;
    TargetSurface(context);
    context.ClearDirty(Dirty::SURFACE);
    // Targeting a buffer sets the depth buffer's control word.
    context.MarkDirty(Dirty::VIEWPORT);
}

size_t DirtyStateWords(const Context &context)
{
    size_t words = 0;
    for (const GroupWords &group : GROUP_WORDS) {
        if (context.IsDirty(group.group))
            words += group.words;
    }
    // The vertex program, written last.
    words += VertexProgramWords(context);
    return words;
}

void WriteDirtyState(Context &context, gpu::PushBuffer &push)
{
    // Another client drew, or the GL's own passes did: the vertex setup is sent again in full.
    if (context.IsDirty(Dirty::VERTEX_SETUP))
        context.vertexSetup = VertexSetupCache{};
    if (context.IsDirty(Dirty::VIEWPORT))
        WriteViewport(context, push);
    // A vertex program replaces the fixed-function transform (VertexProgramModeChanged marks it again when it ends).
    if (context.IsDirty(Dirty::TRANSFORM) && !VertexProgramActive(context))
        WriteTransform(context, push);
    if (context.IsDirty(Dirty::TEXTURE_MATRICES))
        WriteTextureMatrices(context, push);
    if (context.IsDirty(Dirty::TEXTURE_GENERATION))
        WriteTextureGeneration(context, push);
    if (context.IsDirty(Dirty::LIGHTS))
        WriteLighting(context, push);
    if (context.IsDirty(Dirty::FOG))
        WriteFog(context, push);
    if (context.IsDirty(Dirty::TEXTURE_UNITS))
        WriteTextureUnits(context, push);
    else if (context.IsDirty(Dirty::TEXTURE_BINDINGS))
        WriteReboundTextureStages(context, push);
    if (context.IsDirty(Dirty::COMBINERS)) {
        // The texture environments' stages (their result in spare 0), then the fixed function's final combiner (fog,
        // colour sum) and the clip planes' stages among those the textures leave free.
        PrepareTextureCombiners(context);
        PrepareFixedFunctionCombiners(context);
        // NV_register_combiners replaces both, and the constant eye vector goes with them (emit/emit_combiners.cpp).
        ApplyRegisterCombiners(context, context.combiners);
        context.combiners.Write(push);
        WritePixelPipeline(context, push);
    } else if (context.IsDirty(Dirty::COMBINER_CONSTANTS) && ApplyRegisterCombinerConstants(context, context.combiners)) {
        context.combiners.WriteConstants(push);
    }
    if (context.IsDirty(Dirty::CLIP_PLANES))
        WriteClipPlanes(context, push);
    if (context.IsDirty(Dirty::RASTER))
        WriteRaster(context, push);
    if (context.IsDirty(Dirty::POINTS_AND_LINES))
        WritePointsAndLines(context, push);
    if (context.IsDirty(Dirty::STIPPLE))
        WriteStipple(context, push);
    if (context.IsDirty(Dirty::BLEND))
        WriteBlend(context, push);
    if (context.IsDirty(Dirty::DEPTH))
        WriteDepth(context, push);
    if (context.IsDirty(Dirty::STENCIL))
        WriteStencil(context, push);
    if (context.IsDirty(Dirty::ALPHA_TEST))
        WriteAlphaTest(context, push);
    if (context.IsDirty(Dirty::COLOR_MASK))
        WriteColorMask(context, push);
    if (context.IsDirty(Dirty::LOGIC_OPERATION))
        WriteLogicOperation(context, push);
    if (context.IsDirty(Dirty::SCISSOR))
        WriteScissor(context, push);
    // The vertex program, after the fixed-function groups whose transform mode, viewport constants and
    // lighting switches it overrides.
    if (context.dirty != 0)
        WriteVertexProgram(context, push);
    // SURFACE is ClaimGpu's: it is clean here.
    context.dirty = 0;
    context.reboundStages = 0;
}

SurfaceRectangle ScissorRectangle(const Context &context)
{
    if (!context.state.scissor.test)
        return SurfaceRectangle{0, 0, context.surface.width, context.surface.height};
    return BoxRectangle(context, context.state.scissor.box);
}

SurfaceRectangle DrawClipRectangle(const Context &context)
{
    SurfaceRectangle scissor = ScissorRectangle(context);
    SurfaceRectangle viewport = BoxRectangle(context, context.state.transform.viewport);
    uint32_t left = std::max(scissor.x, viewport.x);
    uint32_t top = std::max(scissor.y, viewport.y);
    uint32_t right = std::min(scissor.x + scissor.width, viewport.x + viewport.width);
    uint32_t bottom = std::min(scissor.y + scissor.height, viewport.y + viewport.height);
    if (right <= left || bottom <= top)
        return SurfaceRectangle{0, 0, 0, 0};
    return SurfaceRectangle{left, top, right - left, bottom - top};
}

bool WritesNothing(const Context &context)
{
    const bool *mask = context.state.color.colorMask;
    bool writesColor = (mask[0] || mask[1] || mask[2] || mask[3]) && context.surface.hasColor;
    const DepthState &depth = context.state.depth;
    bool writesDepth = depth.test && depth.writeMask && context.surface.hasDepth;
    return !writesColor && !writesDepth && !DrawWritesStencil(context);
}

bool DrawWritesNothing(const Context &context)
{
    return WritesNothing(context) && !PixelQueryActive(context);
}

bool CountsPixelsOnly(const Context &context)
{
    return WritesNothing(context) && PixelQueryActive(context);
}

bool SurfaceAcceptsDraws(Context &context)
{
    if (!IsSurfaceComplete(context))
        return false;
    SurfaceRectangle clip = DrawClipRectangle(context);
    return clip.width != 0 && clip.height != 0 && !DrawWritesNothing(context);
}

// The clear values go in the block that clears: the driver's software methods overwrite them.
void Clear(Context &context, GLbitfield mask)
{
    if (!IsSurfaceComplete(context))
        return;
    if (context.surface.swizzled || context.surface.colorStandIn) {
        ClearByDrawing(context, mask);
        return;
    }
    uint32_t planes = ClearPlanes(context, mask);
    SurfaceRectangle rectangle = ScissorRectangle(context);
    if (planes == 0 || rectangle.width == 0 || rectangle.height == 0)
        return;
    int stencil = 0;
    planes = PlanDepthStencilClear(context, planes, rectangle, stencil);
    ClaimGpu(context);
    MarkAttachmentsUsed(context);
    constexpr size_t CLEAR_WORDS = 10;
    constexpr size_t WINDOW_CLIP_WORDS = 6;
    gpu::PushBuffer push = gpu::Reserve(DirtyStateWords(context) + CLEAR_WORDS + WINDOW_CLIP_WORDS);
    WriteDirtyState(context, push);
    // The viewport does not limit a clear: while the draws' window clip is smaller than the scissor box, the clear takes
    // the scissor box's and the next draw sets the draws' again.
    SurfaceRectangle drawClip = DrawClipRectangle(context);
    if (drawClip.x != rectangle.x || drawClip.y != rectangle.y || drawClip.width != rectangle.width || drawClip.height != rectangle.height) {
        WriteWindowClip(push, rectangle);
        context.MarkDirty(Dirty::SCISSOR);
    }
    push.SetClearRectangleHorizontal(rectangle.x, rectangle.x + rectangle.width)
        .SetClearRectangleVertical(rectangle.y, rectangle.y + rectangle.height)
        .SetDepthStencilClearValue(PackDepthStencil(context, stencil))
        .SetColorClearValue(PackColor(context.surface.colorFormat, context.state.color.clearColor))
        .ClearSurface(planes);
    gpu::EndPush(push);
}

}  // namespace xodk::graphics::gl
