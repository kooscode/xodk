// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The state of the NV20 pixel pipeline extensions: NV_register_combiners
// and NV_register_combiners2 (eight general combiners with their per-stage constants, the final combiner) and
// NV_texture_shader and NV_texture_shader2 (a shader operation and its parameters per texture unit), as the extensions'
// state tables list them, with their initial values. The entry points are in api/register_combiners.cpp and
// api/texture_shader.cpp, the emission in emit/emit_combiners.cpp.

#pragma once

#include "engines/opengl/state/same_words.h"
#include <GL/gl.h>
#include <GL/glext.h>
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <xodk/graphics/gpu.hpp>

namespace xodk::graphics::gl {

// --- NV_register_combiners and NV_register_combiners2

inline constexpr int GENERAL_COMBINERS = 8;  // MAX_GENERAL_COMBINERS_NV: the NV2A's eight stages
inline constexpr int COMBINER_VARIABLES = 4;  // A, B, C, D of a general combiner portion
inline constexpr int FINAL_COMBINER_VARIABLES = 7;  // A to G

// One input variable: a register (GL_ZERO, GL_CONSTANT_COLOR0_NV, GL_FOG, GL_PRIMARY_COLOR_NV, GL_TEXTURE0_ARB, ...),
// its range mapping (GL_UNSIGNED_IDENTITY_NV, ...) and the part of the register it reads (GL_RGB, GL_ALPHA, GL_BLUE).
struct CombinerVariableState {
    GLenum input;
    GLenum mapping;
    GLenum componentUsage;

    bool operator==(const CombinerVariableState &) const = default;
};

// The RGB or alpha portion of a general combiner (table NV_register_combiners.5, the outputs' initial values).
struct CombinerPortionState {
    CombinerVariableState variables[COMBINER_VARIABLES];
    GLenum abOutput = GL_DISCARD_NV;
    GLenum cdOutput = GL_DISCARD_NV;
    GLenum sumOutput = GL_SPARE0_NV;
    GLenum scale = GL_NONE;
    GLenum bias = GL_NONE;
    bool abDotProduct = false;
    bool cdDotProduct = false;
    bool muxSum = false;

    bool operator==(const CombinerPortionState &) const = default;
};

// A portion's initial inputs: A the primary colour, B one (zero inverted), C and D zero, in the portion's component
// usage (GL_RGB or GL_ALPHA).
[[nodiscard]] constexpr CombinerPortionState InitialCombinerPortion(GLenum usage)
{
    CombinerPortionState portion;
    portion.variables[0] = {GL_PRIMARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, usage};
    portion.variables[1] = {GL_ZERO, GL_UNSIGNED_INVERT_NV, usage};
    portion.variables[2] = {GL_ZERO, GL_UNSIGNED_IDENTITY_NV, usage};
    portion.variables[3] = {GL_ZERO, GL_UNSIGNED_IDENTITY_NV, usage};
    return portion;
}

// A general combiner: its two portions and (NV_register_combiners2) its own two constant colours.
struct GeneralCombinerState {
    CombinerPortionState rgb = InitialCombinerPortion(GL_RGB);
    CombinerPortionState alpha = InitialCombinerPortion(GL_ALPHA);
    GLfloat constantColors[2][4] = {};
    // The same as the combiners take them (A8R8G8B8), packed when they are set.
    uint32_t packedConstants[2] = {};
};

struct RegisterCombinerState {
    bool enabled = false;             // GL_REGISTER_COMBINERS_NV
    bool perStageConstants = false;   // GL_PER_STAGE_CONSTANTS_NV
    int generalCombinerCount = 1;     // GL_NUM_GENERAL_COMBINERS_NV
    bool colorSumClamp = true;        // GL_COLOR_SUM_CLAMP_NV
    GLfloat constantColors[2][4] = {};  // GL_CONSTANT_COLOR0_NV and 1: the final combiner's, and every stage's without per-stage constants
    uint32_t packedConstants[2] = {};   // the same as the combiners take them (A8R8G8B8), packed when they are set
    GeneralCombinerState stages[GENERAL_COMBINERS];
    // The final combiner's A to G (table NV_register_combiners.6): GL's colour sum and fog.
    CombinerVariableState finalVariables[FINAL_COMBINER_VARIABLES] = {
        {GL_FOG, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA},
        {GL_SPARE0_PLUS_SECONDARY_COLOR_NV, GL_UNSIGNED_IDENTITY_NV, GL_RGB},
        {GL_FOG, GL_UNSIGNED_IDENTITY_NV, GL_RGB},
        {GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB},
        {GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB},
        {GL_ZERO, GL_UNSIGNED_IDENTITY_NV, GL_RGB},
        {GL_SPARE0_NV, GL_UNSIGNED_IDENTITY_NV, GL_ALPHA},
    };
};

// Whether two register combiner states wire the same set-up: everything but the enable, the constant colours (a kept
// set-up takes them as they are) and the stages past the stage count (the set-up writes them off).
[[nodiscard]] inline bool SameCombinerWiring(const RegisterCombinerState &first, const RegisterCombinerState &second)
{
    if (first.perStageConstants != second.perStageConstants || first.generalCombinerCount != second.generalCombinerCount
        || first.colorSumClamp != second.colorSumClamp)
        return false;
    int stages = std::clamp(first.generalCombinerCount, 1, GENERAL_COMBINERS);
    for (int stage = 0; stage < stages; stage++) {
        if (!(first.stages[stage].rgb == second.stages[stage].rgb) || !(first.stages[stage].alpha == second.stages[stage].alpha))
            return false;
    }
    return SameWords(first.finalVariables, second.finalVariables);
}

// A hash of what SameCombinerWiring compares, so a lookup compares in full only the wiring whose hash matches.
[[nodiscard]] inline uint32_t CombinerWiringHash(const RegisterCombinerState &state)
{
    uint32_t hash = 2166136261u;
    auto mix = [&hash](uint32_t word) {
        hash = (hash ^ word) * 16777619u;
    };
    auto mixVariable = [&mix](const CombinerVariableState &variable) {
        mix(variable.input);
        mix(variable.mapping);
        mix(variable.componentUsage);
    };
    auto mixPortion = [&mix, &mixVariable](const CombinerPortionState &portion) {
        for (const CombinerVariableState &variable : portion.variables)
            mixVariable(variable);
        mix(portion.abOutput);
        mix(portion.cdOutput);
        mix(portion.sumOutput);
        mix(portion.scale ^ (portion.bias << 1));
        mix((portion.abDotProduct ? 1u : 0u) | (portion.cdDotProduct ? 2u : 0u) | (portion.muxSum ? 4u : 0u));
    };
    mix(static_cast<uint32_t>(state.generalCombinerCount) | (state.perStageConstants ? 0x100u : 0u) | (state.colorSumClamp ? 0x200u : 0u));
    int stages = std::clamp(state.generalCombinerCount, 1, GENERAL_COMBINERS);
    for (int stage = 0; stage < stages; stage++) {
        mixPortion(state.stages[stage].rgb);
        mixPortion(state.stages[stage].alpha);
    }
    for (const CombinerVariableState &variable : state.finalVariables)
        mixVariable(variable);
    return hash;
}

// --- NV_texture_shader and NV_texture_shader2

inline constexpr int TEXTURE_SHADER_UNITS = static_cast<int>(gpu::TEXTURE_STAGES);

// A texture unit's texture shader state (NV_texture_shader §3.8.13.3, the initial values).
struct TextureShaderUnitState {
    GLenum operation = GL_NONE;                                   // GL_SHADER_OPERATION_NV
    GLenum cullModes[4] = {GL_GEQUAL, GL_GEQUAL, GL_GEQUAL, GL_GEQUAL};  // GL_CULL_MODES_NV, for s, t, r, q
    GLenum previousInput = GL_TEXTURE0_ARB;                       // GL_PREVIOUS_TEXTURE_INPUT_NV
    GLenum dotProductMapping = GL_UNSIGNED_IDENTITY_NV;           // GL_RGBA_UNSIGNED_DOT_PRODUCT_MAPPING_NV
    GLfloat offsetMatrix[4] = {1.0f, 0.0f, 0.0f, 1.0f};           // GL_OFFSET_TEXTURE_MATRIX_NV: a1 a2 a3 a4 (columns)
    GLfloat offsetScale = 1.0f;                                   // GL_OFFSET_TEXTURE_SCALE_NV
    GLfloat offsetBias = 0.0f;                                    // GL_OFFSET_TEXTURE_BIAS_NV
};

struct TextureShaderState {
    bool enabled = false;                          // GL_TEXTURE_SHADER_NV
    GLfloat constantEye[3] = {0.0f, 0.0f, -1.0f};  // GL_CONST_EYE_NV (shared by the units)
    TextureShaderUnitState units[TEXTURE_SHADER_UNITS];
};

}  // namespace xodk::graphics::gl
