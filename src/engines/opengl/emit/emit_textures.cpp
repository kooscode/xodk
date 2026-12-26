// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The texture state groups (emit/emit_textures.h) and the texture matrices' scale to texels. GL's texture parameters on the NV2A's methods:
//   - filters: GL_NEAREST and GL_LINEAR are the box and tent filters, the mipmap filters their LOD variants;
//     GL_TEXTURE_MAX_ANISOTROPY_EXT goes in CONTROL0 as a power of two (1 to 8), the level-of-detail bias (the unit's
//     plus the texture's) in the filter word as a signed 4.8 fixed-point value;
//   - wrap modes: GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP, GL_CLAMP_TO_EDGE and GL_CLAMP_TO_BORDER have address modes of
//     their own; linear textures clamp (to the edge where GL asks for a repeat), cube maps clamp to the edge;
//   - GL_TEXTURE_BASE_LEVEL moves a 2D or 3D texture's offset to that level (where it is 128-byte aligned, as the NV2A
//     requires of texture offsets), GL_TEXTURE_MAX_LEVEL cuts its level count; a cube map is always sent with every level of its storage,
//     since the GPU steps from face to face by that count, and its base level becomes the minimum level-of-detail clamp
//     (CubeMapLevelsOf); GL_TEXTURE_MIN_LOD and GL_TEXTURE_MAX_LOD are CONTROL0's level-of-detail clamps, unsigned 4.8 fixed
//     point from the first level sent (the integer part where envytools has the NV20's 4-bit MIPMAP_MIN_LOD and
//     MIPMAP_MAX_LOD fields);
//   - NV_texture_shader's signed formats set the filter word's per-channel signed flags; a texture shader stage that
//     samples no texture is enabled with one it never reads (the NV2A runs a stage only while it is enabled);
//   - pitch: linear textures' row pitch; swizzled and compressed ones send 64 bytes at least, which the GPU requires of
//     them too;
//   - ARB_depth_texture and ARB_shadow: a depth texture the stage compares samples as a depth format in the 3D projective
//     stage mode (texture/environment.cpp), the texture matrix scales r to the depth buffer's units, and
//     NV097_SET_SHADOW_COMPARE_FUNC (one for every stage: the lowest unit's function) takes GL_TEXTURE_COMPARE_FUNC as the
//     function of the same name (ShadowCompareFunction); without the compare, depth_formats.cpp's formats;
//   - the multisampled buffers' resolve samples with the convolution filter when its texture names a kernel.

#include "engines/opengl/emit/emit_textures.h"

#include "engines/opengl/emit/emit_combiners.h"
#include "engines/opengl/emit/emitter.h"
#include "engines/opengl/emit/fixed_function.h"
#include "engines/opengl/state/rounding.h"
#include "engines/opengl/texture/textures.h"
#include <algorithm>
#include <cmath>

namespace xodk::graphics::gl {

namespace {

// The texture format's DMA object and the palette's (as SDL's renderer sends them).
constexpr uint32_t TEXTURE_DMA_OBJECT = 2;
constexpr uint32_t PALETTE_DMA_OBJECT = 1;
constexpr uint32_t PITCH_ALIGNMENT = 64;
// CONTROL0's level-of-detail clamps: 4.8 fixed point, at most 0xFFF.
constexpr float LOD_CLAMP_ONE = 256.0f;
constexpr uint32_t LOD_CLAMP_MAXIMUM = 0xFFF;

uint32_t Log2(uint32_t value)
{
    return 31u - static_cast<uint32_t>(__builtin_clz(value));
}

// GL_TEXTURE_COMPARE_FUNC as NV097_SET_SHADOW_COMPARE_FUNC's value. The NV2A compares the texel with r (xemu's
// "depth OP r" with the values 1 to 6 for <, ==, <=, >, !=, >=), GL r with the texel (ARB_shadow: GL_LEQUAL passes where
// r <= D), so each function is the hardware's mirror image, which nv2a_methods.h's names already are.
uint32_t ShadowCompareFunction(GLenum function)
{
    switch (function) {
    case GL_LESS:
        return NV097_SET_SHADOW_COMPARE_FUNC_LESS;
    case GL_EQUAL:
        return NV097_SET_SHADOW_COMPARE_FUNC_EQUAL;
    case GL_LEQUAL:
        return NV097_SET_SHADOW_COMPARE_FUNC_LEQUAL;
    case GL_GREATER:
        return NV097_SET_SHADOW_COMPARE_FUNC_GREATER;
    case GL_NOTEQUAL:
        return NV097_SET_SHADOW_COMPARE_FUNC_NOTEQUAL;
    case GL_GEQUAL:
        return NV097_SET_SHADOW_COMPARE_FUNC_GEQUAL;
    case GL_ALWAYS:
        return NV097_SET_SHADOW_COMPARE_FUNC_ALWAYS;
    default:
        return NV097_SET_SHADOW_COMPARE_FUNC_NEVER;
    }
}

uint32_t LevelSide(uint32_t side, uint32_t level)
{
    return std::max(side >> level, 1u);
}

bool IsMipmapFilter(GLenum filter)
{
    return filter != GL_NEAREST && filter != GL_LINEAR;
}

gpu::TextureFilter FilterOf(GLenum filter)
{
    switch (filter) {
    case GL_NEAREST:
        return gpu::TextureFilter::NEAREST;
    case GL_NEAREST_MIPMAP_NEAREST:
        return gpu::TextureFilter::NEAREST_MIPMAP_NEAREST;
    case GL_LINEAR_MIPMAP_NEAREST:
        return gpu::TextureFilter::LINEAR_MIPMAP_NEAREST;
    case GL_NEAREST_MIPMAP_LINEAR:
        return gpu::TextureFilter::NEAREST_MIPMAP_LINEAR;
    case GL_LINEAR_MIPMAP_LINEAR:
        return gpu::TextureFilter::LINEAR_MIPMAP_LINEAR;
    default:
        return gpu::TextureFilter::LINEAR;
    }
}

// The filter within one level a mipmap filter has.
GLenum SingleLevelFilter(GLenum filter)
{
    if (filter == GL_NEAREST_MIPMAP_NEAREST || filter == GL_NEAREST_MIPMAP_LINEAR)
        return GL_NEAREST;
    if (filter == GL_LINEAR_MIPMAP_NEAREST || filter == GL_LINEAR_MIPMAP_LINEAR)
        return GL_LINEAR;
    return filter;
}

gpu::TextureAddress AddressOf(GLenum wrap, bool linear)
{
    switch (wrap) {
    case GL_CLAMP:
        return gpu::TextureAddress::CLAMP;
    case GL_CLAMP_TO_EDGE:
        return gpu::TextureAddress::CLAMP_TO_EDGE;
    case GL_CLAMP_TO_BORDER:
        return gpu::TextureAddress::CLAMP_TO_BORDER;
    case GL_MIRRORED_REPEAT:
        return linear ? gpu::TextureAddress::CLAMP_TO_EDGE : gpu::TextureAddress::MIRROR;
    default:
        return linear ? gpu::TextureAddress::CLAMP_TO_EDGE : gpu::TextureAddress::WRAP;
    }
}

uint32_t PackColor(const GLfloat (&color)[4])
{
    auto channel = [&color](int index) {
        return static_cast<uint32_t>(RoundToInteger(std::clamp(color[index], 0.0f, 1.0f) * 255.0f));
    };
    return (channel(3) << 24) | (channel(0) << 16) | (channel(1) << 8) | channel(2);
}

// The level-of-detail bias field: signed fixed point with 8 fraction bits, 13 bits wide.
uint32_t LodBiasField(float bias)
{
    float clamped = std::clamp(bias, -MAX_TEXTURE_LOD_BIAS, MAX_TEXTURE_LOD_BIAS);
    auto fixed = static_cast<int32_t>(RoundToInteger(clamped * 256.0f));
    return static_cast<uint32_t>(fixed) & NV097_SET_TEXTURE_FILTER_MIPMAP_LOD_BIAS;
}

gpu::PaletteLength PaletteLengthOf(GLsizei size)
{
    if (size <= 32)
        return gpu::PaletteLength::ENTRIES_32;
    if (size <= 64)
        return gpu::PaletteLength::ENTRIES_64;
    if (size <= 128)
        return gpu::PaletteLength::ENTRIES_128;
    return gpu::PaletteLength::ENTRIES_256;
}

// GL_TEXTURE_MIN_LOD or GL_TEXTURE_MAX_LOD as a level-of-detail clamp of a texture of levels levels.
uint32_t LodClampField(float lod, uint32_t levels)
{
    float clamped = std::clamp(lod, 0.0f, static_cast<float>(levels - 1));
    return std::min(static_cast<uint32_t>(RoundToInteger(clamped * LOD_CLAMP_ONE)), LOD_CLAMP_MAXIMUM);
}

// The mipmap filter that samples one level, as filter does within it (for a level picked by the clamps).
GLenum NearestLevelFilter(GLenum filter)
{
    return filter == GL_NEAREST ? GL_NEAREST_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_NEAREST;
}

// The power of two nearest an anisotropy of 1 to 8 (log2 rounded), from the halfway points 2^0.5, 2^1.5 and 2^2.5.
uint32_t AnisotropyLog2(float anisotropy)
{
    constexpr float HALFWAY[3] = {1.41421356f, 2.82842712f, 5.65685425f};
    uint32_t power = 0;
    while (power < 3 && anisotropy >= HALFWAY[power])
        power++;
    return power;
}

// What a stage is told of a texture's levels: the level its offset points at, the level count in the format word, the
// level-of-detail clamps (in levels from first) and the minification filter.
struct StageLevels {
    uint32_t first;
    uint32_t count;
    float minimumLod;
    float maximumLod;
    GLenum minFilter;
};

// The levels a stage samples of a cube map. The GPU finds each face from the level count it is told (a face is that many
// levels long, 128-byte aligned; xemu takes the count as cut by the maximum level-of-detail clamp), so a cube map is told
// of every level its storage has and its maximum clamp is its last level: the base level and GL_TEXTURE_MIN_LOD become
// the minimum clamp, and a filter without mipmaps of a base level above 0 a mipmap filter from that level (which may
// read the levels below it when minified). GL_TEXTURE_MAX_LEVEL is the storage's level count (FitCubeMapLevels);
// GL_TEXTURE_MAX_LOD is not applied.
StageLevels CubeMapLevelsOf(const TextureObject &texture, uint32_t base)
{
    const TextureStorage &storage = texture.storage;
    auto last = static_cast<float>(storage.levelCount - 1);
    auto baseLod = static_cast<float>(base);
    if (storage.swizzled && IsMipmapFilter(texture.minFilter))
        return StageLevels{0, storage.levelCount, std::min(baseLod + std::max(texture.minLod, 0.0f), last), last, texture.minFilter};
    if (base == 0)
        return StageLevels{0, storage.levelCount, 0.0f, last, texture.minFilter};
    return StageLevels{0, storage.levelCount, baseLod, last, NearestLevelFilter(texture.minFilter)};
}

// The levels a stage samples. A 2D or 3D texture starts at GL's base level (its offset there) and is told only of the
// levels down to GL_TEXTURE_MAX_LEVEL; one whose base level does not start on a 128-byte boundary (which the NV2A requires of texture offsets) is
// sampled from level 0, the clamps keeping it between the base and the maximum level. Cube maps: CubeMapLevelsOf.
StageLevels LevelsOf(const TextureObject &texture)
{
    const TextureStorage &storage = texture.storage;
    auto last = static_cast<int>(storage.levelCount) - 1;
    auto base = static_cast<uint32_t>(std::clamp(texture.baseLevel, 0, last));
    if (storage.faces > 1)
        return CubeMapLevelsOf(texture, base);
    bool mipmapped = storage.swizzled && IsMipmapFilter(texture.minFilter);
    if (base == 0 || storage.levelOffsets[base] % 128 == 0) {
        uint32_t count = 1;
        if (mipmapped) {
            uint32_t chain = Log2(std::max({LevelSide(storage.width, base), LevelSide(storage.height, base), LevelSide(storage.depth, base)})) + 1;
            uint32_t untilMaximum = texture.maxLevel >= static_cast<GLint>(base) ? static_cast<uint32_t>(texture.maxLevel) - base + 1 : 1;
            count = std::min({storage.levelCount - base, chain, untilMaximum});
        }
        GLenum minFilter = count > 1 ? texture.minFilter : SingleLevelFilter(texture.minFilter);
        return StageLevels{base, count, texture.minLod, texture.maxLod, minFilter};
    }
    auto baseLod = static_cast<float>(base);
    if (!mipmapped)
        return StageLevels{0, storage.levelCount, baseLod, baseLod, NearestLevelFilter(texture.minFilter)};
    auto maximum = static_cast<float>(std::clamp(texture.maxLevel, static_cast<GLint>(base), last));
    float minimumLod = baseLod + std::max(texture.minLod, 0.0f);
    float maximumLod = std::min(maximum, baseLod + texture.maxLod);
    return StageLevels{0, storage.levelCount, minimumLod, std::max(minimumLod, maximumLod), texture.minFilter};
}

// What WriteStage's arguments are worked out from (TextureObject::StageInputs).
TextureObject::StageInputs StageInputsOf(const TextureObject &texture, TextureTarget target)
{
    TextureObject::StageInputs inputs;
    inputs.generation = textureLevelGeneration;
    inputs.memory = texture.storage.memory;
    inputs.format = texture.storage.format;
    inputs.swizzled = texture.storage.swizzled;
    inputs.target = target;
    inputs.parameters = texture.parameterSerial;
    return inputs;
}

// A texture's stage, except the unit's level-of-detail bias: its levels, format, addressing, clamps and filters.
TextureObject::StageArguments StageArgumentsOf(const TextureObject &texture, TextureTarget target)
{
    const TextureStorage &storage = texture.storage;
    StageLevels levels = LevelsOf(texture);
    TextureObject::StageArguments arguments;
    uint32_t first = levels.first;
    uint32_t width = LevelSide(storage.width, first);
    uint32_t height = LevelSide(storage.height, first);
    uint32_t depth = LevelSide(storage.depth, first);
    bool linear = !storage.swizzled;
    arguments.cube = target == TextureTarget::CUBE_MAP;
    arguments.format = HardwareFormat(storage.format, storage.swizzled).value_or(gpu::TextureFormat::A8R8G8B8_SWIZZLED);
    if (IsDepthStorage(storage.format))
        arguments.format = DepthHardwareFormat(storage.format, storage.swizzled, ComparesDepth(texture));
    arguments.pitch = storage.pitch;
    if (!linear) {
        uint32_t rowBytes = IsCompressed(storage.format) ? (width + 3) / 4 * BytesPerBlock(storage.format) : width * BytesPerTexel(storage.format);
        arguments.pitch = std::max(PITCH_ALIGNMENT, (rowBytes + PITCH_ALIGNMENT - 1) & ~(PITCH_ALIGNMENT - 1));
    }
    arguments.u = arguments.cube ? gpu::TextureAddress::CLAMP_TO_EDGE : AddressOf(texture.wrapS, linear);
    arguments.v = arguments.cube ? gpu::TextureAddress::CLAMP_TO_EDGE : AddressOf(texture.wrapT, linear);
    arguments.p = arguments.cube ? gpu::TextureAddress::CLAMP_TO_EDGE : AddressOf(texture.wrapR, linear);
    float anisotropy = std::clamp(texture.maxAnisotropy, 1.0f, MAX_TEXTURE_ANISOTROPY);
    arguments.control0 = NV097_SET_TEXTURE_CONTROL0_ENABLE
                         | gpu::Field(NV097_SET_TEXTURE_CONTROL0_MIN_LOD_CLAMP, LodClampField(levels.minimumLod, levels.count))
                         | gpu::Field(NV097_SET_TEXTURE_CONTROL0_MAX_LOD_CLAMP, LodClampField(levels.maximumLod, levels.count))
                         | gpu::Field(NV097_SET_TEXTURE_CONTROL0_ANISOTROPY, AnisotropyLog2(anisotropy));
    arguments.signedChannels = SignedChannelsOf(storage.format);
    arguments.minification = FilterOf(levels.minFilter);
    arguments.magnification = texture.magFilter == GL_NEAREST ? gpu::TextureFilter::NEAREST : gpu::TextureFilter::LINEAR;
    if (texture.convolution) {
        arguments.minification = gpu::TextureFilter::MINIFY_CONVOLUTION;
        arguments.magnification = gpu::TextureFilter::MAGNIFY_CONVOLUTION;
        arguments.kernel = *texture.convolution;
    }
    arguments.offset = gpu::PhysicalAddressOf(storage.memory) + static_cast<uint32_t>(storage.levelOffsets[first]);
    arguments.dimensions = target == TextureTarget::THREE_D ? 3 : 2;
    arguments.levels = levels.count;
    arguments.logWidth = linear ? 0 : Log2(width);
    arguments.logHeight = linear ? 0 : Log2(height);
    arguments.logDepth = linear ? 0 : Log2(depth);
    arguments.width = width;
    arguments.height = height;
    arguments.border = PackColor(texture.borderColor);
    return arguments;
}

void WriteStage(const Context &context, gpu::PushBuffer &push, uint32_t stage, const StageTexture &sampled)
{
    const TextureObject &texture = *sampled.texture;
    // The arguments worked out the last time the texture was written, while nothing they depend on has changed.
    TextureObject::StageMemo &memo = texture.stage;
    TextureObject::StageInputs inputs = StageInputsOf(texture, sampled.target);
    if (!memo.known || !(memo.inputs == inputs)) {
        memo.arguments = StageArgumentsOf(texture, sampled.target);
        memo.inputs = inputs;
        memo.known = true;
    }
    TextureObject::StageArguments edited;
    const TextureObject::StageArguments *selected = &memo.arguments;
    uint32_t whatIf = WhatIfMaskOf(context);
    if ((whatIf & (WHAT_IF_TINY_TEXTURES | WHAT_IF_ANISOTROPY_OFF | WHAT_IF_NEAREST_FILTERING)) != 0) {
        edited = memo.arguments;
        if ((whatIf & WHAT_IF_ANISOTROPY_OFF) != 0)
            edited.control0 &= ~NV097_SET_TEXTURE_CONTROL0_ANISOTROPY;
        if ((whatIf & WHAT_IF_NEAREST_FILTERING) != 0) {
            edited.minification = gpu::TextureFilter::NEAREST;
            edited.magnification = gpu::TextureFilter::NEAREST;
            edited.levels = 1;
            edited.control0 &= ~(NV097_SET_TEXTURE_CONTROL0_MIN_LOD_CLAMP | NV097_SET_TEXTURE_CONTROL0_MAX_LOD_CLAMP);
        }
        if ((whatIf & WHAT_IF_TINY_TEXTURES) != 0) {
            bool compressed = IsCompressed(texture.storage.format);
            uint32_t side = compressed ? 4 : 2;
            uint32_t logSide = compressed ? 2 : 1;
            edited.width = std::min(edited.width, side);
            edited.height = std::min(edited.height, side);
            edited.logWidth = logSide;
            edited.logHeight = logSide;
            edited.logDepth = edited.dimensions == 3 ? logSide : 0;
            edited.levels = 1;
            edited.control0 &= ~(NV097_SET_TEXTURE_CONTROL0_MIN_LOD_CLAMP | NV097_SET_TEXTURE_CONTROL0_MAX_LOD_CLAMP);
        }
        selected = &edited;
    }
    const TextureObject::StageArguments &arguments = *selected;
    float bias = context.state.texture.units[stage].environment.lodBias + texture.lodBias;
    const SignedChannels &signedChannels = arguments.signedChannels;
    push.SetTextureOffset(stage, arguments.offset)
        .SetTextureFormat(stage, TEXTURE_DMA_OBJECT, arguments.cube, gpu::BorderSource::COLOR, arguments.dimensions, arguments.format, arguments.levels,
                          arguments.logWidth, arguments.logHeight, arguments.logDepth)
        .SetTextureAddress(stage, arguments.u, false, arguments.v, false, arguments.p, false, false)
        .Method(NV097_SET_TEXTURE_CONTROL0 + stage * 64, arguments.control0)
        .SetTexturePitch(stage, arguments.pitch)
        .SetTextureFilter(stage, LodBiasField(bias), arguments.kernel, arguments.minification, arguments.magnification, signedChannels.red,
                          signedChannels.green, signedChannels.blue, signedChannels.alpha)
        .SetTextureImageRectangle(stage, arguments.width, arguments.height)
        .SetTextureBorderColor(stage, arguments.border);
    if (texture.storage.format == Storage::INDEX8) {
        const Palette &palette = PaletteOf(context, texture);
        push.SetTexturePalette(stage, PALETTE_DMA_OBJECT, PaletteLengthOf(palette.size), gpu::PhysicalAddressOf(palette.memory));
    }
}

// Writes the stages in stages (a bit each), and the shadow compare function the lowest unit that compares depth asks for.
void WriteTextureStages(Context &context, uint32_t stages, gpu::PushBuffer &push)
{
    for (int stage = 0; stage < TEXTURE_UNITS; stage++) {
        if ((stages & (1u << stage)) == 0)
            continue;
        std::optional<StageTexture> sampled = StageTextureOf(context, stage);
        context.objects.stageTextures[stage] = sampled ? sampled->texture : nullptr;
        auto unit = static_cast<uint32_t>(stage);
        if (!sampled) {
            // A texture shader stage that samples nothing (emit/emit_combiners.h).
            if (IsTexturelessShaderStage(context, stage))
                WriteStageWithoutTexture(context, unit, push);
            else
                push.SetTextureControl0(unit, false, 0, 0);
            continue;
        }
        // A cube map is laid out for the levels GL_TEXTURE_MAX_LEVEL leaves it before the GPU is told of them.
        if (sampled->target == TextureTarget::CUBE_MAP)
            FitCubeMapLevels(context, *sampled->texture);
        WriteStage(context, push, unit, *sampled);
    }
    for (const TextureObject *texture : context.objects.stageTextures) {
        if (texture != nullptr && ComparesDepth(*texture)) {
            push.Method(NV097_SET_SHADOW_COMPARE_FUNC, ShadowCompareFunction(texture->compareFunction));
            return;
        }
    }
}

}  // namespace

StageSignature StageSignatureOf(const Context &context, int stage)
{
    std::optional<StageTexture> sampled = StageTextureOf(context, stage);
    if (!sampled)
        return StageSignature{};
    const TextureObject &texture = *sampled->texture;
    StageSignature signature;
    signature.present = true;
    signature.target = static_cast<uint8_t>(sampled->target);
    signature.baseFormat = static_cast<uint8_t>(BaseFormatOf(texture));
    signature.depthReadsAlpha = DepthReadsAlpha(texture);
    signature.comparesDepth = ComparesDepth(texture);
    if (signature.comparesDepth)
        signature.depthMaximum = DepthMaximumOf(texture.storage.format);
    signature.texelScale = !texture.storage.swizzled && sampled->target != TextureTarget::RECTANGLE;
    if (signature.texelScale) {
        signature.width = texture.storage.width;
        signature.height = texture.storage.height;
    }
    return signature;
}


void StageTextureMatrix(const Context &context, uint32_t stage, mat4 matrix)
{
    glm_mat4_copy(const_cast<vec4 *>(context.state.transform.texture[stage].Top()), matrix);
    std::optional<StageTexture> sampled = StageTextureOf(context, static_cast<int>(stage));
    if (!sampled)
        return;
    const TextureObject &texture = *sampled->texture;
    // A 2D texture kept linearly is sampled at texel coordinates: GL's 0 to 1 scale to its size first.
    bool texels = !texture.storage.swizzled && sampled->target != TextureTarget::RECTANGLE;
    // A depth texture's compare takes r in the depth buffer's units.
    bool depthUnits = ComparesDepth(texture);
    if (!texels && !depthUnits)
        return;
    mat4 scale;
    glm_mat4_identity(scale);
    if (texels) {
        scale[0][0] = static_cast<float>(texture.storage.width);
        scale[1][1] = static_cast<float>(texture.storage.height);
    }
    if (depthUnits)
        scale[2][2] = DepthMaximumOf(texture.storage.format);
    mat4 product;
    glm_mat4_mul(scale, matrix, product);
    glm_mat4_copy(product, matrix);
}

void WriteTextureUnits(Context &context, gpu::PushBuffer &push)
{
    WriteTextureStages(context, (1u << TEXTURE_UNITS) - 1, push);
}

void WriteReboundTextureStages(Context &context, gpu::PushBuffer &push)
{
    WriteTextureStages(context, context.reboundStages, push);
}

// Whether the combiners are built or picked again at the next draw.
bool CombinersDirty(const Context &context)
{
    return context.IsDirty(Dirty::COMBINERS) || context.IsDirty(Dirty::COMBINER_MODE);
}

void ResolveTextureBindings(Context &context)
{
    bool rebound = context.IsDirty(Dirty::TEXTURE_BINDINGS);
    if (rebound && (context.state.textureShaders.enabled || !context.stageSignaturesKnown)) {
        // The texture shader reads its stages' textures in ways the signature does not cover.
        MarkTexturesDirty(context);
    } else if (rebound && !(CombinersDirty(context) && context.IsDirty(Dirty::TEXTURE_MATRICES))) {
        // A stage whose texture reads differently (or that was turned on or off) takes another combiner set-up, one
        // built before for the same textures when there is one (emit/emitter.cpp).
        for (int unit = 0; unit < TEXTURE_UNITS; unit++) {
            if ((context.reboundStages & (1u << unit)) == 0 || StageSignatureOf(context, unit) == context.stageSignatures[unit])
                continue;
            context.MarkDirty(Dirty::COMBINER_MODE);
            context.MarkDirty(Dirty::TEXTURE_MATRICES);
            break;
        }
    }
    if (!CombinersDirty(context) || !context.IsDirty(Dirty::TEXTURE_MATRICES))
        return;
    for (int unit = 0; unit < TEXTURE_UNITS; unit++)
        context.stageSignatures[unit] = StageSignatureOf(context, unit);
    context.stageSignaturesKnown = true;
}

// --- Point sprites on unit 0

namespace {

// An input that read texture 0 reads texture 3.
void MoveTextureInput(shader::CombinerInput &input)
{
    if (input.source == shader::CombinerRegister::TEXTURE_0)
        input.source = shader::CombinerRegister::TEXTURE_3;
}

void MovePortionInputs(shader::CombinerPortion &portion)
{
    MoveTextureInput(portion.a);
    MoveTextureInput(portion.b);
    MoveTextureInput(portion.c);
    MoveTextureInput(portion.d);
}

}  // namespace

bool NeedsSpriteStageMove(const Context &context)
{
    const PointState &points = context.state.fixedFunction.points;
    return points.sprite && points.coordinateReplace[0] && !points.coordinateReplace[3];
}

void WriteSpriteStageMove(const Context &context, gpu::PushBuffer &push)
{
    constexpr uint32_t SPRITE_STAGE = 3;
    const shader::PixelSetup &current = context.combiners;
    std::optional<StageTexture> sampled = StageTextureOf(context, 0);
    bool stageFree = current.textureStages[SPRITE_STAGE].mode == shader::TextureStageMode::NONE && !context.state.textureShaders.enabled
                     && !context.state.registerCombiners.enabled;
    if (!sampled || !stageFree)
        return;
    shader::PixelSetup moved = current;
    moved.textureStages[SPRITE_STAGE] = moved.textureStages[0];
    moved.textureStages[0] = shader::TextureStage{};
    for (shader::CombinerStage &stage : moved.stages) {
        MovePortionInputs(stage.rgb);
        MovePortionInputs(stage.alpha);
    }
    moved.Write(push);
    push.SetTextureControl0(0, false, 0, 0);
    WriteStage(context, push, SPRITE_STAGE, *sampled);
}

void PrepareTextureCombiners(Context &context)
{
    BuildFixedFunctionPixels(context, context.combiners);
    // NV_texture_shader's stage modes replace the texture enables' (emit/emit_combiners.cpp).
    ApplyTextureShaders(context, context.combiners);
}

}  // namespace xodk::graphics::gl
