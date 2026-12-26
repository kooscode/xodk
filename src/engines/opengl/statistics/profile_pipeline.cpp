// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profiler's NV2A pipeline records (statistics/profile_pipeline.h).

#include "engines/opengl/statistics/profile_pipeline.h"

#include "engines/opengl/emit/emit_combiners.h"
#include "engines/opengl/emit/emit_vertex_program.h"
#include "engines/opengl/emit/fixed_function.h"
#include "engines/opengl/texture/texture_shader.h"
#include "engines/opengl/texture/textures.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

using shader::CombinerInput;
using shader::CombinerPortion;
using shader::CombinerRegister;
using shader::InputMapping;
using shader::OutputScale;
using shader::PixelSetup;

constexpr uint32_t REGISTER_BIT(CombinerRegister source)
{
    return 1u << static_cast<uint32_t>(source);
}

bool Lives(uint32_t live, CombinerRegister source)
{
    return source != CombinerRegister::ZERO && (live & REGISTER_BIT(source)) != 0;
}

// Whether a stage portion merely passes one register through: one source register, identity mappings, no dot product,
// mux or scale. ZERO (and its ONE/MINUS_ONE mappings) are constants, not inputs.
bool PortionIsCopy(const CombinerPortion &portion)
{
    if (portion.abDotProduct || portion.cdDotProduct || portion.mux || portion.scale != OutputScale::NONE)
        return false;
    uint32_t sources = 0;
    for (const CombinerInput *input : {&portion.a, &portion.b, &portion.c, &portion.d}) {
        if (input->source == CombinerRegister::ZERO || input->source == CombinerRegister::CONSTANT_0 || input->source == CombinerRegister::CONSTANT_1)
            continue;
        if (input->mapping != InputMapping::UNSIGNED_IDENTITY && input->mapping != InputMapping::SIGNED_IDENTITY)
            return false;
        sources |= REGISTER_BIT(input->source);
    }
    return sources != 0 && (sources & (sources - 1)) == 0;
}

bool PortionReadsConstant(const CombinerPortion &portion, bool &first, bool &second)
{
    for (const CombinerInput *input : {&portion.a, &portion.b, &portion.c, &portion.d}) {
        if (input->source == CombinerRegister::CONSTANT_0)
            first = true;
        if (input->source == CombinerRegister::CONSTANT_1)
            second = true;
    }
    return first || second;
}

bool ModeReadsInputStage(shader::TextureStageMode mode)
{
    switch (mode) {
    case shader::TextureStageMode::NONE:
    case shader::TextureStageMode::PROJECT_2D:
    case shader::TextureStageMode::PROJECT_3D:
    case shader::TextureStageMode::CUBE_MAP:
    case shader::TextureStageMode::PASS_THROUGH:
    case shader::TextureStageMode::CLIP_PLANE:
        return false;
    default:
        return true;
    }
}

uint32_t ShaderModeClass(GLenum operation, shader::TextureStageMode mode)
{
    switch (mode) {
    case shader::TextureStageMode::NONE:
        return 0;
    case shader::TextureStageMode::CLIP_PLANE:
        return 4;
    case shader::TextureStageMode::BUMP_ENVIRONMENT_MAP:
    case shader::TextureStageMode::BUMP_ENVIRONMENT_MAP_LUMINANCE:
    case shader::TextureStageMode::DEPENDENT_AR:
    case shader::TextureStageMode::DEPENDENT_GB:
        return 2;
    case shader::TextureStageMode::BRDF:
    case shader::TextureStageMode::DOT_ST:
    case shader::TextureStageMode::DOT_ZW:
    case shader::TextureStageMode::DOT_REFLECT_DIFFUSE:
    case shader::TextureStageMode::DOT_REFLECT_SPECULAR:
    case shader::TextureStageMode::DOT_STR_3D:
    case shader::TextureStageMode::DOT_STR_CUBE:
    case shader::TextureStageMode::DOT_PRODUCT:
    case shader::TextureStageMode::DOT_REFLECT_SPECULAR_CONSTANT:
        if (operation == GL_DOT_PRODUCT_DEPTH_REPLACE_NV || operation == GL_DOT_PRODUCT_AFFINE_DEPTH_REPLACE_NV)
            return 5;
        return 3;
    default:
        return 1;
    }
}

uint32_t MinifyClass(GLenum filter)
{
    switch (filter) {
    case GL_NEAREST:
        return 0;
    case GL_LINEAR:
        return 1;
    case GL_NEAREST_MIPMAP_NEAREST:
        return 2;
    default:
        return 3;
    }
}

uint32_t AnisotropyLog2(float anisotropy)
{
    if (anisotropy >= 5.65685425f)
        return 3;
    if (anisotropy >= 2.82842712f)
        return 2;
    if (anisotropy >= 1.41421356f)
        return 1;
    return 0;
}

bool StorageIsCompressed(Storage storage)
{
    return storage == Storage::DXT1 || storage == Storage::DXT3 || storage == Storage::DXT5;
}

void Mix(uint64_t &hash, uint64_t value)
{
    hash ^= value;
    hash *= 1099511628211ull;
}

void HashInput(uint64_t &hash, const CombinerInput &input)
{
    Mix(hash, static_cast<uint32_t>(input.source) | (input.alpha ? 0x100u : 0u) | (static_cast<uint32_t>(input.mapping) << 9));
}

void HashPortion(uint64_t &hash, const CombinerPortion &portion)
{
    for (const CombinerInput *input : {&portion.a, &portion.b, &portion.c, &portion.d})
        HashInput(hash, *input);
    Mix(hash, static_cast<uint32_t>(portion.abOutput) | (static_cast<uint32_t>(portion.cdOutput) << 4) | (static_cast<uint32_t>(portion.sumOutput) << 8)
                  | (portion.abDotProduct ? 0x1000u : 0u) | (portion.cdDotProduct ? 0x2000u : 0u) | (portion.mux ? 0x4000u : 0u)
                  | (static_cast<uint32_t>(portion.scale) << 16) | (portion.abBlueToAlpha ? 0x100000u : 0u)
                  | (portion.cdBlueToAlpha ? 0x200000u : 0u));
}

uint32_t NextProfileNumber(CombinerSetupCache &cache)
{
    uint32_t number = cache.nextProfileNumber + 1;
    if (number == 0)
        number = 1;
    cache.nextProfileNumber = number;
    return number;
}

void SamplingRecord(const Context &context, uint64_t &value, uint16_t &extra)
{
    value = 0;
    extra = 0;
    std::optional<ResolvedTextureShader> shaders;
    if (context.state.textureShaders.enabled)
        shaders = ResolveTextureShader(context);
    const FixedFunctionDerived &derived = context.state.fixedFunction.derived;
    for (int unit = 0; unit < TEXTURE_UNITS; unit++) {
        std::optional<StageTexture> sampled = StageTextureOf(context, unit);
        bool textureless = context.state.textureShaders.enabled && shaders->stages[unit].runsWithoutTexture;
        bool clipStage = (derived.clipPlaneStages & (1u << unit)) != 0;
        bool enabled = sampled.has_value() || textureless || clipStage;
        uint32_t bits = enabled ? 1u : 0u;
        if (sampled) {
            const TextureObject &texture = *sampled->texture;
            if (texture.storage.levelCount > 1)
                bits |= 1u << 1;
            bits |= MinifyClass(texture.minFilter) << 2;
            if (texture.magFilter != GL_NEAREST)
                bits |= 1u << 4;
            bits |= AnisotropyLog2(texture.maxAnisotropy) << 5;
            if (texture.storage.swizzled)
                bits |= 1u << 7;
            if (StorageIsCompressed(texture.storage.format))
                bits |= 1u << 8;
            uint32_t side = std::max(texture.storage.width, texture.storage.height);
            uint32_t sizeClass = 0;
            for (uint32_t limit = 32; side > limit && sizeClass < 7; limit *= 2)
                sizeClass++;
            bits |= sizeClass << 13;
        }
        if (shaders)
            bits |= ShaderModeClass(shaders->stages[unit].operation, shaders->stages[unit].mode) << 9;
        if (clipStage)
            bits |= 1u << 12;
        value |= static_cast<uint64_t>(bits) << (unit * 16);
        if (textureless || clipStage)
            extra |= static_cast<uint16_t>(1u << unit);
    }
}

}  // namespace

uint64_t AnalyzeCombinerSetup(const Context &context, const PixelSetup &setup, uint8_t &stageCount)
{
    stageCount = static_cast<uint8_t>(std::clamp<uint32_t>(setup.stageCount, 1, shader::COMBINER_STAGES));
    uint32_t colorLive = 0, alphaLive = 0;
    uint32_t combinerReads = 0;
    uint8_t deadMask = 0, copyMask = 0;
    uint16_t constantsRead = 0;
    uint8_t finalInputs = 0;
    bool readsFog = false, readsSecondary = false;

    auto markSource = [&](const CombinerInput &input, uint32_t &live) {
        if (input.source == CombinerRegister::ZERO || input.source == CombinerRegister::CONSTANT_0
            || input.source == CombinerRegister::CONSTANT_1 || input.source == CombinerRegister::E_TIMES_F
            || input.source == CombinerRegister::SPARE_0_PLUS_SPECULAR)
            return;
        live |= REGISTER_BIT(input.source);
        if (input.source == CombinerRegister::FOG)
            readsFog = true;
        if (input.source == CombinerRegister::SPECULAR)
            readsSecondary = true;
        if (static_cast<uint32_t>(input.source) >= static_cast<uint32_t>(CombinerRegister::TEXTURE_0)
            && static_cast<uint32_t>(input.source) <= static_cast<uint32_t>(CombinerRegister::TEXTURE_3))
            combinerReads |= 1u << (static_cast<uint32_t>(input.source) - static_cast<uint32_t>(CombinerRegister::TEXTURE_0));
    };

    // Start from the final combiner's inputs. E_TIMES_F is the product of the E and F inputs, and SPARE_0_PLUS_SPECULAR
    // adds the secondary colour to spare 0.
    const shader::FinalCombiner &finalCombiner = setup.finalCombiner;
    const CombinerInput *finalInputsList[7] = {&finalCombiner.a, &finalCombiner.b, &finalCombiner.c, &finalCombiner.d, &finalCombiner.e, &finalCombiner.f,
                                              &finalCombiner.g};
    bool usesETimesF = false;
    for (int index = 0; index < 7; index++) {
        const CombinerInput &input = *finalInputsList[index];
        if (input.source != CombinerRegister::ZERO)
            finalInputs |= static_cast<uint8_t>(1u << index);
        if (input.source == CombinerRegister::E_TIMES_F) {
            usesETimesF = true;
            continue;
        }
        if (input.source == CombinerRegister::SPARE_0_PLUS_SPECULAR) {
            colorLive |= REGISTER_BIT(CombinerRegister::SPARE_0) | REGISTER_BIT(CombinerRegister::SPECULAR);
            readsSecondary = true;
            continue;
        }
        uint32_t &live = input.alpha ? alphaLive : colorLive;
        markSource(input, live);
    }
    if (usesETimesF) {
        for (const CombinerInput *input : {&finalCombiner.e, &finalCombiner.f}) {
            if (input->source == CombinerRegister::ZERO)
                continue;
            uint32_t &live = input->alpha ? alphaLive : colorLive;
            markSource(*input, live);
        }
    }

    for (int stageIndex = static_cast<int>(stageCount) - 1; stageIndex >= 0; stageIndex--) {
        const shader::CombinerStage &stage = setup.stages[static_cast<size_t>(stageIndex)];
        auto portionLive = [](const CombinerPortion &portion, bool alphaPortion, uint32_t color, uint32_t alpha) {
            const uint32_t &live = alphaPortion ? alpha : color;
            bool liveOutput = Lives(live, portion.abOutput) || Lives(live, portion.cdOutput) || Lives(live, portion.sumOutput);
            if (!alphaPortion) {
                if (portion.abBlueToAlpha && Lives(alpha, portion.abOutput))
                    liveOutput = true;
                if (portion.cdBlueToAlpha && Lives(alpha, portion.cdOutput))
                    liveOutput = true;
            }
            return liveOutput;
        };
        bool rgbLive = portionLive(stage.rgb, false, colorLive, alphaLive);
        bool alphaLivePortion = portionLive(stage.alpha, true, colorLive, alphaLive);
        if (!rgbLive && !alphaLivePortion) {
            deadMask |= static_cast<uint8_t>(1u << stageIndex);
            continue;
        }
        bool copyOnly = true;
        auto clearOutput = [&](const CombinerPortion &portion, bool alphaPortion) {
            uint32_t &live = alphaPortion ? alphaLive : colorLive;
            for (CombinerRegister output : {portion.abOutput, portion.cdOutput, portion.sumOutput}) {
                if (output != CombinerRegister::ZERO)
                    live &= ~REGISTER_BIT(output);
            }
            if (!alphaPortion) {
                if (portion.abBlueToAlpha && portion.abOutput != CombinerRegister::ZERO)
                    alphaLive &= ~REGISTER_BIT(portion.abOutput);
                if (portion.cdBlueToAlpha && portion.cdOutput != CombinerRegister::ZERO)
                    alphaLive &= ~REGISTER_BIT(portion.cdOutput);
            }
        };
        auto readPortion = [&](const CombinerPortion &portion, bool alphaPortion) {
            if (!PortionIsCopy(portion))
                copyOnly = false;
            bool firstConstant = false, secondConstant = false;
            PortionReadsConstant(portion, firstConstant, secondConstant);
            if (firstConstant)
                constantsRead |= static_cast<uint16_t>(1u << (stageIndex * 2));
            if (secondConstant)
                constantsRead |= static_cast<uint16_t>(1u << (stageIndex * 2 + 1));
            for (const CombinerInput *input : {&portion.a, &portion.b, &portion.c, &portion.d}) {
                uint32_t &live = input->alpha ? alphaLive : colorLive;
                markSource(*input, live);
            }
            static_cast<void>(alphaPortion);
        };
        if (rgbLive) {
            clearOutput(stage.rgb, false);
            readPortion(stage.rgb, false);
        }
        if (alphaLivePortion) {
            clearOutput(stage.alpha, true);
            readPortion(stage.alpha, true);
        }
        if (copyOnly)
            copyMask |= static_cast<uint8_t>(1u << stageIndex);
    }

    uint32_t enabledUnits = 0, shaderReadUnits = 0;
    std::optional<ResolvedTextureShader> shaders;
    if (context.state.textureShaders.enabled)
        shaders = ResolveTextureShader(context);
    for (int unit = 0; unit < TEXTURE_UNITS; unit++) {
        bool active = StageTextureOf(context, unit).has_value()
                      || (context.state.textureShaders.enabled && shaders->stages[unit].runsWithoutTexture)
                      || ((context.state.fixedFunction.derived.clipPlaneStages & (1u << unit)) != 0);
        if (active)
            enabledUnits |= 1u << unit;
        if (shaders && ModeReadsInputStage(shaders->stages[unit].mode))
            shaderReadUnits |= 1u << shaders->stages[unit].inputStage;
    }

    uint32_t flags = (readsFog ? 1u : 0u) | (readsSecondary ? 2u : 0u) | (setup.constantsPerStage ? 4u : 0u);
    return static_cast<uint64_t>(deadMask) | (static_cast<uint64_t>(copyMask) << 8) | (static_cast<uint64_t>(combinerReads) << 16)
           | (static_cast<uint64_t>(enabledUnits) << 20) | (static_cast<uint64_t>(constantsRead) << 24)
           | (static_cast<uint64_t>(finalInputs) << 40) | (static_cast<uint64_t>(flags) << 48)
           | (static_cast<uint64_t>(shaderReadUnits) << 51);
}

uint64_t CombinerSetupHash(const PixelSetup &setup)
{
    uint64_t hash = 1469598103934665603ull;
    Mix(hash, setup.stageCount);
    Mix(hash, setup.constantsPerStage ? 1 : 0);
    uint32_t stages = std::clamp<uint32_t>(setup.stageCount, 1, shader::COMBINER_STAGES);
    for (uint32_t index = 0; index < stages; index++) {
        const shader::CombinerStage &stage = setup.stages[index];
        HashPortion(hash, stage.rgb);
        HashPortion(hash, stage.alpha);
        Mix(hash, stage.constant0);
        Mix(hash, stage.constant1);
    }
    const shader::FinalCombiner &last = setup.finalCombiner;
    for (const CombinerInput *input : {&last.a, &last.b, &last.c, &last.d, &last.e, &last.f, &last.g})
        HashInput(hash, *input);
    Mix(hash, (last.clampSum ? 1u : 0u) | (last.complementSpecular ? 2u : 0u) | (last.complementSpare0 ? 4u : 0u));
    Mix(hash, last.constant0);
    Mix(hash, last.constant1);
    for (const shader::TextureStage &stage : setup.textureStages) {
        Mix(hash, static_cast<uint32_t>(stage.mode) | (static_cast<uint32_t>(stage.inputStage) << 8) | (static_cast<uint32_t>(stage.dotMapping) << 16)
                      | (static_cast<uint32_t>(stage.killWhenNotNegative) << 24));
        for (float value : stage.bumpMatrix)
            Mix(hash, static_cast<uint32_t>(std::bit_cast<uint32_t>(value)));
        Mix(hash, static_cast<uint32_t>(std::bit_cast<uint32_t>(stage.bumpScale)));
        Mix(hash, static_cast<uint32_t>(std::bit_cast<uint32_t>(stage.bumpOffset)));
    }
    return hash;
}


void ResetVertexCacheModel(Context &context)
{
    ProfilePipeline &profile = context.profilePipeline;
    profile.vertexCacheCount = 0;
    profile.vertexCacheNext = 0;
    profile.vertexCacheLimit = 0;
}

uint32_t ModelVertexCache(Context &context, const uint8_t *indices, GLenum type, uint32_t count)
{
    ProfilePipeline &profile = context.profilePipeline;
    uint32_t limit = std::clamp(context.vertexCacheSize, 1u, PROFILE_VERTEX_CACHE_MAX);
    if (profile.vertexCacheLimit != limit) {
        profile.vertexCacheCount = 0;
        profile.vertexCacheNext = 0;
        profile.vertexCacheLimit = limit;
    }
    uint32_t misses = 0;
    auto indexAt = [indices, type](uint32_t position) {
        if (type == GL_UNSIGNED_BYTE)
            return static_cast<uint32_t>(indices[position]);
        if (type == GL_UNSIGNED_SHORT) {
            uint16_t value;
            std::memcpy(&value, indices + position * 2, sizeof(value));
            return static_cast<uint32_t>(value);
        }
        uint32_t value;
        std::memcpy(&value, indices + position * 4, sizeof(value));
        return value;
    };
    for (uint32_t position = 0; position < count; position++) {
        uint32_t index = indexAt(position);
        bool hit = false;
        for (uint32_t slot = 0; slot < profile.vertexCacheCount; slot++) {
            if (profile.vertexCache[slot] == index) {
                hit = true;
                break;
            }
        }
        if (hit)
            continue;
        misses++;
        if (profile.vertexCacheCount < limit) {
            profile.vertexCache[profile.vertexCacheCount++] = index;
        } else {
            profile.vertexCache[profile.vertexCacheNext] = index;
            profile.vertexCacheNext = (profile.vertexCacheNext + 1) % limit;
        }
    }
    return misses;
}

void RecordDrawProfile(Context &context, const DrawMeasure &measure)
{
    if (!profile::RecordsDraws())
        return;
    uint32_t epoch = profile::RecordingEpoch();
    ProfilePipeline &profile = context.profilePipeline;
    if (profile.epoch != epoch) {
        profile = ProfilePipeline{};
        profile.epoch = epoch;
    }
    CombinerSetupCache &cache = context.combinerSetups;
    uint32_t setupNumber = 0;
    if (cache.appliedIndex >= 0 && cache.appliedIndex < CombinerSetupCache::ENTRIES) {
        CombinerSetupCache::Entry &entry = cache.entries[cache.appliedIndex];
        if (entry.profileNumber == 0) {
            entry.profileNumber = NextProfileNumber(cache);
            entry.profileEpoch = 0;
            entry.profileAnalyzed = false;
        }
        if (!entry.profileAnalyzed) {
            entry.profileValue = AnalyzeCombinerSetup(context, entry.setup, entry.profileStageCount);
            entry.profileAnalyzed = true;
        }
        if (entry.profileEpoch != epoch) {
            profile::RecordPipelineCombiners(entry.profileNumber, entry.profileStageCount, entry.profileValue);
            entry.profileEpoch = epoch;
        }
        setupNumber = entry.profileNumber;
    } else {
        uint64_t hash = CombinerSetupHash(context.combiners);
        if (!profile.fallbackValid || profile.fallbackHash != hash) {
            profile.fallbackValue = AnalyzeCombinerSetup(context, context.combiners, profile.fallbackStageCount);
            profile.fallbackHash = hash;
            profile.fallbackNumber = NextProfileNumber(cache);
            profile.fallbackValid = true;
            profile.fallbackEpoch = 0;
        }
        if (profile.fallbackEpoch != epoch) {
            profile::RecordPipelineCombiners(profile.fallbackNumber, profile.fallbackStageCount, profile.fallbackValue);
            profile.fallbackEpoch = epoch;
        }
        setupNumber = profile.fallbackNumber;
    }

    const CompiledVertexProgram *program = ActiveVertexProgram(context);
    if (program != nullptr && program->profileEpoch != epoch) {
        uint64_t value = (program->kind & 3u) | (static_cast<uint64_t>(program->information.attributesRead) << 2)
                         | (static_cast<uint64_t>(program->information.outputsWritten) << 18)
                         | (static_cast<uint64_t>(program->information.constantsRead) << 34);
        profile::RecordPipelineProgram(static_cast<uint32_t>(program->serial), static_cast<uint16_t>(program->slotCount), value);
        program->profileEpoch = epoch;
    }
    const bool programActive = program != nullptr;
    uint32_t lights = 0;
    if (!programActive && context.state.fixedFunction.lighting.enabled) {
        for (bool enabled : context.state.fixedFunction.lighting.lightEnabled)
            lights += enabled ? 1u : 0u;
    }
    uint32_t colorMask = 0;
    for (int channel = 0; channel < 4; channel++) {
        if (context.state.color.colorMask[channel])
            colorMask |= 1u << channel;
    }
    uint8_t depthFacts = OcclusionCullingFacts(context);
    bool depthWrite = context.state.depth.test && context.state.depth.writeMask && context.surface.hasDepth;
    bool stencilOn = context.state.stencil.test && context.surface.hasStencil;
    uint64_t pipelineValue = (program != nullptr ? static_cast<uint32_t>(program->serial) & 0xFFFFu : 0u)
                             | (static_cast<uint64_t>(std::min<uint32_t>(measure.vertexBytes, 0xFFu)) << 16)
                             | (static_cast<uint64_t>(depthFacts) << 24)
                             | (static_cast<uint64_t>(context.state.color.blend ? 1 : 0) << 32)
                             | (static_cast<uint64_t>(context.state.fixedFunction.alphaTest.enabled ? 1 : 0) << 33)
                             | (static_cast<uint64_t>(depthWrite ? 1 : 0) << 34)
                             | (static_cast<uint64_t>(stencilOn ? 1 : 0) << 35)
                             | (static_cast<uint64_t>(colorMask) << 36);
    bool depthAlwaysWrite = depthWrite && context.state.depth.function == GL_ALWAYS;
    if (depthAlwaysWrite)
        profile.alwaysDepthWrites++;
    uint16_t extra = static_cast<uint16_t>((measure.primitiveKind & 0xFu) | ((measure.indexed != 0 ? 1u : 0u) << 4)
                                           | ((measure.vertexSource & 0x3u) << 5) | ((programActive ? 1u : 0u) << 7)
                                           | ((lights & 0xFu) << 8) | ((context.state.textureShaders.enabled ? 1u : 0u) << 12)
                                           | ((depthAlwaysWrite ? 1u : 0u) << 13));
    profile::RecordDrawPipeline(setupNumber, pipelineValue, extra);
    if (measure.geometryTriangles > 0)
        profile::RecordDrawGeometry(measure.geometryMisses, measure.geometryTriangles, measure.geometryCacheSize);

    uint64_t samplingValue = 0;
    uint16_t samplingExtra = 0;
    SamplingRecord(context, samplingValue, samplingExtra);
    if (!profile.samplingValid || profile.samplingEpoch != epoch || profile.samplingValue != samplingValue
        || profile.samplingExtra != samplingExtra) {
        profile::RecordDrawSampling(samplingValue, samplingExtra);
        profile.samplingValue = samplingValue;
        profile.samplingExtra = samplingExtra;
        profile.samplingEpoch = epoch;
        profile.samplingValid = true;
    }
}

}  // namespace xodk::graphics::gl
