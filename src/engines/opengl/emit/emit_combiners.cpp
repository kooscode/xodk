// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// NV_register_combiners(2) and NV_texture_shader(2) on the NV2A's combiner and texture shader registers
// (emit/emit_combiners.h). The register combiners map one to one (the NV2A's combiners are the NV20's, which the
// extensions describe): GL's registers are the combiner register numbers (PRIMARY_COLOR_NV the diffuse colour,
// SECONDARY_COLOR_NV the specular one, TEXTUREi_ARB stage i, which is unit i), the eight input mappings and the output
// scales and biases are the control words' fields, per-stage constants are each stage's COMBINER_FACTOR0/1 (the global
// ones written to every stage without NV_register_combiners2's GL_PER_STAGE_CONSTANTS_NV), and the final combiner takes
// the global constants. The fog register's alpha is 1 while GL_FOG is off, as the extension says.

#include "engines/opengl/emit/emit_combiners.h"

#include "engines/opengl/state/rounding.h"
#include "engines/opengl/texture/texture_shader.h"
#include <algorithm>
#include <cmath>

namespace xodk::graphics::gl {

// --- Texture shaders

void ApplyTextureShaders(const Context &context, shader::PixelSetup &setup)
{
    if (!context.state.textureShaders.enabled)
        return;
    ResolvedTextureShader resolved = ResolveTextureShader(context);
    for (int unit = 0; unit < TEXTURE_SHADER_UNITS; unit++) {
        const ShaderStage &stage = resolved.stages[unit];
        const TextureShaderUnitState &state = context.state.textureShaders.units[unit];
        shader::TextureStage &hardware = setup.textureStages[static_cast<size_t>(unit)];
        hardware = shader::TextureStage{};
        hardware.mode = stage.mode;
        hardware.inputStage = stage.inputStage;
        hardware.dotMapping = stage.dotMapping;
        // CULL_FRAGMENT_NV keeps a fragment whose coordinate passes its cull mode: LESS kills it at 0 and above.
        for (int coordinate = 0; coordinate < 4; coordinate++) {
            if (state.cullModes[coordinate] == GL_LESS)
                hardware.killWhenNotNegative |= static_cast<uint8_t>(1u << coordinate);
        }
        // GL's matrix [a1 a3; a2 a4] is the hardware's {m00, m01, m10, m11}: s' = s + a1 ds + a3 dt, t' = t + a2 ds + a4 dt.
        std::copy(std::begin(state.offsetMatrix), std::end(state.offsetMatrix), hardware.bumpMatrix);
        hardware.bumpScale = state.offsetScale;
        hardware.bumpOffset = state.offsetBias;
    }
}

bool IsTexturelessShaderStage(const Context &context, int stage)
{
    if (!context.state.textureShaders.enabled)
        return false;
    return ResolveTextureShader(context).stages[stage].runsWithoutTexture;
}

bool TextureShaderUsesStage(const Context &context, int stage)
{
    if (!context.state.textureShaders.enabled)
        return false;
    return ResolveTextureShader(context).stages[stage].mode != shader::TextureStageMode::NONE;
}

// --- Register combiners

namespace {

using shader::CombinerInput;
using shader::CombinerRegister;
using shader::InputMapping;

CombinerRegister RegisterOf(GLenum name)
{
    switch (name) {
    case GL_CONSTANT_COLOR0_NV:
        return CombinerRegister::CONSTANT_0;
    case GL_CONSTANT_COLOR1_NV:
        return CombinerRegister::CONSTANT_1;
    case GL_FOG:
        return CombinerRegister::FOG;
    case GL_PRIMARY_COLOR_NV:
        return CombinerRegister::DIFFUSE;
    case GL_SECONDARY_COLOR_NV:
        return CombinerRegister::SPECULAR;
    case GL_SPARE0_NV:
        return CombinerRegister::SPARE_0;
    case GL_SPARE1_NV:
        return CombinerRegister::SPARE_1;
    case GL_TEXTURE0_ARB:
        return CombinerRegister::TEXTURE_0;
    case GL_TEXTURE1_ARB:
        return CombinerRegister::TEXTURE_1;
    case GL_TEXTURE2_ARB:
        return CombinerRegister::TEXTURE_2;
    case GL_TEXTURE3_ARB:
        return CombinerRegister::TEXTURE_3;
    case GL_SPARE0_PLUS_SECONDARY_COLOR_NV:
        return CombinerRegister::SPARE_0_PLUS_SPECULAR;
    case GL_E_TIMES_F_NV:
        return CombinerRegister::E_TIMES_F;
    default:
        // GL_ZERO, and GL_DISCARD_NV for an output.
        return CombinerRegister::ZERO;
    }
}

InputMapping MappingOf(GLenum mapping)
{
    switch (mapping) {
    case GL_UNSIGNED_INVERT_NV:
        return InputMapping::UNSIGNED_INVERT;
    case GL_EXPAND_NORMAL_NV:
        return InputMapping::EXPAND_NORMAL;
    case GL_EXPAND_NEGATE_NV:
        return InputMapping::EXPAND_NEGATE;
    case GL_HALF_BIAS_NORMAL_NV:
        return InputMapping::HALF_BIAS_NORMAL;
    case GL_HALF_BIAS_NEGATE_NV:
        return InputMapping::HALF_BIAS_NEGATE;
    case GL_SIGNED_IDENTITY_NV:
        return InputMapping::SIGNED_IDENTITY;
    case GL_SIGNED_NEGATE_NV:
        return InputMapping::SIGNED_NEGATE;
    default:
        return InputMapping::UNSIGNED_IDENTITY;
    }
}

// A variable as a combiner input: ALPHA reads the register's alpha (replicated), RGB and BLUE its colour (in an alpha
// portion or the final combiner's G, its blue). The fog register's alpha reads 1 while GL fog is off.
CombinerInput InputOf(const CombinerVariableState &variable, bool fogEnabled)
{
    CombinerInput input{RegisterOf(variable.input), variable.componentUsage == GL_ALPHA, MappingOf(variable.mapping)};
    if (input.source == CombinerRegister::FOG && input.alpha && !fogEnabled) {
        bool inverted = input.mapping == InputMapping::UNSIGNED_INVERT;
        return CombinerInput{CombinerRegister::ZERO, false, inverted ? InputMapping::UNSIGNED_IDENTITY : InputMapping::UNSIGNED_INVERT};
    }
    return input;
}

shader::OutputScale ScaleOf(GLenum scale, GLenum bias)
{
    bool biased = bias == GL_BIAS_BY_NEGATIVE_ONE_HALF_NV;
    switch (scale) {
    case GL_SCALE_BY_TWO_NV:
        return biased ? shader::OutputScale::MINUS_HALF_TIMES_TWO : shader::OutputScale::TIMES_TWO;
    case GL_SCALE_BY_FOUR_NV:
        return shader::OutputScale::TIMES_FOUR;
    case GL_SCALE_BY_ONE_HALF_NV:
        return shader::OutputScale::HALF;
    default:
        return biased ? shader::OutputScale::MINUS_HALF : shader::OutputScale::NONE;
    }
}

shader::CombinerPortion PortionOf(const CombinerPortionState &state, bool fogEnabled)
{
    shader::CombinerPortion portion;
    portion.a = InputOf(state.variables[0], fogEnabled);
    portion.b = InputOf(state.variables[1], fogEnabled);
    portion.c = InputOf(state.variables[2], fogEnabled);
    portion.d = InputOf(state.variables[3], fogEnabled);
    portion.abOutput = RegisterOf(state.abOutput);
    portion.cdOutput = RegisterOf(state.cdOutput);
    portion.sumOutput = RegisterOf(state.sumOutput);
    portion.abDotProduct = state.abDotProduct;
    portion.cdDotProduct = state.cdDotProduct;
    portion.mux = state.muxSum;
    portion.scale = ScaleOf(state.scale, state.bias);
    return portion;
}

}  // namespace

uint32_t PackCombinerColor(const GLfloat (&color)[4])
{
    auto channel = [&color](int index) {
        return static_cast<uint32_t>(RoundToInteger(std::clamp(color[index], 0.0f, 1.0f) * 255.0f));
    };
    return (channel(3) << 24) | (channel(0) << 16) | (channel(1) << 8) | channel(2);
}

bool ApplyRegisterCombinerConstants(const Context &context, shader::PixelSetup &setup)
{
    const RegisterCombinerState &combiners = context.state.registerCombiners;
    if (!combiners.enabled)
        return false;
    for (int index = 0; index < GENERAL_COMBINERS; index++) {
        const uint32_t (&constants)[2] = combiners.perStageConstants ? combiners.stages[index].packedConstants : combiners.packedConstants;
        shader::CombinerStage &stage = setup.stages[static_cast<size_t>(index)];
        stage.constant0 = constants[0];
        stage.constant1 = constants[1];
    }
    setup.finalCombiner.constant0 = combiners.packedConstants[0];
    setup.finalCombiner.constant1 = combiners.packedConstants[1];
    return true;
}

void ApplyRegisterCombiners(const Context &context, shader::PixelSetup &setup)
{
    const RegisterCombinerState &combiners = context.state.registerCombiners;
    if (!combiners.enabled)
        return;
    bool fogEnabled = context.state.fixedFunction.fog.enabled;
    setup.stageCount = static_cast<uint32_t>(std::clamp(combiners.generalCombinerCount, 1, GENERAL_COMBINERS));
    setup.constantsPerStage = true;
    for (int index = 0; index < GENERAL_COMBINERS; index++) {
        const GeneralCombinerState &state = combiners.stages[index];
        shader::CombinerStage &stage = setup.stages[static_cast<size_t>(index)];
        stage.rgb = PortionOf(state.rgb, fogEnabled);
        stage.alpha = PortionOf(state.alpha, fogEnabled);
    }
    shader::FinalCombiner &last = setup.finalCombiner;
    const CombinerVariableState *variables = combiners.finalVariables;
    last.a = InputOf(variables[0], fogEnabled);
    last.b = InputOf(variables[1], fogEnabled);
    last.c = InputOf(variables[2], fogEnabled);
    last.d = InputOf(variables[3], fogEnabled);
    last.e = InputOf(variables[4], fogEnabled);
    last.f = InputOf(variables[5], fogEnabled);
    last.g = InputOf(variables[6], fogEnabled);
    last.clampSum = combiners.colorSumClamp;
    last.complementSpecular = false;
    last.complementSpare0 = false;
    static_cast<void>(ApplyRegisterCombinerConstants(context, setup));
}

void WritePixelPipeline(const Context &context, gpu::PushBuffer &push)
{
    if (!context.state.textureShaders.enabled || !ResolveTextureShader(context).usesConstantEye)
        return;
    const GLfloat *eye = context.state.textureShaders.constantEye;
    push.MethodFloats(NV097_SET_EYE_VECTOR, {eye[0], eye[1], eye[2]});
}

}  // namespace xodk::graphics::gl
