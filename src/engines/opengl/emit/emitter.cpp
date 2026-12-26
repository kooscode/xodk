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
#include "engines/opengl/state/rounding.h"
#include "engines/opengl/state/same_words.h"
#include "engines/opengl/statistics/profile_targets.h"
#include "engines/opengl/sync/sync.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <xodk/profile/profile.hpp>
#include <xodk/debug/output.hpp>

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
    {Dirty::COMBINER_MODE, COMBINERS_WORDS},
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
    auto surfaceWidth = static_cast<int32_t>(surface.width);
    auto surfaceHeight = static_cast<int32_t>(surface.height);
    // The box held to a range far beyond any surface, where its sums fit 32 bits: cut to the surface, the result is
    // the same (every draw works this out, and 64-bit sums are slow on the console's processor).
    constexpr int32_t FAR = 1 << 24;
    int32_t x = std::clamp<int32_t>(box[0], -FAR, FAR);
    int32_t y = std::clamp<int32_t>(box[1], -FAR, FAR);
    int32_t width = std::clamp<int32_t>(box[2], 0, FAR);
    int32_t height = std::clamp<int32_t>(box[3], 0, FAR);
    int32_t left = std::clamp(x, 0, surfaceWidth);
    int32_t right = std::clamp(x + width, 0, surfaceWidth);
    // GL's y counts up from the bottom: the window's last line, a framebuffer object's first.
    int32_t top = std::clamp(surfaceHeight - (y + height), 0, surfaceHeight);
    int32_t bottom = std::clamp(surfaceHeight - y, 0, surfaceHeight);
    if (!surface.bottomUp) {
        top = std::clamp(y, 0, surfaceHeight);
        bottom = std::clamp(y + height, 0, surfaceHeight);
    }
    if (right <= left || bottom <= top)
        return SurfaceRectangle{0, 0, 0, 0};
    return SurfaceRectangle{static_cast<uint32_t>(left), static_cast<uint32_t>(top), static_cast<uint32_t>(right - left),
                            static_cast<uint32_t>(bottom - top)};
}

// --- The groups

// The depth range in the depth buffer's units: the window depths of the near and far planes, for the viewport
// transform, and the cull bounds. The GPU discards fragments whose window depth lies outside the cull bounds
// (SET_ZMIN_MAX_CONTROL in cull mode), which is how GL's near and far clipping is done. Depths are computed in single
// precision (z / w after the composite matrix), with errors of a few depth units, so a zero-width range (glDepthRange(1, 1),
// used to draw skies at the far plane) would discard an arbitrary part of each primitive (seen on a 1.6, where
// glDepthRange(0.999, 0.9999) drew whole). A range narrower than 2 x DEPTH_RANGE_MARGIN keeps its depth but gets cull bounds
// DEPTH_RANGE_MARGIN either side, moved inwards with the depth itself at 0 and at the buffer's maximum so the bounds stay
// representable. Wider ranges are sent as they are.
struct WindowDepth {
    float zNear;
    float zFar;
    float cullMinimum;
    float cullMaximum;
};

// DEPTH_RANGE_MARGIN, as a share of the depth buffer's range, and at least this many units (Z16).
constexpr float DEPTH_RANGE_MARGIN_SHARE = 1.0f / 65536.0f;
constexpr float DEPTH_RANGE_MARGIN_UNITS = 4.0f;

WindowDepth WindowDepthRange(const Context &context)
{
    const float maximum = context.surface.depthMaximum;
    const GLfloat *range = context.state.transform.depthRange;
    WindowDepth depth{range[0] * maximum, range[1] * maximum, 0.0f, 0.0f};
    float low = std::min(depth.zNear, depth.zFar);
    float high = std::max(depth.zNear, depth.zFar);
    float margin = std::max(maximum * DEPTH_RANGE_MARGIN_SHARE, DEPTH_RANGE_MARGIN_UNITS);
    if (high - low >= 2.0f * margin) {
        depth.cullMinimum = low;
        depth.cullMaximum = high;
        return depth;
    }
    float middle = (low + high) / 2.0f;
    float shift = std::clamp(middle, margin, maximum - margin) - middle;
    depth.zNear += shift;
    depth.zFar += shift;
    depth.cullMinimum = std::max(low + shift - margin, 0.0f);
    depth.cullMaximum = std::min(high + shift + margin, maximum);
    return depth;
}

// A cglm matrix (columns) as the NV2A takes it (rows).
void WriteTransposed(gpu::PushBuffer &push, uint32_t method, const mat4 &matrix)
{
    mat4 rows;
    glm_mat4_transpose_to(const_cast<vec4 *>(matrix), rows);
    push.Matrix4x4(method, &rows[0][0]);
}

// The depth buffer's control and the depth range as cull bounds, in the depth buffer's units (WindowDepthRange). The
// viewport transform itself is all in the composite matrix (WriteTransform), so the viewport offset and scale are
// neutral.
void WriteViewport(const Context &context, gpu::PushBuffer &push)
{
    WindowDepth depth = WindowDepthRange(context);
    // Stencil writes and perspective-correct texturing; fixed-point Z depth (not W), as GL has it; no YCbCr conversion
    // (the NV2A converts YUY2 and UYVY textures to RGB only when CONTROL0 asks). Depth compression stays on: it applies
    // only to depth buffers in tiles with compression tags (gpu::AllocateDepthBuffer).
    push.SetControl0(true, false, false, true, false)
        .Method(NV097_SET_ZMIN_MAX_CONTROL, 1)
        .Method(NV097_SET_COMPRESS_ZBUFFER_EN, 1)
        .SetClipMin(depth.cullMinimum)
        .SetClipMax(depth.cullMaximum)
        .SetViewportOffset(0.0f, 0.0f, 0.0f, 0.0f)
        .SetViewportScale(1.0f, 1.0f, 1.0f, 1.0f);
}

// The fixed function's transform mode, without its matrices. It runs in the privileged range, as the GPU's start leaves
// it and SDL's renderer, shader::UseFixedFunction and nxdk_pgraph_tests send it. xemu ignores the range; the 1.6 drew
// nothing while the user range was sent (2026-11-26; tests/gl_hw_probe tells the two apart).
void WriteTransformMode(const Context &context, gpu::PushBuffer &push)
{
    push.SetTransformMode(gpu::TransformMode::FIXED, gpu::TransformRange::PRIVATE)
        .SetSkinMode(gpu::SkinMode::OFF)
        .SetNormalizationEnabled(context.state.transform.normalize || context.state.fixedFunction.rescaleNormal);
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
    if (!memo.known || !SameWords(memo.viewport, viewport) || !SameWords(memo.projection, projection)) {
        glm_mat4_copy(viewport, memo.viewport);
        glm_mat4_copy(const_cast<vec4 *>(projection), memo.projection);
        glm_mat4_mul(viewport, memo.projection, memo.product);
        memo.known = true;
    }
    mat4 composite;
    glm_mat4_mul(memo.product, modelView, composite);
    mat4 inverse;
    glm_mat4_inv(modelView, inverse);

    WriteTransformMode(context, push);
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
    return static_cast<uint32_t>(RoundToInteger(std::clamp(value, 0.0f, 1.0f) * maximum));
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
    uint32_t depth = static_cast<uint32_t>(RoundToInteger(std::clamp(context.state.depth.clearValue, 0.0f, 1.0f) * maximum));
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

// context.combiners for a draw: the set-up built before for this mode and these textures when nothing else changed
// since (COMBINER_MODE alone), else the texture environments' stages (their result in spare 0), then the fixed function's final combiner
// (fog, colour sum) and the clip planes' stages among those the textures leave free; NV_register_combiners replaces
// both, and the constant eye vector goes with them (emit/emit_combiners.cpp).
// The serial number of the register combiners' current wiring (CombinerWirings), found or given one when a wiring call
// changed it.
uint32_t CurrentCombinerWiring(Context &context)
{
    CombinerSetupCache &cache = context.combinerSetups;
    if (cache.currentWiring != 0)
        return cache.currentWiring;
    if (cache.wirings == nullptr)
        cache.wirings = std::make_unique<CombinerWirings>();
    CombinerWirings &wirings = *cache.wirings;
    const RegisterCombinerState &state = context.state.registerCombiners;
    uint32_t hash = CombinerWiringHash(state);
    for (const CombinerWirings::Entry &entry : wirings.entries) {
        if (entry.serial != 0 && entry.hash == hash && SameCombinerWiring(*entry.state, state)) {
            cache.currentWiring = entry.serial;
            return entry.serial;
        }
    }
    // A new wiring takes the oldest slot and a serial no kept set-up holds.
    CombinerWirings::Entry &entry = wirings.entries[wirings.next];
    wirings.next = (wirings.next + 1) % CombinerWirings::ENTRIES;
    entry.serial = wirings.nextSerial;
    wirings.nextSerial = wirings.nextSerial == UINT32_MAX ? 1 : wirings.nextSerial + 1;
    entry.hash = hash;
    if (entry.state == nullptr)
        entry.state = std::make_unique<RegisterCombinerState>(state);
    else
        *entry.state = state;
    cache.currentWiring = entry.serial;
    return entry.serial;
}

// How the draw's combiner set-up came (BuildCombiners).
struct CombinerSetupChoice {
    // The set-up is the one the GPU holds: only its constants may need sending.
    bool onGpu = false;
    // The kept entry it is (its encoded words), -1 for a set-up that is not kept.
    int entry = -1;
    // A kept set-up taken again (false: built now).
    bool replayed = false;
};

// Puts the set-up the draw needs in context.combiners: kept, or built and kept.
CombinerSetupChoice BuildCombiners(Context &context)
{
    CombinerSetupCache &cache = context.combinerSetups;
    // Another client drew, or the GL's own passes did (only ALL_DIRTY marks VERTEX_SETUP): the GPU's set-up is unknown.
    if (context.IsDirty(Dirty::VERTEX_SETUP))
        cache.appliedIndex = -1;
    const TextureUnit *units = context.state.texture.units;
    bool reusable = CombinerSetupReusable(context);
    CombinerSetupCache::Key key;
    if (reusable) {
        key.generation = cache.generation;
        key.mode = CombinerSetupMode(context);
        for (int unit = 0; unit < TEXTURE_UNITS; unit++)
            key.signatures[unit] = StageSignatureOf(context, unit);
        for (int unit = 0; unit < TEXTURE_UNITS; unit++)
            key.environmentHashes[unit] = units[unit].environmentHash;
        key.wiring = context.state.registerCombiners.enabled ? CurrentCombinerWiring(context) : 0;
        for (int index = 0; index < CombinerSetupCache::ENTRIES; index++) {
            const CombinerSetupCache::Key &kept = cache.keys[index];
            if (kept.generation != key.generation || kept.mode != key.mode || kept.wiring != key.wiring
                || !SameWords(key.environmentHashes, kept.environmentHashes)
                || !std::equal(std::begin(key.signatures), std::end(key.signatures), std::begin(kept.signatures)))
                continue;
            const CombinerSetupCache::Entry &entry = cache.entries[index];
            bool sameEnvironments = true;
            for (int unit = 0; unit < TEXTURE_UNITS && sameEnvironments; unit++)
                sameEnvironments = entry.environments[unit] == units[unit].environment;
            if (!sameEnvironments)
                continue;
            bool onGpu = index == cache.appliedIndex;
            if (!onGpu)
                context.combiners = entry.setup;
            cache.appliedIndex = index;
            NoteReusedCombinerSetup(context);
            // The register combiners' constants change without COMBINERS (COMBINER_CONSTANTS).
            static_cast<void>(ApplyRegisterCombinerConstants(context, context.combiners));
            return CombinerSetupChoice{onGpu, index, true};
        }
    }
    PrepareTextureCombiners(context);
    PrepareFixedFunctionCombiners(context);
    ApplyRegisterCombiners(context, context.combiners);
    cache.appliedIndex = -1;
    if (!reusable)
        return CombinerSetupChoice{};
    int index = cache.next;
    cache.appliedIndex = index;
    cache.next = (cache.next + 1) % CombinerSetupCache::ENTRIES;
    cache.keys[index] = key;
    CombinerSetupCache::Entry &entry = cache.entries[index];
    entry.profileNumber = 0;
    entry.profileEpoch = 0;
    entry.profileValue = 0;
    entry.profileStageCount = 0;
    entry.profileAnalyzed = false;
    for (int unit = 0; unit < TEXTURE_UNITS; unit++)
        entry.environments[unit] = units[unit].environment;
    entry.setup = context.combiners;
    gpu::PushBuffer encoder(cache.encoded->words[index]);
    context.combiners.Write(encoder);
    cache.encoded->counts[index] = static_cast<uint16_t>(encoder.Cursor() - cache.encoded->words[index]);
    return CombinerSetupChoice{false, index, false};
}

// The profiler's names for the dirty groups a draw sent (profile::DrawGroup bits).
uint16_t DrawGroupsOf(uint64_t dirty)
{
    struct Mapping {
        uint64_t groups;
        profile::DrawGroup named;
    };
    auto bits = [](std::initializer_list<Dirty> groups) {
        uint64_t mask = 0;
        for (Dirty group : groups)
            mask |= static_cast<uint64_t>(group);
        return mask;
    };
    const Mapping mappings[] = {
        {bits({Dirty::TRANSFORM, Dirty::FIXED_FUNCTION_MODE}), profile::DrawGroup::TRANSFORM},
        {bits({Dirty::TEXTURE_MATRICES, Dirty::TEXTURE_GENERATION}), profile::DrawGroup::TEXTURE_MATRICES},
        {bits({Dirty::LIGHTS}), profile::DrawGroup::LIGHTS},
        {bits({Dirty::FOG}), profile::DrawGroup::FOG},
        {bits({Dirty::TEXTURE_UNITS, Dirty::TEXTURE_BINDINGS}), profile::DrawGroup::TEXTURE_STAGES},
        {bits({Dirty::COMBINERS, Dirty::COMBINER_MODE}), profile::DrawGroup::COMBINERS},
        {bits({Dirty::COMBINER_CONSTANTS}), profile::DrawGroup::COMBINER_CONSTANTS},
        {bits({Dirty::RASTER, Dirty::POINTS_AND_LINES, Dirty::STIPPLE}), profile::DrawGroup::RASTER},
        {bits({Dirty::BLEND, Dirty::COLOR_MASK, Dirty::LOGIC_OPERATION, Dirty::ALPHA_TEST}), profile::DrawGroup::BLEND},
        {bits({Dirty::DEPTH}), profile::DrawGroup::DEPTH},
        {bits({Dirty::STENCIL}), profile::DrawGroup::STENCIL},
        {bits({Dirty::SCISSOR, Dirty::CLIP_PLANES}), profile::DrawGroup::SCISSOR},
        {bits({Dirty::VERTEX_PROGRAM}), profile::DrawGroup::VERTEX_PROGRAM},
        {bits({Dirty::PROGRAM_CONSTANTS}), profile::DrawGroup::PROGRAM_CONSTANTS},
        {bits({Dirty::VIEWPORT}), profile::DrawGroup::VIEWPORT},
        {bits({Dirty::SURFACE, Dirty::VERTEX_SETUP, Dirty::PROGRAM_RESIDENCY}), profile::DrawGroup::OTHER},
    };
    uint16_t named = 0;
    for (const Mapping &mapping : mappings) {
        if ((dirty & mapping.groups) != 0)
            named = static_cast<uint16_t>(named | (1u << static_cast<int>(mapping.named)));
    }
    return named;
}

}  // namespace

void ViewportMatrix(const Context &context, mat4 viewport)
{
    const TransformState &transform = context.state.transform;
    auto x = static_cast<float>(transform.viewport[0]);
    auto y = static_cast<float>(transform.viewport[1]);
    auto width = static_cast<float>(transform.viewport[2]);
    auto height = static_cast<float>(transform.viewport[3]);
    WindowDepth depth = WindowDepthRange(context);
    float zNear = depth.zNear;
    float zFar = depth.zFar;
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

// Brings the what-if switches the draw being made sees up to date: the request from the profiler's epoch, and the
// effective mask for this draw (a nonzero site limits the switches to the draws it made; internal passes see none).
// Every change marks the state groups the switches affect dirty.
void SyncWhatIf(Context &context)
{
    int epoch = profile::WhatIfEpoch();
    if (epoch != static_cast<int>(context.whatIfEpoch)) {
        context.whatIfEpoch = static_cast<uint32_t>(epoch);
        context.whatIfMask = profile::WhatIfMask();
        context.whatIfSite = profile::WhatIfSite();
    }
    uint32_t mask = context.whatIfMask;
    if (context.whatIfSuspended != 0 || (context.whatIfSite != 0 && profile::detail::drawCallSite != context.whatIfSite))
        mask = 0;
    if (mask == context.whatIfAppliedMask)
        return;
    uint32_t changed = context.whatIfAppliedMask ^ mask;
    context.whatIfAppliedMask = mask;
    if ((changed & WHAT_IF_ONE_PIXEL_SCISSOR) != 0)
        context.MarkDirty(Dirty::SCISSOR);
    if ((changed & (WHAT_IF_TINY_TEXTURES | WHAT_IF_ANISOTROPY_OFF | WHAT_IF_NEAREST_FILTERING)) != 0)
        context.MarkDirty(Dirty::TEXTURE_UNITS);
    if ((changed & WHAT_IF_ONE_COMBINER_STAGE) != 0) {
        InvalidateCombinerSetups(context);
        context.MarkDirty(Dirty::COMBINERS);
    }
    if ((changed & WHAT_IF_DEPTH_CULLING_OFF) != 0)
        context.MarkDirty(Dirty::STENCIL);
    if ((changed & WHAT_IF_BLEND_OFF) != 0)
        context.MarkDirty(Dirty::BLEND);
}

uint32_t WhatIfMaskOf(const Context &context)
{
    return context.whatIfSuspended != 0 ? 0 : context.whatIfAppliedMask;
}

bool WhatIfSkipsDraw(Context &context)
{
    SyncWhatIf(context);
    return (context.whatIfAppliedMask & WHAT_IF_SKIP_DRAWS) != 0;
}

void ClaimGpu(Context &context)
{
    SyncWhatIf(context);
    if (context.whatIfSuspended == 0)
        RecordTargetForProfile(context);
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

namespace {

// WriteDirtyState's work, made twice: MEASURED adds the profiler's measure of the draw (DrawMeasure: the groups sent, and
// the stages', combiners' and program's cycles). The plain one is the code draws run when nothing records: tests made
// at run time in it cost 0.8 to 2.7 microseconds a draw on a 1.4 (tests/gl_draw_cost).
template <bool MEASURED>
void WriteDirtyGroups(Context &context, gpu::PushBuffer &push)
{
    DrawMeasure &measure = context.drawMeasure;
    uint64_t lap = 0;
    if constexpr (MEASURED) {
        measure.groups |= DrawGroupsOf(context.dirty);
        lap = __builtin_ia32_rdtsc();
    }
    auto addLap = [&lap](uint64_t &part) {
        if constexpr (MEASURED) {
            uint64_t now = __builtin_ia32_rdtsc();
            part += now - lap;
            lap = now;
        }
    };
    // Another client drew, or the GL's own passes did: the vertex setup is sent again in full.
    if (context.IsDirty(Dirty::VERTEX_SETUP))
        context.vertexSetup = VertexSetupCache{};
    if (context.IsDirty(Dirty::VIEWPORT))
        WriteViewport(context, push);
    // A vertex program replaces the fixed-function transform: changes made meanwhile go when draws go back to it
    // (VertexProgramModeChanged).
    bool programActive = VertexProgramActive(context);
    if (programActive && (context.IsDirty(Dirty::TRANSFORM) || context.IsDirty(Dirty::VIEWPORT)))
        context.vertexProgram.transformChangedUnderProgram = true;
    if (!programActive && context.IsDirty(Dirty::TRANSFORM))
        WriteTransform(context, push);
    else if (!programActive && context.IsDirty(Dirty::FIXED_FUNCTION_MODE))
        WriteTransformMode(context, push);
    if (context.IsDirty(Dirty::TEXTURE_MATRICES))
        WriteTextureMatrices(context, push);
    if (context.IsDirty(Dirty::TEXTURE_GENERATION))
        WriteTextureGeneration(context, push);
    if (context.IsDirty(Dirty::LIGHTS))
        WriteLighting(context, push);
    else if (!programActive && context.IsDirty(Dirty::FIXED_FUNCTION_MODE))
        WriteLightingSwitches(context, push);
    if (context.IsDirty(Dirty::FOG))
        WriteFog(context, push);
    uint64_t ignored = 0;
    addLap(ignored);
    if (context.IsDirty(Dirty::TEXTURE_UNITS))
        WriteTextureUnits(context, push);
    else if (context.IsDirty(Dirty::TEXTURE_BINDINGS))
        WriteReboundTextureStages(context, push);
    addLap(measure.stages);
    if ((WhatIfMaskOf(context) & WHAT_IF_ONE_COMBINER_STAGE) != 0) {
        if (context.IsDirty(Dirty::COMBINERS) || context.IsDirty(Dirty::COMBINER_MODE)) {
            shader::PixelSetup &setup = context.combiners;
            setup = shader::PixelSetup{};
            setup.stageCount = 1;
            setup.constantsPerStage = true;
            shader::CombinerStage &stage = setup.stages[0];
            stage.rgb.a = shader::CombinerInput{shader::CombinerRegister::TEXTURE_0, false, shader::InputMapping::UNSIGNED_IDENTITY};
            stage.rgb.b = shader::CombinerInput{shader::CombinerRegister::DIFFUSE, false, shader::InputMapping::UNSIGNED_IDENTITY};
            stage.rgb.sumOutput = shader::CombinerRegister::SPARE_0;
            stage.alpha.a = shader::CombinerInput{shader::CombinerRegister::TEXTURE_0, true, shader::InputMapping::UNSIGNED_IDENTITY};
            stage.alpha.b = shader::CombinerInput{shader::CombinerRegister::DIFFUSE, true, shader::InputMapping::UNSIGNED_IDENTITY};
            stage.alpha.sumOutput = shader::CombinerRegister::SPARE_0;
            shader::FinalCombiner &last = setup.finalCombiner;
            last.d = shader::CombinerInput{shader::CombinerRegister::SPARE_0, false, shader::InputMapping::UNSIGNED_IDENTITY};
            last.g = shader::CombinerInput{shader::CombinerRegister::SPARE_0, true, shader::InputMapping::UNSIGNED_IDENTITY};
            context.combinerSetups.appliedIndex = -1;
            setup.Write(push);
            WritePixelPipeline(context, push);
        }
    } else if (context.IsDirty(Dirty::COMBINERS) || context.IsDirty(Dirty::COMBINER_MODE)) {
        CombinerSetupChoice choice = BuildCombiners(context);
        CombinerSetupCache &setups = context.combinerSetups;
        if (choice.onGpu)
            setups.onGpuCount++;
        else if (choice.entry >= 0 && choice.replayed)
            setups.replayedCount++;
        else
            setups.builtCount++;
        if (choice.onGpu) {
            context.combiners.WriteConstants(push);
        } else if (choice.entry >= 0) {
            // The kept set-up's words, then its constants as they are now (the words hold them as they were kept).
            const CombinerSetupWords &encoded = *context.combinerSetups.encoded;
            push.Words(encoded.words[choice.entry], encoded.counts[choice.entry]);
            context.combiners.WriteConstants(push);
        } else {
            context.combiners.Write(push);
        }
        WritePixelPipeline(context, push);
    } else if (context.IsDirty(Dirty::COMBINER_CONSTANTS) && ApplyRegisterCombinerConstants(context, context.combiners)) {
        context.combiners.WriteConstants(push);
    }
    addLap(measure.combiners);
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
    addLap(ignored);
    // The vertex program, after the fixed-function groups whose transform mode, viewport constants and
    // lighting switches it overrides.
    if (context.dirty != 0)
        WriteVertexProgram(context, push);
    addLap(measure.program);
    // SURFACE is ClaimGpu's: it is clean here.
    context.dirty = 0;
    context.reboundStages = 0;
}

}  // namespace

void WriteDirtyState(Context &context, gpu::PushBuffer &push)
{
    if (context.drawMeasure.on) [[unlikely]]
        WriteDirtyGroups<true>(context, push);
    else
        WriteDirtyGroups<false>(context, push);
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
    if ((WhatIfMaskOf(context) & WHAT_IF_ONE_PIXEL_SCISSOR) != 0) {
        right = std::min(right, left + 1);
        bottom = std::min(bottom, top + 1);
    }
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
    // A title that clears depth with the depth test on counts on a depth buffer: a window made without one draws
    // everything over what is nearer, which looks like a fault of the GPU.
    bool windowWithoutDepth = context.surface.framebufferName == 0 && !context.surface.hasDepth;
    if (windowWithoutDepth && (mask & GL_DEPTH_BUFFER_BIT) != 0 && context.state.depth.test && !context.warnedNoWindowDepth) {
        context.warnedNoWindowDepth = true;
        debug::output::Print("OpenGL: the depth test is on in a window made without a depth buffer (0 depth bits asked for): nothing hides what "
                             "is behind it\n");
    }
    if (context.surface.swizzled || context.surface.colorStandIn) {
        ClearByDrawing(context, mask);
        return;
    }
    uint32_t planes = ClearPlanes(context, mask);
    SurfaceRectangle rectangle = ScissorRectangle(context);
    if (planes == 0 || rectangle.width == 0 || rectangle.height == 0)
        return;
    StencilContent *stencilContent = context.surface.hasStencil ? TargetStencilContent(context) : nullptr;
    int stencil = 0;
    planes = PlanDepthStencilClear(context, planes, rectangle, stencil);
    if ((planes & gpu::CLEAR_DEPTH) != 0 && (planes & gpu::CLEAR_STENCIL) == 0 && stencilContent != nullptr && !stencilContent->uniform)
        NoteDepthOnlyClearAfterStencil(context);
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
