// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The texture environments as register combiners (texture/textures.h). Every GL
// texture function is one general combiner stage per unit, written as ARB_texture_env_combine's functions: the GL 1.5
// modes (GL_REPLACE, GL_MODULATE, GL_DECAL, GL_BLEND, GL_ADD) by their tables 3.22 and 3.23 for the texture's base
// format, GL_COMBINE as it is. A stage computes A * B + C * D (or the dot product A . B) into spare 0, which the next
// stage reads as GL_PREVIOUS and the final combiner passes on:
//   REPLACE      a0 * 1               MODULATE    a0 * a1
//   ADD          a0 * 1 + a1 * 1      ADD_SIGNED  the same, biased by -1/2
//   SUBTRACT     a0 * 1 + a1 * -1     INTERPOLATE a0 * a2 + a1 * (1 - a2)
//   DOT3_RGB(A)  (2 a0 - 1) . (2 a1 - 1), into the alpha too for DOT3_RGBA
// A texture whose base format lacks colour (GL_ALPHA) reads as colour 0, one that lacks alpha (GL_RGB, GL_LUMINANCE) as
// alpha 1, whatever the NV2A's format returns for them. NV_texture_shader adds GL_NONE, which passes the previous colour
// on, as do HILO and texture offset textures in every mode; with texture shaders on, a unit takes part when its shader
// operation gives a colour (a pass-through stage's is its coordinates).

#include "engines/opengl/texture/textures.h"

#include "engines/opengl/state/rounding.h"
#include "engines/opengl/texture/texture_shader.h"

#include <algorithm>
#include <cmath>

namespace xodk::graphics::gl {

namespace {

using shader::CombinerInput;
using shader::CombinerPortion;
using shader::CombinerRegister;
using shader::InputMapping;

constexpr CombinerInput ZERO_INPUT = {CombinerRegister::ZERO, false, InputMapping::UNSIGNED_IDENTITY};

// What a unit's stage reads: the units that texture and their base formats, the units whose texture keeps its value in
// the alpha channel (a 24-bit depth texture without the compare, texture/depth_formats.cpp), and the register
// GL_PREVIOUS names.
struct StageInputs {
    bool textured[TEXTURE_UNITS];
    BaseFormat base[TEXTURE_UNITS];
    bool valueInAlpha[TEXTURE_UNITS];
    CombinerRegister previous;
};

CombinerInput Inverted(CombinerInput input)
{
    input.mapping = input.mapping == InputMapping::UNSIGNED_INVERT ? InputMapping::UNSIGNED_IDENTITY : InputMapping::UNSIGNED_INVERT;
    return input;
}

// A [0, 1] input expanded to [-1, 1] (2x - 1; of an inverted input, 1 - 2x).
CombinerInput Expanded(CombinerInput input)
{
    input.mapping = input.mapping == InputMapping::UNSIGNED_INVERT ? InputMapping::EXPAND_NEGATE : InputMapping::EXPAND_NORMAL;
    return input;
}

// The register a texture source names, or -1 for one that is not a texture.
int TextureUnitOf(GLenum source, int unit)
{
    if (source == GL_TEXTURE)
        return unit;
    if (source >= GL_TEXTURE0 && source < GL_TEXTURE0 + TEXTURE_UNITS)
        return static_cast<int>(source - GL_TEXTURE0);
    return -1;
}

// An argument (source and operand) of unit's stage as a combiner input; alphaPortion: the stage's alpha half.
CombinerInput InputOf(const StageInputs &inputs, int unit, const CombineArgument &argument, bool alphaPortion)
{
    bool alpha = alphaPortion || argument.operand == GL_SRC_ALPHA || argument.operand == GL_ONE_MINUS_SRC_ALPHA;
    bool invert = argument.operand == GL_ONE_MINUS_SRC_COLOR || argument.operand == GL_ONE_MINUS_SRC_ALPHA;
    CombinerInput input{CombinerRegister::ZERO, alpha, InputMapping::UNSIGNED_IDENTITY};
    int textureUnit = TextureUnitOf(argument.source, unit);
    if (textureUnit >= 0) {
        // A texture of a unit that does not texture reads as 0 (ARB_texture_env_crossbar leaves it undefined).
        if (!inputs.textured[textureUnit])
            return invert ? Inverted(ZERO_INPUT) : ZERO_INPUT;
        BaseFormat base = inputs.base[textureUnit];
        bool hasColor = base != BaseFormat::ALPHA;
        bool hasAlpha = base != BaseFormat::RGB && base != BaseFormat::LUMINANCE;
        if (alpha && !hasAlpha)
            return invert ? ZERO_INPUT : Inverted(ZERO_INPUT);
        if (!alpha && !hasColor)
            return invert ? Inverted(ZERO_INPUT) : ZERO_INPUT;
        input.source = static_cast<CombinerRegister>(static_cast<int>(CombinerRegister::TEXTURE_0) + textureUnit);
        if (inputs.valueInAlpha[textureUnit])
            input.alpha = true;
    } else if (argument.source == GL_CONSTANT) {
        input.source = CombinerRegister::CONSTANT_0;
    } else if (argument.source == GL_PRIMARY_COLOR) {
        input.source = CombinerRegister::DIFFUSE;
    } else {
        input.source = inputs.previous;
    }
    return invert ? Inverted(input) : input;
}

shader::OutputScale ScaleOf(float scale, bool biased)
{
    if (biased)
        return scale > 1.5f ? shader::OutputScale::MINUS_HALF_TIMES_TWO : shader::OutputScale::MINUS_HALF;
    if (scale > 3.0f)
        return shader::OutputScale::TIMES_FOUR;
    return scale > 1.5f ? shader::OutputScale::TIMES_TWO : shader::OutputScale::NONE;
}

// Fills one half of a stage with a combine function of its three arguments; returns whether it was GL_DOT3_RGBA (whose
// result the RGB half writes into the alpha as well).
bool SetFunction(CombinerPortion &portion, GLenum function, const CombinerInput (&arguments)[3], float scale, bool rgb)
{
    const CombinerInput one = Inverted(ZERO_INPUT);
    const CombinerInput minusOne = shader::MINUS_ONE;
    portion.a = arguments[0];
    portion.b = one;
    portion.c = ZERO_INPUT;
    portion.d = ZERO_INPUT;
    portion.sumOutput = CombinerRegister::SPARE_0;
    portion.scale = ScaleOf(scale, function == GL_ADD_SIGNED);
    switch (function) {
    case GL_MODULATE:
        portion.b = arguments[1];
        return false;
    case GL_ADD:
    case GL_ADD_SIGNED:
        portion.c = arguments[1];
        portion.d = one;
        return false;
    case GL_SUBTRACT:
        portion.c = arguments[1];
        portion.d = minusOne;
        return false;
    case GL_INTERPOLATE:
        portion.b = arguments[2];
        portion.c = arguments[1];
        portion.d = Inverted(arguments[2]);
        return false;
    case GL_DOT3_RGB:
    case GL_DOT3_RGBA:
    case GL_DOT3_RGB_EXT:
    case GL_DOT3_RGBA_EXT:
        if (!rgb)
            return false;
        portion.a = Expanded(arguments[0]);
        portion.b = Expanded(arguments[1]);
        portion.abDotProduct = true;
        portion.abOutput = CombinerRegister::SPARE_0;
        portion.sumOutput = CombinerRegister::ZERO;
        portion.abBlueToAlpha = function == GL_DOT3_RGBA || function == GL_DOT3_RGBA_EXT;
        return portion.abBlueToAlpha;
    default:
        // GL_REPLACE.
        return false;
    }
}

// The combine functions (RGB and alpha) a GL 1.5 mode is for a texture of base format (tables 3.22, 3.23).
struct ModeFunctions {
    CombineFunction rgb;
    CombineFunction alpha;
};

constexpr CombineArgument TEXTURE_COLOR = {GL_TEXTURE, GL_SRC_COLOR};
constexpr CombineArgument TEXTURE_ALPHA = {GL_TEXTURE, GL_SRC_ALPHA};
constexpr CombineArgument PREVIOUS_COLOR = {GL_PREVIOUS, GL_SRC_COLOR};
constexpr CombineArgument PREVIOUS_ALPHA = {GL_PREVIOUS, GL_SRC_ALPHA};
constexpr CombineArgument CONSTANT_COLOR = {GL_CONSTANT, GL_SRC_COLOR};
constexpr CombineArgument CONSTANT_ALPHA = {GL_CONSTANT, GL_SRC_ALPHA};

CombineFunction Function(GLenum function, CombineArgument first, CombineArgument second = PREVIOUS_COLOR, CombineArgument third = PREVIOUS_COLOR)
{
    return CombineFunction{function, {first, second, third}, 1.0f};
}

ModeFunctions FunctionsOf(const TextureEnvironment &environment, BaseFormat base)
{
    bool alphaOnly = base == BaseFormat::ALPHA;
    bool noAlpha = base == BaseFormat::RGB || base == BaseFormat::LUMINANCE;
    CombineFunction keepColor = Function(GL_REPLACE, PREVIOUS_COLOR);
    CombineFunction keepAlpha = Function(GL_REPLACE, PREVIOUS_ALPHA);
    CombineFunction modulateAlpha = Function(GL_MODULATE, PREVIOUS_ALPHA, TEXTURE_ALPHA);
    bool noColor = base == BaseFormat::HILO || base == BaseFormat::DSDT || base == BaseFormat::DSDT_MAG;
    if (environment.mode == GL_NONE || noColor)
        return ModeFunctions{keepColor, keepAlpha};
    switch (environment.mode) {
    case GL_COMBINE:
        return ModeFunctions{environment.rgb, environment.alpha};
    case GL_REPLACE:
        return ModeFunctions{alphaOnly ? keepColor : Function(GL_REPLACE, TEXTURE_COLOR), noAlpha ? keepAlpha : Function(GL_REPLACE, TEXTURE_ALPHA)};
    case GL_DECAL:
        if (base == BaseFormat::RGB || base == BaseFormat::LUMINANCE)
            return ModeFunctions{Function(GL_REPLACE, TEXTURE_COLOR), keepAlpha};
        if (base == BaseFormat::RGBA || base == BaseFormat::LUMINANCE_ALPHA)
            return ModeFunctions{Function(GL_INTERPOLATE, TEXTURE_COLOR, PREVIOUS_COLOR, TEXTURE_ALPHA), keepAlpha};
        return ModeFunctions{keepColor, keepAlpha};
    case GL_BLEND: {
        CombineFunction blendColor = Function(GL_INTERPOLATE, CONSTANT_COLOR, PREVIOUS_COLOR, TEXTURE_COLOR);
        if (alphaOnly)
            return ModeFunctions{keepColor, modulateAlpha};
        if (base == BaseFormat::INTENSITY)
            return ModeFunctions{blendColor, Function(GL_INTERPOLATE, CONSTANT_ALPHA, PREVIOUS_ALPHA, TEXTURE_ALPHA)};
        return ModeFunctions{blendColor, noAlpha ? keepAlpha : modulateAlpha};
    }
    case GL_ADD:
        if (alphaOnly)
            return ModeFunctions{keepColor, modulateAlpha};
        if (base == BaseFormat::INTENSITY)
            return ModeFunctions{Function(GL_ADD, PREVIOUS_COLOR, TEXTURE_COLOR), Function(GL_ADD, PREVIOUS_ALPHA, TEXTURE_ALPHA)};
        return ModeFunctions{Function(GL_ADD, PREVIOUS_COLOR, TEXTURE_COLOR), noAlpha ? keepAlpha : modulateAlpha};
    default:
        // GL_MODULATE.
        return ModeFunctions{alphaOnly ? keepColor : Function(GL_MODULATE, PREVIOUS_COLOR, TEXTURE_COLOR), noAlpha ? keepAlpha : modulateAlpha};
    }
}

// A colour of 0 to 1 as A8R8G8B8.
uint32_t PackColor(const GLfloat (&color)[4])
{
    auto channel = [&color](int index) {
        return static_cast<uint32_t>(RoundToInteger(std::clamp(color[index], 0.0f, 1.0f) * 255.0f));
    };
    return (channel(3) << 24) | (channel(0) << 16) | (channel(1) << 8) | channel(2);
}

// A stage's mode for what it samples. A depth texture the stage compares takes the 3D projective mode: only it compares
// with r (divided by q); the 2D mode compares with 0 (xemu, after nxdk_pgraph_tests' shadow comparator tests, which run
// both modes on hardware).
shader::TextureStageMode StageModeOf(const StageTexture &stage)
{
    if (ComparesDepth(*stage.texture))
        return shader::TextureStageMode::PROJECT_3D;
    switch (stage.target) {
    case TextureTarget::THREE_D:
        return shader::TextureStageMode::PROJECT_3D;
    case TextureTarget::CUBE_MAP:
        return shader::TextureStageMode::CUBE_MAP;
    default:
        return shader::TextureStageMode::PROJECT_2D;
    }
}

}  // namespace

void BuildFixedFunctionPixels(const Context &context, shader::PixelSetup &setup)
{
    setup = shader::PixelSetup{};
    StageInputs inputs{};
    inputs.previous = CombinerRegister::DIFFUSE;
    std::optional<ResolvedTextureShader> shaders;
    if (context.state.textureShaders.enabled)
        shaders = ResolveTextureShader(context);
    for (int unit = 0; unit < TEXTURE_UNITS; unit++) {
        std::optional<StageTexture> stage = StageTextureOf(context, unit);
        inputs.textured[unit] = shaders ? shaders->stages[unit].producesColor : stage.has_value();
        inputs.base[unit] = stage ? BaseFormatOf(*stage->texture) : BaseFormat::RGBA;
        inputs.valueInAlpha[unit] = stage && DepthReadsAlpha(*stage->texture);
        setup.textureStages[static_cast<size_t>(unit)].mode = stage ? StageModeOf(*stage) : shader::TextureStageMode::NONE;
    }
    uint32_t count = 0;
    for (int unit = 0; unit < TEXTURE_UNITS; unit++) {
        if (!inputs.textured[unit])
            continue;
        const TextureEnvironment &environment = context.state.texture.units[unit].environment;
        ModeFunctions functions = FunctionsOf(environment, inputs.base[unit]);
        shader::CombinerStage &stage = setup.stages[count];
        CombinerInput rgbArguments[3];
        CombinerInput alphaArguments[3];
        for (int argument = 0; argument < 3; argument++) {
            rgbArguments[argument] = InputOf(inputs, unit, functions.rgb.arguments[argument], false);
            alphaArguments[argument] = InputOf(inputs, unit, functions.alpha.arguments[argument], true);
        }
        bool dotIntoAlpha = SetFunction(stage.rgb, functions.rgb.function, rgbArguments, functions.rgb.scale, true);
        if (dotIntoAlpha)
            stage.alpha = CombinerPortion{};
        else
            SetFunction(stage.alpha, functions.alpha.function, alphaArguments, functions.alpha.scale, false);
        stage.constant0 = PackColor(environment.color);
        inputs.previous = CombinerRegister::SPARE_0;
        count++;
    }
    if (count == 0) {
        // No unit textures: the vertex colour goes on as it is.
        const CombinerInput color[3] = {{CombinerRegister::DIFFUSE, false, InputMapping::UNSIGNED_IDENTITY}, ZERO_INPUT, ZERO_INPUT};
        const CombinerInput alpha[3] = {{CombinerRegister::DIFFUSE, true, InputMapping::UNSIGNED_IDENTITY}, ZERO_INPUT, ZERO_INPUT};
        SetFunction(setup.stages[0].rgb, GL_REPLACE, color, 1.0f, true);
        SetFunction(setup.stages[0].alpha, GL_REPLACE, alpha, 1.0f, false);
        count = 1;
    }
    setup.stageCount = count;
    setup.constantsPerStage = true;
    // RGB = (1 - 0) x spare 0; alpha = spare 0's.
    shader::FinalCombiner &last = setup.finalCombiner;
    last.a = ZERO_INPUT;
    last.b = ZERO_INPUT;
    last.c = CombinerInput{CombinerRegister::SPARE_0, false, InputMapping::UNSIGNED_IDENTITY};
    last.d = ZERO_INPUT;
    last.e = ZERO_INPUT;
    last.f = ZERO_INPUT;
    last.g = CombinerInput{CombinerRegister::SPARE_0, true, InputMapping::UNSIGNED_IDENTITY};
}

}  // namespace xodk::graphics::gl
