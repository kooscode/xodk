// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The fixed-function groups as NV2A methods. How the NV2A's fixed-function
// vertex pipeline computes lighting, fog, texture coordinates and point sizes is described by xemu
// (hw/xbox/nv2a/pgraph/glsl/vsh-ff.c, read as a description of the hardware) and checked on consoles by
// abaire/nxdk_pgraph_tests (specular, lighting and fog tests); the light and material products follow Mesa's nouveau
// NV20 driver (nv20_state_tnl.c, MIT), which drove the same 3D class on GeForce 3 cards:
//   - lit colour = SCENE_AMBIENT + MATERIAL_EMISSION x (the vertex colour a colour material takes) + the lights' terms,
//     each light's colours premultiplied by the material's unless the colour material takes that term;
//   - SET_SPECULAR_ENABLE off makes the secondary colour (0, 0, 0, 1); LIGHT_CONTROL's separate specular keeps the lit
//     specular in it, otherwise it is added to the primary colour and the vertex's secondary colour passes;
//   - fog factor = bias + scale x distance - 1 (linear), exp2(16 x scale x distance) (exp), exp2(-32 (scale x distance)^2)
//     (exp2), the distance from the eye-space plane (0, 0, -1, 0) (GL's eye looks down -z), its absolute value, the
//     eye-space radius or the fog coordinate;
//   - point size = clamp((1 / sqrt(a + b d + c d^2) + bias) x range + minimum, minimum, minimum + range).
// Clip planes run on texture stages the textures leave free: eye-linear texture coordinate generation with the planes,
// and the stage's CLIP_PLANE mode, which kills a pixel whose coordinate is below 0 (four planes per stage); the NV2A
// runs the stage only while it is enabled, with a texture.

#include "engines/opengl/emit/fixed_function.h"

#include "engines/opengl/emit/emitter.h"

#include "engines/opengl/emit/emit_combiners.h"
#include "engines/opengl/emit/emit_textures.h"
#include "engines/opengl/emit/emit_vertex_program.h"
#include "engines/opengl/emit/emitter.h"
#include "engines/opengl/state/rounding.h"
#include "engines/opengl/texture/textures.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <xodk/debug/output.hpp>

namespace xodk::graphics::gl {

namespace {

// A range no light reaches beyond (the NV2A culls a local light's terms past it).
constexpr float UNLIMITED_RANGE = 1e30f;
// LIGHT_CONTROL's field values (nv2a_methods.h).
constexpr uint32_t LIGHT_CONTROL_SEPARATE_SPECULAR = NV097_SET_LIGHT_CONTROL_V_SEPARATE_SPECULAR;
constexpr uint32_t LIGHT_CONTROL_LOCAL_EYE = NV097_SET_LIGHT_CONTROL_V_LOCALEYE;

// The notes printed once each for what the hardware cannot do.
enum Note : uint32_t {
    NOTE_LINE_STIPPLE = 1u << 0,
    NOTE_SMOOTH_POINTS = 1u << 1,
    NOTE_CLIP_PLANE_STAGES = 1u << 2,
    NOTE_TWO_SIDED_STENCIL_AND_BLEND = 1u << 3,
    NOTE_BLEND_PASSES_STENCIL = 1u << 4,
    NOTE_POINT_SPRITE_UNIT = 1u << 5,
};

uint32_t printedNotes = 0;

void PrintNoteOnce(Note note, const char *text)
{
    if ((printedNotes & note) != 0)
        return;
    printedNotes |= note;
    debug::output::Print("OpenGL: %s\n", text);
}

// --- Values

uint32_t ChannelByte(GLfloat value)
{
    return static_cast<uint32_t>(RoundToInteger(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

// A colour as SET_BLEND_COLOR takes it (0xAARRGGBB).
uint32_t PackArgb(const GLfloat color[4])
{
    return (ChannelByte(color[3]) << 24) | (ChannelByte(color[0]) << 16) | (ChannelByte(color[1]) << 8) | ChannelByte(color[2]);
}

// A colour as SET_FOG_COLOR takes it (0xAABBGGRR).
uint32_t PackAbgr(const GLfloat color[4])
{
    return (ChannelByte(color[3]) << 24) | (ChannelByte(color[2]) << 16) | (ChannelByte(color[1]) << 8) | ChannelByte(color[0]);
}

uint32_t Boolean(bool value)
{
    return value ? 1u : 0u;
}

bool IsIdentity(const mat4 &matrix)
{
    for (int column = 0; column < 4; column++) {
        for (int row = 0; row < 4; row++) {
            if (matrix[column][row] != (column == row ? 1.0f : 0.0f))
                return false;
        }
    }
    return true;
}

// Whether the final combiner adds the secondary colour: lit with GL_SEPARATE_SPECULAR_COLOR, or unlit with
// GL_COLOR_SUM (GL 1.5 §3.9); a vertex program's with GL_COLOR_SUM alone (ARB_vertex_program §3.9).
bool AddsSecondaryColor(const Context &context)
{
    const LightingState &lighting = context.state.fixedFunction.lighting;
    if (lighting.enabled && !VertexProgramActive(context))
        return lighting.colorControl == GL_SEPARATE_SPECULAR_COLOR;
    return lighting.colorSum;
}

uint8_t FinalCombinerKey(const Context &context)
{
    return static_cast<uint8_t>((context.state.fixedFunction.fog.enabled ? 1 : 0) | (AddsSecondaryColor(context) ? 2 : 0));
}

bool AnyClipPlaneEnabled(const Context &context)
{
    const ClipPlaneState &clip = context.state.fixedFunction.clipPlanes;
    return std::any_of(std::begin(clip.enabled), std::end(clip.enabled), [](bool enabled) {
        return enabled;
    });
}

// --- Texture matrices and coordinate generation, per stage

void WriteStageTextureMatrix(const Context &context, uint32_t stage, gpu::PushBuffer &push)
{
    // GL's matrix, scaled to texels for a texture kept linearly (emit/emit_textures.cpp).
    mat4 matrix;
    StageTextureMatrix(context, stage, matrix);
    bool enabled = !IsIdentity(matrix);
    push.SetTextureMatrixEnabled(stage, enabled);
    if (!enabled)
        return;
    // Rows, as the model-view matrix goes (emitter.cpp).
    mat4 rows;
    glm_mat4_transpose_to(matrix, rows);
    push.SetTextureMatrix(stage, &rows[0][0]);
}

// The texture generation plane of coordinate of stage (four floats).
uint32_t TextureGenerationPlaneMethod(uint32_t stage, uint32_t coordinate)
{
    return NV097_SET_TEXGEN_PLANE_S + stage * 64 + coordinate * 16;
}

void WriteStageTextureGeneration(const Context &context, uint32_t stage, gpu::PushBuffer &push)
{
    const TextureGenerationUnit &unit = context.state.fixedFunction.textureGeneration[stage];
    for (uint32_t coordinate = 0; coordinate < GENERATED_COORDINATES; coordinate++) {
        const CoordinateGeneration &generation = unit.coordinates[coordinate];
        auto texture = static_cast<gpu::TextureCoordinate>(coordinate);
        if (!generation.enabled) {
            push.SetTextureGeneration(stage, texture, gpu::TextureGeneration::DISABLE);
            continue;
        }
        // GL's modes are the NV2A's values.
        push.SetTextureGeneration(stage, texture, static_cast<gpu::TextureGeneration>(generation.mode));
        const GLfloat *plane = generation.mode == GL_OBJECT_LINEAR ? generation.objectPlane : generation.eyePlane;
        push.MethodFloats(TextureGenerationPlaneMethod(stage, coordinate), {plane[0], plane[1], plane[2], plane[3]});
    }
}

// --- Lighting

// Whether the colour material takes the material's parameter (GL_AMBIENT, ...) of side (0 front, 1 back).
bool TracksVertexColor(const LightingState &lighting, GLenum parameter, int side)
{
    if (!lighting.colorMaterial)
        return false;
    GLenum face = lighting.colorMaterialFace;
    if (face != GL_FRONT_AND_BACK && face != (side == 0 ? GL_FRONT : GL_BACK))
        return false;
    GLenum tracked = lighting.colorMaterialParameter;
    if (tracked == GL_AMBIENT_AND_DIFFUSE)
        return parameter == GL_AMBIENT || parameter == GL_DIFFUSE;
    return tracked == parameter;
}

gpu::MaterialSource SourceOf(const LightingState &lighting, GLenum parameter, int side)
{
    return TracksVertexColor(lighting, parameter, side) ? gpu::MaterialSource::VERTEX_DIFFUSE : gpu::MaterialSource::MATERIAL;
}

gpu::ColorMaterial ColorMaterialSources(const LightingState &lighting)
{
    return gpu::ColorMaterial{SourceOf(lighting, GL_EMISSION, 0), SourceOf(lighting, GL_AMBIENT, 0), SourceOf(lighting, GL_DIFFUSE, 0),
                              SourceOf(lighting, GL_SPECULAR, 0), SourceOf(lighting, GL_EMISSION, 1), SourceOf(lighting, GL_AMBIENT, 1),
                              SourceOf(lighting, GL_DIFFUSE, 1),  SourceOf(lighting, GL_SPECULAR, 1)};
}

// The scene colour (emission + ambient x the model's ambient) and the factor the tracked vertex colour is multiplied by,
// as Mesa's NV20 driver sets them: a tracked ambient takes the model's ambient, a tracked emission 1.
void WriteMaterial(const LightingState &lighting, int side, gpu::PushBuffer &push)
{
    const Material &material = lighting.materials[side];
    const GLfloat *model = lighting.modelAmbient;
    float scene[3];
    float factor[3];
    for (int channel = 0; channel < 3; channel++) {
        if (TracksVertexColor(lighting, GL_AMBIENT, side)) {
            scene[channel] = material.emission[channel];
            factor[channel] = model[channel];
        } else if (TracksVertexColor(lighting, GL_EMISSION, side)) {
            scene[channel] = material.ambient[channel] * model[channel];
            factor[channel] = 1.0f;
        } else {
            scene[channel] = material.emission[channel] + material.ambient[channel] * model[channel];
            factor[channel] = 0.0f;
        }
    }
    float specular[6];
    gpu::ComputeSpecularCoefficients(material.shininess, specular);
    if (side == 0) {
        push.SetSceneAmbientColor(scene[0], scene[1], scene[2])
            .SetMaterialEmission(factor[0], factor[1], factor[2])
            .SetMaterialAlpha(material.diffuse[3])
            .SetSpecularParameters(specular);
    } else {
        push.SetBackSceneAmbientColor(scene[0], scene[1], scene[2])
            .SetBackMaterialEmission(factor[0], factor[1], factor[2])
            .SetBackMaterialAlpha(material.diffuse[3])
            .SetBackSpecularParameters(specular);
    }
}

// A light's colour of one term: the light's own when the colour material takes the term, else times the material's.
void LightTerm(const LightingState &lighting, GLenum parameter, int side, const GLfloat light[4], const GLfloat material[4], float out[3])
{
    bool tracked = TracksVertexColor(lighting, parameter, side);
    for (int channel = 0; channel < 3; channel++)
        out[channel] = tracked ? light[channel] : light[channel] * material[channel];
}

void WriteLightColors(const LightingState &lighting, uint32_t index, gpu::PushBuffer &push)
{
    const LightSource &light = lighting.lights[index];
    for (int side = 0; side < 2; side++) {
        const Material &material = lighting.materials[side];
        float ambient[3];
        float diffuse[3];
        float specular[3];
        LightTerm(lighting, GL_AMBIENT, side, light.ambient, material.ambient, ambient);
        LightTerm(lighting, GL_DIFFUSE, side, light.diffuse, material.diffuse, diffuse);
        LightTerm(lighting, GL_SPECULAR, side, light.specular, material.specular, specular);
        if (side == 0) {
            push.SetLightAmbientColor(index, ambient[0], ambient[1], ambient[2])
                .SetLightDiffuseColor(index, diffuse[0], diffuse[1], diffuse[2])
                .SetLightSpecularColor(index, specular[0], specular[1], specular[2]);
        } else {
            push.SetBackLightAmbientColor(index, ambient[0], ambient[1], ambient[2])
                .SetBackLightDiffuseColor(index, diffuse[0], diffuse[1], diffuse[2])
                .SetBackLightSpecularColor(index, specular[0], specular[1], specular[2]);
        }
    }
}

// A light's position or direction, attenuation and spot cone; its type.
gpu::LightType WriteLightGeometry(const LightSource &light, uint32_t index, gpu::PushBuffer &push)
{
    push.SetLightLocalRange(index, UNLIMITED_RANGE);
    if (light.position[3] == 0.0f) {
        // A directional light: the direction towards it, and the half vector with the eye's direction (0, 0, 1).
        vec3 direction = {light.position[0], light.position[1], light.position[2]};
        glm_vec3_normalize(direction);
        vec3 half = {direction[0], direction[1], direction[2] + 1.0f};
        glm_vec3_normalize(half);
        push.SetLightInfiniteDirection(index, direction[0], direction[1], direction[2])
            .SetLightInfiniteHalfVector(index, half[0], half[1], half[2]);
        return gpu::LightType::DIRECTIONAL;
    }
    float w = light.position[3];
    push.SetLightLocalPosition(index, light.position[0] / w, light.position[1] / w, light.position[2] / w)
        .SetLightLocalAttenuation(index, light.constantAttenuation, light.linearAttenuation, light.quadraticAttenuation);
    if (light.spotCutoff == 180.0f)
        return gpu::LightType::LOCAL;
    vec3 spotDirection = {light.spotDirection[0], light.spotDirection[1], light.spotDirection[2]};
    glm_vec3_normalize(spotDirection);
    gpu::LightSpotCoefficients spot =
        gpu::ComputeLightSpot(light.spotExponent, glm_rad(light.spotCutoff), spotDirection[0], spotDirection[1], spotDirection[2]);
    push.SetLightSpotFalloff(index, spot.falloff[0], spot.falloff[1], spot.falloff[2])
        .SetLightSpotDirection(index, spot.direction[0], spot.direction[1], spot.direction[2], spot.direction[3]);
    return gpu::LightType::SPOT;
}

// --- Clip planes

// The enabled planes, in order (up to CLIP_PLANE_COUNT); their count.
int EnabledClipPlanes(const Context &context, const GLfloat *planes[CLIP_PLANE_COUNT])
{
    const ClipPlaneState &clip = context.state.fixedFunction.clipPlanes;
    int count = 0;
    for (int plane = 0; plane < CLIP_PLANE_COUNT; plane++) {
        if (clip.enabled[plane])
            planes[count++] = clip.planes[plane];
    }
    return count;
}

// The stages for count planes (four each), from stage 3 down, among those no texture uses (or the clip planes had).
uint8_t ChooseClipPlaneStages(const Context &context, int planeCount)
{
    int needed = (planeCount + 3) / 4;
    uint8_t ours = context.state.fixedFunction.derived.clipPlaneStages;
    uint8_t chosen = 0;
    int found = 0;
    for (int stage = static_cast<int>(gpu::TEXTURE_STAGES) - 1; stage >= 0 && found < needed; stage--) {
        shader::TextureStageMode mode = context.combiners.textureStages[stage].mode;
        // NV_texture_shader's cull stages are CLIP_PLANE too, but not the planes'.
        bool shaderStage = TextureShaderUsesStage(context, stage);
        bool wasOurs = (ours & (1u << stage)) != 0 && mode == shader::TextureStageMode::CLIP_PLANE && !shaderStage;
        if ((mode == shader::TextureStageMode::NONE && !shaderStage) || wasOurs) {
            chosen |= static_cast<uint8_t>(1u << stage);
            found++;
        }
    }
    if (found < needed)
        PrintNoteOnce(NOTE_CLIP_PLANE_STAGES, "the textures leave too few texture stages for every clip plane; some are ignored");
    return chosen;
}

// --- Polygon stipple

// GL's pattern as the NV2A's 32 words: word n is the surface's row n (top down) modulo 32, bit m its column m. GL's rows
// count from the window's bottom, so row n of a surface whose height is a multiple of 32 is GL's row 31 - n; a framebuffer
// object's rows count from its first line (Surface::bottomUp).
void StippleWords(const uint8_t pattern[STIPPLE_ROWS * 4], const Surface &surface, uint32_t words[STIPPLE_ROWS])
{
    for (uint32_t row = 0; row < STIPPLE_ROWS; row++) {
        uint32_t glRow = (surface.bottomUp ? surface.height - 1 - row : row) % STIPPLE_ROWS;
        uint32_t word = 0;
        for (uint32_t column = 0; column < 32; column++) {
            uint8_t byte = pattern[glRow * 4 + column / 8];
            if ((byte >> (7 - column % 8)) & 1)
                word |= 1u << column;
        }
        words[row] = word;
    }
}

// --- Fragment operations

// The stencil state of slot (StencilSlot); the front face's write mask is StencilState::writeMask.
void WriteStencilFace(const Context &context, int slot, gpu::PushBuffer &push)
{
    const StencilFace &face = context.state.fixedFunction.stencil.faces[slot];
    GLuint writeMask = slot == STENCIL_FRONT ? context.state.stencil.writeMask : face.writeMask;
    // GL's functions and operations are the NV2A's values.
    push.SetStencilFunction(static_cast<gpu::CompareFunction>(face.function))
        .SetStencilReference(static_cast<uint32_t>(std::clamp(face.reference, 0, 255)))
        .SetStencilFunctionMask(face.valueMask & 0xFF)
        .SetStencilWriteMask(writeMask & 0xFF)
        .SetStencilOperationFail(static_cast<gpu::StencilOperation>(face.fail))
        .SetStencilOperationDepthFail(static_cast<gpu::StencilOperation>(face.depthFail))
        .SetStencilOperationPass(static_cast<gpu::StencilOperation>(face.depthPass));
}

bool StencilFacesDiffer(const Context &context)
{
    const StencilFaceState &stencil = context.state.fixedFunction.stencil;
    const StencilFace &front = stencil.faces[STENCIL_FRONT];
    const StencilFace &back = stencil.faces[stencil.BackSlot()];
    return front.function != back.function || front.reference != back.reference || front.valueMask != back.valueMask || front.fail != back.fail
           || front.depthFail != back.depthFail || front.depthPass != back.depthPass || (context.state.stencil.writeMask & 0xFF) != (back.writeMask & 0xFF);
}

bool HasStencil(const Context &context)
{
    return context.surface.hasStencil;
}

bool UsesTwoSidedStencil(const Context &context)
{
    return context.state.stencil.test && HasStencil(context) && StencilFacesDiffer(context);
}

bool WritesRgb(const Context &context)
{
    const bool *mask = context.state.color.colorMask;
    return mask[0] || mask[1] || mask[2];
}

bool WritesAlpha(const Context &context)
{
    return context.state.color.colorMask[3] && context.surface.alphaBits > 0 && context.surface.hasColor;
}

bool BlendingApplies(const Context &context)
{
    return context.state.color.blend && !context.state.fixedFunction.logicOperation.enabled
           && (WhatIfMaskOf(context) & WHAT_IF_BLEND_OFF) == 0;
}

// Whether blending needs a pass for the colour channels and one for alpha: the functions or equations differ and both
// are written.
bool NeedsSeparateBlendPasses(const Context &context)
{
    const BlendState &blend = context.state.fixedFunction.blend;
    bool separate = blend.sourceRgb != blend.sourceAlpha || blend.destinationRgb != blend.destinationAlpha || blend.equationRgb != blend.equationAlpha;
    return BlendingApplies(context) && separate && WritesRgb(context) && WritesAlpha(context);
}

void WriteBlendFunction(GLenum source, GLenum destination, GLenum equation, gpu::PushBuffer &push)
{
    // GL's factors and equations are the NV2A's values.
    push.SetBlendSourceFactor(static_cast<gpu::BlendFactor>(source))
        .SetBlendDestinationFactor(static_cast<gpu::BlendFactor>(destination))
        .SetBlendEquation(static_cast<gpu::BlendEquation>(equation));
}

uint32_t ColorMaskChannels(const Context &context, bool rgb, bool alpha)
{
    const bool *mask = context.state.color.colorMask;
    return (rgb && mask[0] ? gpu::COLOR_MASK_RED : 0) | (rgb && mask[1] ? gpu::COLOR_MASK_GREEN : 0) | (rgb && mask[2] ? gpu::COLOR_MASK_BLUE : 0)
           | (alpha && mask[3] ? gpu::COLOR_MASK_ALPHA : 0);
}

bool IsPolygonMode(GLenum mode)
{
    return mode != GL_POINTS && mode != GL_LINES && mode != GL_LINE_LOOP && mode != GL_LINE_STRIP;
}

}  // namespace

// --- Stages without a texture

// A clip plane stage (or a texture shader stage that samples nothing) runs only while TEXTURE_CONTROL0 enables it: a
// disabled stage ignores its vertices' coordinates and reads (0, 0, 0, 1), so the 1.6 clipped nothing (nxdk_pgraph_tests'
// pixel shader tests enable such stages). xemu runs the stage either way. The enabled stage gets a texture it never samples,
// set as SDL's renderer sets its textures: 4 x 4 A8R8G8B8 swizzled at the staging memory (128-byte aligned, as the NV2A
// requires of texture offsets), the pitch field at 64 (the NV2A takes multiples of 64 only).
void WriteStageWithoutTexture(const Context &context, uint32_t stage, gpu::PushBuffer &push)
{
    constexpr uint32_t DMA_OBJECT = 2;
    constexpr uint32_t DIMENSIONS = 2;
    constexpr uint32_t LOG2_SIZE = 2;
    constexpr uint32_t SIZE = 1u << LOG2_SIZE;
    constexpr uint32_t PITCH = 64;
    using gpu::TextureAddress;
    using gpu::TextureFilter;
    push.SetTextureOffset(stage, gpu::PhysicalAddressOf(context.staging.memory))
        .SetTextureFormat(stage, DMA_OBJECT, false, gpu::BorderSource::COLOR, DIMENSIONS, gpu::TextureFormat::A8R8G8B8_SWIZZLED, 1, LOG2_SIZE,
                          LOG2_SIZE, 0)
        .SetTextureControl0(stage, true, 0, 0)
        .SetTexturePitch(stage, PITCH)
        .SetTextureImageRectangle(stage, SIZE, SIZE)
        .SetTextureFilter(stage, 0, gpu::ConvolutionKernel::GAUSSIAN_3, TextureFilter::NEAREST, TextureFilter::NEAREST, false, false, false, false)
        .SetTextureAddress(stage, TextureAddress::CLAMP_TO_EDGE, false, TextureAddress::CLAMP_TO_EDGE, false, TextureAddress::CLAMP_TO_EDGE, false,
                           false);
}

// --- Before a draw or clear

void ResolveFixedFunctionDependencies(Context &context)
{
    FixedFunctionDerived &derived = context.state.fixedFunction.derived;
    if (FinalCombinerKey(context) != derived.finalCombinerKey)
        context.MarkDirty(Dirty::COMBINER_MODE);
    bool clipping = AnyClipPlaneEnabled(context) || derived.clipPlaneStages != 0 || derived.releasedClipPlaneStages != 0;
    // The clip planes take stages the textures leave free: with them on, a binding sends every stage.
    if (clipping && context.IsDirty(Dirty::TEXTURE_BINDINGS))
        MarkTexturesDirty(context);
    ResolveTextureBindings(context);
    bool stagesTouched = context.IsDirty(Dirty::COMBINERS) || context.IsDirty(Dirty::COMBINER_MODE) || context.IsDirty(Dirty::TEXTURE_GENERATION)
                         || context.IsDirty(Dirty::TEXTURE_MATRICES) || context.IsDirty(Dirty::TEXTURE_UNITS);
    if (clipping && stagesTouched)
        context.MarkDirty(Dirty::CLIP_PLANES);
    // TEXTURE_UNITS sends each stage's own enable (stages the clip planes gave up go off), then CLIP_PLANES enables theirs.
    if (context.IsDirty(Dirty::CLIP_PLANES)) {
        InvalidateCombinerSetups(context);
        context.MarkDirty(Dirty::TEXTURE_UNITS);
    }
    // The logic operation turns blending off, and the blend factors follow the colour mask.
    if (context.IsDirty(Dirty::LOGIC_OPERATION) || context.IsDirty(Dirty::COLOR_MASK))
        context.MarkDirty(Dirty::BLEND);
}

// --- The groups

void WriteTextureMatrices(const Context &context, gpu::PushBuffer &push)
{
    for (uint32_t stage = 0; stage < gpu::TEXTURE_STAGES; stage++)
        WriteStageTextureMatrix(context, stage, push);
}

// GL's sphere map takes the direction from the eye to the vertex: the local viewer.
void WriteTextureGeneration(const Context &context, gpu::PushBuffer &push)
{
    push.Method(NV097_SET_TEXGEN_VIEW_MODEL, NV097_SET_TEXGEN_VIEW_MODEL_LOCAL_VIEWER);
    for (uint32_t stage = 0; stage < gpu::TEXTURE_STAGES; stage++)
        WriteStageTextureGeneration(context, stage, push);
}

void WriteLightingSwitches(const Context &context, gpu::PushBuffer &push)
{
    const LightingState &lighting = context.state.fixedFunction.lighting;
    bool addsSecondary = AddsSecondaryColor(context);
    // Unlit, the vertex's secondary colour passes only with the specular colour on; NV_register_combiners reads it as a
    // register of its own, colour sum or not.
    bool secondary = lighting.enabled || addsSecondary || context.state.registerCombiners.enabled;
    push.SetLightingEnabled(lighting.enabled).SetSpecularEnabled(secondary);
    uint32_t control = (!lighting.enabled || addsSecondary ? LIGHT_CONTROL_SEPARATE_SPECULAR : 0) | (lighting.localViewer ? LIGHT_CONTROL_LOCAL_EYE : 0);
    push.Method(NV097_SET_LIGHT_CONTROL, control).SetTwoSidedLightingEnabled(lighting.enabled && lighting.twoSide);
}

void WriteLighting(const Context &context, gpu::PushBuffer &push)
{
    const LightingState &lighting = context.state.fixedFunction.lighting;
    WriteLightingSwitches(context, push);
    gpu::LightType types[gpu::LIGHTS];
    std::fill(std::begin(types), std::end(types), gpu::LightType::OFF);
    if (!lighting.enabled) {
        push.SetLightTypes(types);
        return;
    }
    push.SetColorMaterial(ColorMaterialSources(lighting));
    WriteMaterial(lighting, 0, push);
    WriteMaterial(lighting, 1, push);
    // The local viewer sits at the eye coordinates' origin.
    push.MethodFloats(NV097_SET_EYE_POSITION, {0.0f, 0.0f, 0.0f, 1.0f});
    for (uint32_t index = 0; index < gpu::LIGHTS; index++) {
        if (!lighting.lightEnabled[index])
            continue;
        WriteLightColors(lighting, index, push);
        types[index] = WriteLightGeometry(lighting.lights[index], index, push);
    }
    push.SetLightTypes(types);
}

void WriteFog(const Context &context, gpu::PushBuffer &push)
{
    const FogState &fog = context.state.fixedFunction.fog;
    // The colour also while fog is off: NV_register_combiners' FOG register reads it.
    push.SetFogEnabled(fog.enabled).SetFogColor(PackAbgr(fog.color));
    if (!fog.enabled)
        return;
    gpu::FogSource source = gpu::FogSource::ABSOLUTE_PLANAR;
    if (fog.coordinateSource == GL_FOG_COORDINATE)
        source = gpu::FogSource::FOG_COORDINATE;
    else if (fog.distanceMode == GL_EYE_RADIAL_NV)
        source = gpu::FogSource::RADIAL;
    else if (fog.distanceMode == GL_EYE_PLANE)
        source = gpu::FogSource::PLANAR;
    float bias = 0.0f;
    float scale = 0.0f;
    gpu::FogMode mode = gpu::FogMode::LINEAR;
    if (fog.mode == GL_LINEAR) {
        float span = fog.end - fog.start;
        if (std::fabs(span) < 1e-6f)
            span = 1e-6f;
        bias = 1.0f + fog.end / span;
        scale = -1.0f / span;
    } else if (fog.mode == GL_EXP) {
        mode = gpu::FogMode::EXPONENTIAL;
        bias = 1.5f;
        scale = -fog.density / (2.0f * std::log(256.0f));
    } else {
        mode = gpu::FogMode::EXPONENTIAL_SQUARED;
        bias = 1.5f;
        scale = -fog.density / (2.0f * std::sqrt(std::log(256.0f)));
    }
    push.SetFogMode(mode).SetFogSource(source).SetFogParameters(bias, scale).SetFogPlane(0.0f, 0.0f, -1.0f, 0.0f);
}

void PrepareFixedFunctionCombiners(Context &context)
{
    FixedFunctionDerived &derived = context.state.fixedFunction.derived;
    shader::PixelSetup &setup = context.combiners;
    // The clip planes' stages: those they had go back to NONE, then the stages for the planes on now.
    for (uint32_t stage = 0; stage < gpu::TEXTURE_STAGES; stage++) {
        bool ours = (derived.clipPlaneStages & (1u << stage)) != 0 && !TextureShaderUsesStage(context, static_cast<int>(stage));
        if (ours && setup.textureStages[stage].mode == shader::TextureStageMode::CLIP_PLANE)
            setup.textureStages[stage].mode = shader::TextureStageMode::NONE;
    }
    const GLfloat *planes[CLIP_PLANE_COUNT];
    int planeCount = EnabledClipPlanes(context, planes);
    uint8_t stages = planeCount > 0 ? ChooseClipPlaneStages(context, planeCount) : 0;
    for (uint32_t stage = 0; stage < gpu::TEXTURE_STAGES; stage++) {
        if ((stages & (1u << stage)) == 0)
            continue;
        setup.textureStages[stage].mode = shader::TextureStageMode::CLIP_PLANE;
        // Kill where a coordinate is below 0: outside the plane.
        setup.textureStages[stage].killWhenNotNegative = 0;
    }
    derived.releasedClipPlaneStages |= static_cast<uint8_t>(derived.clipPlaneStages & ~stages);
    // A vertex program gets the clip distances from a variant of its own for these stages (emit_vertex_program.cpp).
    if (stages != derived.clipPlaneStages && context.vertexProgram.enabled)
        context.MarkDirty(Dirty::VERTEX_PROGRAM);
    derived.clipPlaneStages = stages;

    // RGB = fog factor x (spare 0 [+ secondary colour]) + (1 - fog factor) x fog colour; alpha = spare 0's.
    bool fog = context.state.fixedFunction.fog.enabled;
    shader::CombinerInput sum{AddsSecondaryColor(context) ? shader::CombinerRegister::SPARE_0_PLUS_SPECULAR : shader::CombinerRegister::SPARE_0};
    shader::FinalCombiner &finalCombiner = setup.finalCombiner;
    shader::CombinerInput zero{};
    finalCombiner.a = fog ? shader::CombinerInput{shader::CombinerRegister::FOG, true} : zero;
    finalCombiner.b = fog ? sum : zero;
    finalCombiner.c = fog ? shader::CombinerInput{shader::CombinerRegister::FOG} : zero;
    finalCombiner.d = fog ? zero : sum;
    finalCombiner.e = zero;
    finalCombiner.f = zero;
    finalCombiner.g = shader::CombinerInput{shader::CombinerRegister::SPARE_0, true};
    finalCombiner.clampSum = true;
    finalCombiner.complementSpecular = false;
    finalCombiner.complementSpare0 = false;
    derived.finalCombinerKey = FinalCombinerKey(context);
}

bool CombinerSetupReusable(const Context &context)
{
    const FixedFunctionDerived &derived = context.state.fixedFunction.derived;
    return !context.state.textureShaders.enabled && derived.clipPlaneStages == 0 && derived.releasedClipPlaneStages == 0 && !AnyClipPlaneEnabled(context);
}

uint8_t CombinerSetupMode(const Context &context)
{
    uint8_t mode = static_cast<uint8_t>(FinalCombinerKey(context) << 2);
    if (context.state.registerCombiners.enabled)
        mode |= 1;
    if (VertexProgramActive(context))
        mode |= 2;
    return mode;
}

void NoteReusedCombinerSetup(Context &context)
{
    context.state.fixedFunction.derived.finalCombinerKey = FinalCombinerKey(context);
}

void WriteClipPlanes(Context &context, gpu::PushBuffer &push)
{
    FixedFunctionDerived &derived = context.state.fixedFunction.derived;
    // Stages the clip planes gave up take their own texture state again.
    for (uint32_t stage = 0; stage < gpu::TEXTURE_STAGES; stage++) {
        if ((derived.releasedClipPlaneStages & (1u << stage)) == 0 || (derived.clipPlaneStages & (1u << stage)) != 0)
            continue;
        WriteStageTextureGeneration(context, stage, push);
        WriteStageTextureMatrix(context, stage, push);
    }
    derived.releasedClipPlaneStages = 0;
    const GLfloat *planes[CLIP_PLANE_COUNT];
    int planeCount = EnabledClipPlanes(context, planes);
    int next = 0;
    for (int stage = static_cast<int>(gpu::TEXTURE_STAGES) - 1; stage >= 0; stage--) {
        if ((derived.clipPlaneStages & (1u << stage)) == 0)
            continue;
        auto stageIndex = static_cast<uint32_t>(stage);
        for (uint32_t coordinate = 0; coordinate < GENERATED_COORDINATES; coordinate++) {
            // A coordinate without a plane is always 1: never killed.
            static constexpr GLfloat ALWAYS_INSIDE[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            const GLfloat *plane = next < planeCount ? planes[next] : ALWAYS_INSIDE;
            next++;
            push.SetTextureGeneration(stageIndex, static_cast<gpu::TextureCoordinate>(coordinate), gpu::TextureGeneration::EYE_LINEAR)
                .MethodFloats(TextureGenerationPlaneMethod(stageIndex, coordinate), {plane[0], plane[1], plane[2], plane[3]});
        }
        push.SetTextureMatrixEnabled(stageIndex, false);
        WriteStageWithoutTexture(context, stageIndex, push);
    }
}

// Both faces take the front face's mode: faces of different modes are drawn apart (PlanDraw), as xemu stops on a draw
// whose front and back modes differ (pgraph/glsl/geom.c asserts they are the same; the NV2A draws them).
void WritePolygonRaster(const Context &context, gpu::PushBuffer &push)
{
    const PolygonRasterState &polygons = context.state.fixedFunction.polygons;
    // GL's polygon modes are the NV2A's values; the offset is in the depth buffer's units, as the depth range is.
    auto mode = static_cast<gpu::PolygonMode>(polygons.frontMode);
    push.SetFrontPolygonMode(mode)
        .SetBackPolygonMode(mode)
        .Method(NV097_SET_POLY_OFFSET_POINT_ENABLE, Boolean(polygons.offsetPoint))
        .Method(NV097_SET_POLY_OFFSET_LINE_ENABLE, Boolean(polygons.offsetLine))
        .Method(NV097_SET_POLY_OFFSET_FILL_ENABLE, Boolean(polygons.offsetFill))
        .MethodFloats(NV097_SET_POLYGON_OFFSET_SCALE_FACTOR, {polygons.offsetFactor})
        .MethodFloats(NV097_SET_POLYGON_OFFSET_BIAS, {polygons.offsetUnits})
        .Method(NV097_SET_POLY_SMOOTH_ENABLE, Boolean(polygons.smooth));
}

void WritePointsAndLines(const Context &context, gpu::PushBuffer &push)
{
    const PointState &points = context.state.fixedFunction.points;
    const LineState &lines = context.state.fixedFunction.lines;
    float size = std::clamp(points.size, 0.125f, MAXIMUM_POINT_SIZE);
    float minimum = std::clamp(points.minimumSize, 0.0f, MAXIMUM_POINT_SIZE);
    float maximum = std::clamp(points.maximumSize, minimum, MAXIMUM_POINT_SIZE);
    const GLfloat *attenuation = points.distanceAttenuation;
    bool parameters = attenuation[0] != 1.0f || attenuation[1] != 0.0f || attenuation[2] != 0.0f || size < minimum || size > maximum;
    push.Method(NV097_SET_POINT_SIZE, static_cast<uint32_t>(RoundToInteger(size * 8.0f))).Method(NV097_SET_POINT_PARAMS_ENABLE, Boolean(parameters));
    if (parameters) {
        float range = std::max(maximum - minimum, 1e-3f);
        float factor = (range / size) * (range / size);
        push.MethodFloats(NV097_SET_POINT_PARAMS, {attenuation[0] * factor, attenuation[1] * factor, attenuation[2] * factor, range, range, range,
                                                    -minimum / range, minimum});
    }
    // The NV2A's smooth points are sprites: texture stage 3 takes the sprite's coordinates.
    if (points.smooth && !points.sprite)
        PrintNoteOnce(NOTE_SMOOTH_POINTS, "GL_POINT_SMOOTH draws square points (the NV2A's smooth points are sprites)");
    // Unit 0's moves to stage 3 for point draws (emit/emit_textures.cpp); units 1 and 2 cannot.
    if (points.sprite && (points.coordinateReplace[1] || points.coordinateReplace[2]))
        PrintNoteOnce(NOTE_POINT_SPRITE_UNIT, "point sprites replace the coordinates of texture units 0 and 3 only");
    if (lines.stipple)
        PrintNoteOnce(NOTE_LINE_STIPPLE, "GL_LINE_STIPPLE is not drawn (the NV2A has no line stipple)");
    float width = std::clamp(lines.width, 0.125f, MAXIMUM_LINE_WIDTH);
    push.Method(NV097_SET_POINT_SMOOTH_ENABLE, Boolean(points.sprite))
        .Method(NV097_SET_LINE_WIDTH, static_cast<uint32_t>(RoundToInteger(width * 8.0f)))
        .Method(NV097_SET_LINE_SMOOTH_ENABLE, Boolean(lines.smooth));
}

void WriteStipple(const Context &context, gpu::PushBuffer &push)
{
    const PolygonRasterState &polygons = context.state.fixedFunction.polygons;
    push.Method(NV097_SET_STIPPLE_ENABLE, Boolean(polygons.stipple));
    if (!polygons.stipple)
        return;
    uint32_t words[STIPPLE_ROWS];
    StippleWords(polygons.stipplePattern, context.surface, words);
    push.Header(NV097_SET_STIPPLE_PATERN_0, STIPPLE_ROWS);
    for (uint32_t word : words)
        push.Word(word);
}

// The draw's own factors: the colour channels', or alpha's when only alpha is written (the passes of PlanDraw take the
// rest).
void WriteBlend(const Context &context, gpu::PushBuffer &push)
{
    const BlendState &blend = context.state.fixedFunction.blend;
    push.SetBlendEnabled(BlendingApplies(context)).SetDitherEnabled(context.state.color.dither);
    if (!WritesRgb(context) && WritesAlpha(context))
        WriteBlendFunction(blend.sourceAlpha, blend.destinationAlpha, blend.equationAlpha, push);
    else
        WriteBlendFunction(blend.sourceRgb, blend.destinationRgb, blend.equationRgb, push);
    push.Method(NV097_SET_BLEND_COLOR, PackArgb(blend.color));
    // A query counts a draw that writes nothing: every channel written as it was.
    if (CountsPixelsOnly(context)) {
        push.SetBlendEnabled(true);
        WriteBlendFunction(GL_ZERO, GL_ONE, GL_FUNC_ADD, push);
    }
}

namespace {

uint32_t OcclusionCulling(const Context &context)
{
    uint32_t depth = (OcclusionCullingFacts(context) & 1) != 0 ? NV097_SET_OCCLUDE_ZSTENCIL_EN_OCCLUDE_ZEN : 0;
    return NV097_SET_OCCLUDE_ZSTENCIL_EN_OCCLUDE_STENCIL_EN | depth;
}

}  // namespace

// The GPU's occlusion culling (method 0x1D84): bit 1 culls by stencil, bit 0 by depth. Depth culling is left off while
// the stencil test runs with a fail operation other than GL_KEEP on either face, as the hardware's documentation asks,
// on 16-bit depth buffers, where it rejects pixels of equal depth that GL_LEQUAL must keep, and while the title has
// turned it off (SetDepthCullingEnabled).
uint8_t OcclusionCullingFacts(const Context &context)
{
    const StencilFaceState &faces = context.state.fixedFunction.stencil;
    bool stencilChanges = context.state.stencil.test && HasStencil(context)
                          && (faces.faces[STENCIL_FRONT].fail != GL_KEEP || faces.faces[faces.BackSlot()].fail != GL_KEEP);
    bool depth16 = context.surface.hasDepth && context.surface.depthBits == 16;
    uint8_t facts = 0;
    bool titleDisabled = !context.depthCulling || (WhatIfMaskOf(context) & WHAT_IF_DEPTH_CULLING_OFF) != 0;
    if (!stencilChanges && !depth16 && !titleDisabled)
        facts |= 1;
    if (stencilChanges)
        facts |= 2;
    if (depth16)
        facts |= 4;
    if (titleDisabled)
        facts |= 8;
    return facts;
}

// The front face's state and the occlusion culling it allows; PlanDraw's passes send the back face's.
void WriteStencil(const Context &context, gpu::PushBuffer &push)
{
    push.SetStencilTestEnabled(context.state.stencil.test && HasStencil(context));
    WriteStencilFace(context, STENCIL_FRONT, push);
    push.Method(NV097_SET_OCCLUDE_ZSTENCIL_EN, OcclusionCulling(context));
}

void WriteAlphaTest(const Context &context, gpu::PushBuffer &push)
{
    const AlphaTestState &alpha = context.state.fixedFunction.alphaTest;
    push.SetAlphaTestEnabled(alpha.enabled)
        .SetAlphaFunction(static_cast<gpu::CompareFunction>(alpha.function))
        .SetAlphaReference(static_cast<uint8_t>(ChannelByte(alpha.reference)));
}

// GL's operations are the NV2A's values.
void WriteLogicOperation(const Context &context, gpu::PushBuffer &push)
{
    const LogicOperationState &logic = context.state.fixedFunction.logicOperation;
    push.Method(NV097_SET_LOGIC_OP_ENABLE, Boolean(logic.enabled)).Method(NV097_SET_LOGIC_OP, logic.operation);
}

bool DrawWritesStencil(const Context &context)
{
    if (!context.state.stencil.test || !HasStencil(context))
        return false;
    const StencilFaceState &stencil = context.state.fixedFunction.stencil;
    for (int slot : {static_cast<int>(STENCIL_FRONT), stencil.BackSlot()}) {
        const StencilFace &face = stencil.faces[slot];
        GLuint writeMask = slot == STENCIL_FRONT ? context.state.stencil.writeMask : face.writeMask;
        bool changes = face.fail != GL_KEEP || face.depthFail != GL_KEEP || face.depthPass != GL_KEEP;
        if (changes && (writeMask & 0xFF) != 0)
            return true;
    }
    return false;
}

// --- Draws in passes

DrawPlan PlanDraw(Context &context, GLenum mode)
{
    SyncWhatIf(context);
    DrawPlan plan;
    plan.spriteStageMove = mode == GL_POINTS && NeedsSpriteStageMove(context);
    const PolygonRasterState &polygons = context.state.fixedFunction.polygons;
    bool modesDiffer = polygons.frontMode != polygons.backMode;
    if ((UsesTwoSidedStencil(context) || modesDiffer) && IsPolygonMode(mode)) {
        const PolygonState &polygon = context.state.polygon;
        bool frontCulled = polygon.cullFace && (polygon.cullFaceMode == GL_FRONT || polygon.cullFaceMode == GL_FRONT_AND_BACK);
        bool backCulled = polygon.cullFace && (polygon.cullFaceMode == GL_BACK || polygon.cullFaceMode == GL_FRONT_AND_BACK);
        plan.count = 0;
        if (!frontCulled)
            plan.passes[plan.count++] = DrawPass::FRONT_FACES;
        if (!backCulled)
            plan.passes[plan.count++] = DrawPass::BACK_FACES;
        if (NeedsSeparateBlendPasses(context))
            PrintNoteOnce(NOTE_TWO_SIDED_STENCIL_AND_BLEND, "faces drawn apart with separate blend functions blend alpha with the colour functions");
        return plan;
    }
    if (NeedsSeparateBlendPasses(context)) {
        if (DrawWritesStencil(context))
            PrintNoteOnce(NOTE_BLEND_PASSES_STENCIL, "separate blend functions with stencil writes: the alpha pass leaves the stencil buffer alone");
        plan.count = 2;
        plan.passes[0] = DrawPass::COLOR_CHANNELS;
        plan.passes[1] = DrawPass::ALPHA_CHANNEL;
    }
    return plan;
}

size_t DrawPlanWords(const DrawPlan &plan, size_t drawWords)
{
    return plan.count * (drawWords + DRAW_PASS_WORDS);
}

void WriteDrawPass(const Context &context, const DrawPlan &plan, uint32_t index, gpu::PushBuffer &push)
{
    const BlendState &blend = context.state.fixedFunction.blend;
    // The passes keep the moved stage.
    if (plan.spriteStageMove && index == 0)
        WriteSpriteStageMove(context, push);
    switch (plan.passes[index]) {
    case DrawPass::WHOLE:
        break;
    case DrawPass::FRONT_FACES:
    case DrawPass::BACK_FACES: {
        bool front = plan.passes[index] == DrawPass::FRONT_FACES;
        const PolygonRasterState &polygons = context.state.fixedFunction.polygons;
        auto mode = static_cast<gpu::PolygonMode>(front ? polygons.frontMode : polygons.backMode);
        push.SetCullFaceEnabled(true).SetCullFace(front ? gpu::CullFace::BACK : gpu::CullFace::FRONT).SetFrontPolygonMode(mode).SetBackPolygonMode(mode);
        WriteStencilFace(context, front ? static_cast<int>(STENCIL_FRONT) : context.state.fixedFunction.stencil.BackSlot(), push);
        break;
    }
    case DrawPass::COLOR_CHANNELS:
        push.SetColorMask(ColorMaskChannels(context, true, false));
        WriteBlendFunction(blend.sourceRgb, blend.destinationRgb, blend.equationRgb, push);
        break;
    case DrawPass::ALPHA_CHANNEL: {
        push.SetColorMask(ColorMaskChannels(context, false, true));
        WriteBlendFunction(blend.sourceAlpha, blend.destinationAlpha, blend.equationAlpha, push);
        // The same fragments as the colour pass: its depth values are in the buffer now.
        const DepthState &depth = context.state.depth;
        if (depth.test && depth.writeMask && context.surface.hasDepth)
            push.SetDepthMask(false).SetDepthFunction(gpu::CompareFunction::EQUAL);
        if (DrawWritesStencil(context))
            push.SetStencilWriteMask(0);
        break;
    }
    }
}

void EndDrawPlan(Context &context, const DrawPlan &plan)
{
    if (plan.spriteStageMove) {
        context.MarkDirty(Dirty::TEXTURE_UNITS);
        InvalidateCombinerSetups(context);
    }
    bool overridden = std::any_of(plan.passes, plan.passes + plan.count, [](DrawPass pass) {
        return pass != DrawPass::WHOLE;
    });
    if (!overridden)
        return;
    context.MarkDirty(Dirty::RASTER);
    context.MarkDirty(Dirty::STENCIL);
    context.MarkDirty(Dirty::BLEND);
    context.MarkDirty(Dirty::COLOR_MASK);
    context.MarkDirty(Dirty::DEPTH);
}

}  // namespace xodk::graphics::gl
