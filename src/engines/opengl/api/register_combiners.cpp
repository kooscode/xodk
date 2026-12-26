// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// NV_register_combiners and NV_register_combiners2 (their specifications' §3.8.12, errors and state tables): the
// combiner parameters, each general combiner's inputs and outputs, the final combiner's inputs, the per-stage constants,
// their queries, and the pixel pipeline's enables (GL_REGISTER_COMBINERS_NV, GL_PER_STAGE_CONSTANTS_NV, and
// GL_TEXTURE_SHADER_NV, whose texture environment is in texture_shader.cpp). The emission is in emit/emit_combiners.cpp.

#include "engines/opengl/api/api.h"

#include "engines/opengl/emit/emit_combiners.h"
#include "engines/opengl/state/display_lists.h"
#include "engines/opengl/texture/textures.h"
#include <algorithm>
#include <array>

namespace xodk::graphics::gl {

namespace {

using Kind = StateValue::Kind;

Context *ContextForCommand()
{
    Context *context = CurrentContext();
    if (context == nullptr || IsInsideBeginEnd(*context))
        return nullptr;
    return context;
}

// --- Names

// The general combiner a COMBINERi_NV names, or -1.
int StageOf(GLenum stage)
{
    if (stage >= GL_COMBINER0_NV && stage < GL_COMBINER0_NV + GENERAL_COMBINERS)
        return static_cast<int>(stage - GL_COMBINER0_NV);
    return -1;
}

// The portion GL_RGB or GL_ALPHA names (null for another value).
CombinerPortionState *PortionOf(GeneralCombinerState &stage, GLenum portion)
{
    if (portion == GL_RGB)
        return &stage.rgb;
    if (portion == GL_ALPHA)
        return &stage.alpha;
    return nullptr;
}

// The variable VARIABLE_A_NV ... names (A to D, or to G for the final combiner), or -1.
int VariableOf(GLenum variable, int count)
{
    if (variable >= GL_VARIABLE_A_NV && variable < GL_VARIABLE_A_NV + static_cast<GLenum>(count))
        return static_cast<int>(variable - GL_VARIABLE_A_NV);
    return -1;
}

bool IsTextureRegister(GLenum name)
{
    return name >= GL_TEXTURE0_ARB && name < GL_TEXTURE0_ARB + TEXTURE_UNITS;
}

// The registers a combiner reads (table NV_register_combiners.1), and those the final combiner adds.
bool IsReadableRegister(GLenum name, bool finalCombiner)
{
    switch (name) {
    case GL_ZERO:
    case GL_CONSTANT_COLOR0_NV:
    case GL_CONSTANT_COLOR1_NV:
    case GL_FOG:
    case GL_PRIMARY_COLOR_NV:
    case GL_SECONDARY_COLOR_NV:
    case GL_SPARE0_NV:
    case GL_SPARE1_NV:
        return true;
    case GL_E_TIMES_F_NV:
    case GL_SPARE0_PLUS_SECONDARY_COLOR_NV:
        return finalCombiner;
    default:
        return IsTextureRegister(name);
    }
}

// The registers a general combiner writes, or GL_DISCARD_NV.
bool IsWritableRegister(GLenum name)
{
    switch (name) {
    case GL_DISCARD_NV:
    case GL_PRIMARY_COLOR_NV:
    case GL_SECONDARY_COLOR_NV:
    case GL_SPARE0_NV:
    case GL_SPARE1_NV:
        return true;
    default:
        return IsTextureRegister(name);
    }
}

bool IsMapping(GLenum mapping)
{
    return mapping >= GL_UNSIGNED_IDENTITY_NV && mapping <= GL_SIGNED_NEGATE_NV;
}

bool IsComponentUsage(GLenum usage)
{
    return usage == GL_RGB || usage == GL_ALPHA || usage == GL_BLUE;
}

// --- Parameters

// Stores a constant colour clamped to 0 to 1, and packed as the combiners take it; whether it changed (a draw then sends
// the constants again).
bool SetConstantColor(GLfloat (&color)[4], uint32_t &packed, const GLfloat *values)
{
    bool changed = false;
    for (int channel = 0; channel < 4; channel++) {
        GLfloat value = std::clamp(values[channel], 0.0f, 1.0f);
        changed = changed || value != color[channel];
        color[channel] = value;
    }
    if (changed)
        packed = PackCombinerColor(color);
    return changed;
}

void SetParameter(GLenum name, const GLfloat *values)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    RegisterCombinerState &combiners = context->state.registerCombiners;
    switch (name) {
    case GL_CONSTANT_COLOR0_NV:
    case GL_CONSTANT_COLOR1_NV:
        if (SetConstantColor(combiners.constantColors[name - GL_CONSTANT_COLOR0_NV], combiners.packedConstants[name - GL_CONSTANT_COLOR0_NV], values))
            context->MarkDirty(Dirty::COMBINER_CONSTANTS);
        return;
    case GL_NUM_GENERAL_COMBINERS_NV: {
        auto count = static_cast<int>(values[0]);
        if (count < 1 || count > GENERAL_COMBINERS) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        if (combiners.generalCombinerCount == count)
            return;
        combiners.generalCombinerCount = count;
        break;
    }
    case GL_COLOR_SUM_CLAMP_NV: {
        bool clamp = values[0] != 0.0f;
        if (combiners.colorSumClamp == clamp)
            return;
        combiners.colorSumClamp = clamp;
        break;
    }
    default:
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    CombinerWiringChanged(*context);
}

bool IsColorParameter(GLenum name)
{
    return name == GL_CONSTANT_COLOR0_NV || name == GL_CONSTANT_COLOR1_NV;
}

// --- Stages

void SetInput(GLenum stageName, GLenum portionName, GLenum variableName, GLenum input, GLenum mapping, GLenum usage)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    int stage = StageOf(stageName);
    int variable = VariableOf(variableName, COMBINER_VARIABLES);
    CombinerPortionState *portion = stage >= 0 ? PortionOf(context->state.registerCombiners.stages[stage], portionName) : nullptr;
    if (portion == nullptr || variable < 0 || !IsReadableRegister(input, false) || !IsMapping(mapping) || !IsComponentUsage(usage)) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    // RGB reads RGB or alpha, alpha reads alpha or blue; the fog register's alpha is the final combiner's only.
    bool rgbPortion = portionName == GL_RGB;
    if ((rgbPortion && usage == GL_BLUE) || (!rgbPortion && usage == GL_RGB) || (input == GL_FOG && usage == GL_ALPHA)) {
        RecordError(*context, GL_INVALID_OPERATION);
        return;
    }
    CombinerVariableState wired{input, mapping, usage};
    // Titles send whole set-ups again, most of them unchanged.
    if (portion->variables[variable] == wired)
        return;
    portion->variables[variable] = wired;
    CombinerWiringChanged(*context);
}

bool IsScale(GLenum scale)
{
    return scale == GL_NONE || scale == GL_SCALE_BY_TWO_NV || scale == GL_SCALE_BY_FOUR_NV || scale == GL_SCALE_BY_ONE_HALF_NV;
}

void SetOutput(GLenum stageName, GLenum portionName, GLenum abOutput, GLenum cdOutput, GLenum sumOutput, GLenum scale, GLenum bias,
               GLboolean abDotProduct, GLboolean cdDotProduct, GLboolean muxSum)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    int stage = StageOf(stageName);
    CombinerPortionState *portion = stage >= 0 ? PortionOf(context->state.registerCombiners.stages[stage], portionName) : nullptr;
    bool validBias = bias == GL_NONE || bias == GL_BIAS_BY_NEGATIVE_ONE_HALF_NV;
    if (portion == nullptr || !IsWritableRegister(abOutput) || !IsWritableRegister(cdOutput) || !IsWritableRegister(sumOutput) || !IsScale(scale)
        || !validBias) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (portionName == GL_ALPHA && (abDotProduct != GL_FALSE || cdDotProduct != GL_FALSE)) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    bool scaleTakesNoBias = scale == GL_SCALE_BY_ONE_HALF_NV || scale == GL_SCALE_BY_FOUR_NV;
    auto clash = [](GLenum first, GLenum second) {
        return first != GL_DISCARD_NV && first == second;
    };
    if ((scaleTakesNoBias && bias == GL_BIAS_BY_NEGATIVE_ONE_HALF_NV) || clash(abOutput, cdOutput) || clash(abOutput, sumOutput)
        || clash(cdOutput, sumOutput)) {
        RecordError(*context, GL_INVALID_OPERATION);
        return;
    }
    CombinerPortionState wired = *portion;
    wired.abOutput = abOutput;
    wired.cdOutput = cdOutput;
    wired.sumOutput = sumOutput;
    wired.scale = scale;
    wired.bias = bias;
    wired.abDotProduct = abDotProduct != GL_FALSE;
    wired.cdDotProduct = cdDotProduct != GL_FALSE;
    wired.muxSum = muxSum != GL_FALSE;
    if (*portion == wired)
        return;
    *portion = wired;
    CombinerWiringChanged(*context);
}

void SetFinalInput(GLenum variableName, GLenum input, GLenum mapping, GLenum usage)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    int variable = VariableOf(variableName, FINAL_COMBINER_VARIABLES);
    bool validMapping = mapping == GL_UNSIGNED_IDENTITY_NV || mapping == GL_UNSIGNED_INVERT_NV;
    if (variable < 0 || !IsReadableRegister(input, true) || !validMapping || !IsComponentUsage(usage)) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    bool isG = variableName == GL_VARIABLE_G_NV;
    bool pseudoRegister = input == GL_E_TIMES_F_NV || input == GL_SPARE0_PLUS_SECONDARY_COLOR_NV;
    bool eToG = variableName == GL_VARIABLE_E_NV || variableName == GL_VARIABLE_F_NV || isG;
    bool invalid = (eToG && pseudoRegister) || (variableName == GL_VARIABLE_A_NV && input == GL_SPARE0_PLUS_SECONDARY_COLOR_NV)
                   || (isG && usage == GL_RGB) || (!isG && usage == GL_BLUE) || (pseudoRegister && usage != GL_RGB);
    if (invalid) {
        RecordError(*context, GL_INVALID_OPERATION);
        return;
    }
    CombinerVariableState wired{input, mapping, usage};
    CombinerVariableState &kept = context->state.registerCombiners.finalVariables[variable];
    if (kept == wired)
        return;
    kept = wired;
    CombinerWiringChanged(*context);
}

// --- Queries

// A variable's parameter (COMBINER_INPUT_NV, COMBINER_MAPPING_NV, COMBINER_COMPONENT_USAGE_NV), or false.
bool VariableParameter(const CombinerVariableState &variable, GLenum name, GLint *value)
{
    switch (name) {
    case GL_COMBINER_INPUT_NV:
        *value = static_cast<GLint>(variable.input);
        return true;
    case GL_COMBINER_MAPPING_NV:
        *value = static_cast<GLint>(variable.mapping);
        return true;
    case GL_COMBINER_COMPONENT_USAGE_NV:
        *value = static_cast<GLint>(variable.componentUsage);
        return true;
    default:
        return false;
    }
}

void GetInputParameter(GLenum stageName, GLenum portionName, GLenum variableName, GLenum name, GLint *value)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    int stage = StageOf(stageName);
    int variable = VariableOf(variableName, COMBINER_VARIABLES);
    CombinerPortionState *portion = stage >= 0 ? PortionOf(context->state.registerCombiners.stages[stage], portionName) : nullptr;
    if (portion == nullptr || variable < 0 || !VariableParameter(portion->variables[variable], name, value))
        RecordError(*context, GL_INVALID_ENUM);
}

void GetOutputParameter(GLenum stageName, GLenum portionName, GLenum name, GLint *value)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    int stage = StageOf(stageName);
    CombinerPortionState *portion = stage >= 0 ? PortionOf(context->state.registerCombiners.stages[stage], portionName) : nullptr;
    if (portion == nullptr) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    switch (name) {
    case GL_COMBINER_AB_OUTPUT_NV:
        *value = static_cast<GLint>(portion->abOutput);
        return;
    case GL_COMBINER_CD_OUTPUT_NV:
        *value = static_cast<GLint>(portion->cdOutput);
        return;
    case GL_COMBINER_SUM_OUTPUT_NV:
        *value = static_cast<GLint>(portion->sumOutput);
        return;
    case GL_COMBINER_SCALE_NV:
        *value = static_cast<GLint>(portion->scale);
        return;
    case GL_COMBINER_BIAS_NV:
        *value = static_cast<GLint>(portion->bias);
        return;
    case GL_COMBINER_AB_DOT_PRODUCT_NV:
        *value = portion->abDotProduct ? GL_TRUE : GL_FALSE;
        return;
    case GL_COMBINER_CD_DOT_PRODUCT_NV:
        *value = portion->cdDotProduct ? GL_TRUE : GL_FALSE;
        return;
    case GL_COMBINER_MUX_SUM_NV:
        *value = portion->muxSum ? GL_TRUE : GL_FALSE;
        return;
    default:
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
}

void GetFinalInputParameter(GLenum variableName, GLenum name, GLint *value)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    int variable = VariableOf(variableName, FINAL_COMBINER_VARIABLES);
    if (variable < 0 || !VariableParameter(context->state.registerCombiners.finalVariables[variable], name, value))
        RecordError(*context, GL_INVALID_ENUM);
}

}  // namespace

// --- The pixel pipeline's enables and state queries (api.h)

bool SetPixelPipelineCapability(Context &context, GLenum capability, bool enabled)
{
    switch (capability) {
    case GL_REGISTER_COMBINERS_NV:
        if (context.state.registerCombiners.enabled == enabled)
            return true;
        context.state.registerCombiners.enabled = enabled;
        context.MarkDirty(Dirty::COMBINER_MODE);
        // The fixed function's specular switch, which passes the secondary colour register (emit/fixed_function.cpp,
        // WriteLightingSwitches); a vertex program passes it always. Not the lights themselves.
        context.MarkDirty(Dirty::FIXED_FUNCTION_MODE);
        return true;
    case GL_PER_STAGE_CONSTANTS_NV:
        if (context.state.registerCombiners.perStageConstants == enabled)
            return true;
        context.state.registerCombiners.perStageConstants = enabled;
        CombinerWiringChanged(context);
        return true;
    case GL_TEXTURE_SHADER_NV:
        context.state.textureShaders.enabled = enabled;
        MarkTexturesDirty(context);
        return true;
    default:
        return false;
    }
}

bool IsPixelPipelineCapabilityEnabled(const Context &context, GLenum capability, bool *enabled)
{
    switch (capability) {
    case GL_REGISTER_COMBINERS_NV:
        *enabled = context.state.registerCombiners.enabled;
        return true;
    case GL_PER_STAGE_CONSTANTS_NV:
        *enabled = context.state.registerCombiners.perStageConstants;
        return true;
    case GL_TEXTURE_SHADER_NV:
        *enabled = context.state.textureShaders.enabled;
        return true;
    default:
        return false;
    }
}

bool QueryPixelPipeline(const Context &context, GLenum name, StateValue &value)
{
    const RegisterCombinerState &combiners = context.state.registerCombiners;
    switch (name) {
    case GL_NUM_GENERAL_COMBINERS_NV:
        value.Set(Kind::INTEGER, {static_cast<double>(combiners.generalCombinerCount)});
        return true;
    case GL_MAX_GENERAL_COMBINERS_NV:
        value.Set(Kind::INTEGER, {GENERAL_COMBINERS});
        return true;
    case GL_COLOR_SUM_CLAMP_NV:
        value.Set(Kind::BOOLEAN, {combiners.colorSumClamp ? 1.0 : 0.0});
        return true;
    case GL_CONSTANT_COLOR0_NV:
    case GL_CONSTANT_COLOR1_NV: {
        const GLfloat *color = combiners.constantColors[name - GL_CONSTANT_COLOR0_NV];
        value.Set(Kind::NORMALIZED, {color[0], color[1], color[2], color[3]});
        return true;
    }
    default:
        return false;
    }
}

// --- The entry points

extern "C" void APIENTRY glCombinerParameterfvNV(GLenum name, const GLfloat *values)
{
    std::array<GLfloat, 4> copy = {values[0], 0.0f, 0.0f, 0.0f};
    if (IsColorParameter(name))
        copy = {values[0], values[1], values[2], values[3]};
    if (RecordInList([=] { glCombinerParameterfvNV(name, copy.data()); }))
        return;
    SetParameter(name, copy.data());
}

extern "C" void APIENTRY glCombinerParameterivNV(GLenum name, const GLint *values)
{
    std::array<GLfloat, 4> copy = {static_cast<GLfloat>(values[0]), 0.0f, 0.0f, 0.0f};
    if (IsColorParameter(name)) {
        for (size_t channel = 0; channel < 4; channel++)
            copy[channel] = IntegerToColor(values[channel]);
    }
    glCombinerParameterfvNV(name, copy.data());
}

// The colours take a vector.
extern "C" void APIENTRY glCombinerParameterfNV(GLenum name, GLfloat value)
{
    if (IsColorParameter(name)) {
        if (Context *context = ContextForCommand())
            RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    glCombinerParameterfvNV(name, &value);
}

extern "C" void APIENTRY glCombinerParameteriNV(GLenum name, GLint value)
{
    glCombinerParameterfNV(name, static_cast<GLfloat>(value));
}

extern "C" void APIENTRY glCombinerInputNV(GLenum stage, GLenum portion, GLenum variable, GLenum input, GLenum mapping, GLenum componentUsage)
{
    if (RecordInList([=] { glCombinerInputNV(stage, portion, variable, input, mapping, componentUsage); }))
        return;
    SetInput(stage, portion, variable, input, mapping, componentUsage);
}

extern "C" void APIENTRY glCombinerOutputNV(GLenum stage, GLenum portion, GLenum abOutput, GLenum cdOutput, GLenum sumOutput, GLenum scale, GLenum bias,
                                            GLboolean abDotProduct, GLboolean cdDotProduct, GLboolean muxSum)
{
    if (RecordInList([=] { glCombinerOutputNV(stage, portion, abOutput, cdOutput, sumOutput, scale, bias, abDotProduct, cdDotProduct, muxSum); }))
        return;
    SetOutput(stage, portion, abOutput, cdOutput, sumOutput, scale, bias, abDotProduct, cdDotProduct, muxSum);
}

extern "C" void APIENTRY glFinalCombinerInputNV(GLenum variable, GLenum input, GLenum mapping, GLenum componentUsage)
{
    if (RecordInList([=] { glFinalCombinerInputNV(variable, input, mapping, componentUsage); }))
        return;
    SetFinalInput(variable, input, mapping, componentUsage);
}

extern "C" void APIENTRY glGetCombinerInputParameterivNV(GLenum stage, GLenum portion, GLenum variable, GLenum name, GLint *values)
{
    GetInputParameter(stage, portion, variable, name, values);
}

extern "C" void APIENTRY glGetCombinerInputParameterfvNV(GLenum stage, GLenum portion, GLenum variable, GLenum name, GLfloat *values)
{
    GLint value = 0;
    GetInputParameter(stage, portion, variable, name, &value);
    values[0] = static_cast<GLfloat>(value);
}

extern "C" void APIENTRY glGetCombinerOutputParameterivNV(GLenum stage, GLenum portion, GLenum name, GLint *values)
{
    GetOutputParameter(stage, portion, name, values);
}

extern "C" void APIENTRY glGetCombinerOutputParameterfvNV(GLenum stage, GLenum portion, GLenum name, GLfloat *values)
{
    GLint value = 0;
    GetOutputParameter(stage, portion, name, &value);
    values[0] = static_cast<GLfloat>(value);
}

extern "C" void APIENTRY glGetFinalCombinerInputParameterivNV(GLenum variable, GLenum name, GLint *values)
{
    GetFinalInputParameter(variable, name, values);
}

extern "C" void APIENTRY glGetFinalCombinerInputParameterfvNV(GLenum variable, GLenum name, GLfloat *values)
{
    GLint value = 0;
    GetFinalInputParameter(variable, name, &value);
    values[0] = static_cast<GLfloat>(value);
}

// --- NV_register_combiners2

extern "C" void APIENTRY glCombinerStageParameterfvNV(GLenum stage, GLenum name, const GLfloat *values)
{
    std::array<GLfloat, 4> copy = {values[0], values[1], values[2], values[3]};
    if (RecordInList([=] { glCombinerStageParameterfvNV(stage, name, copy.data()); }))
        return;
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    int index = StageOf(stage);
    if (index < 0 || !IsColorParameter(name)) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    GeneralCombinerState &combiner = context->state.registerCombiners.stages[index];
    if (SetConstantColor(combiner.constantColors[name - GL_CONSTANT_COLOR0_NV], combiner.packedConstants[name - GL_CONSTANT_COLOR0_NV], copy.data()))
        context->MarkDirty(Dirty::COMBINER_CONSTANTS);
}

extern "C" void APIENTRY glGetCombinerStageParameterfvNV(GLenum stage, GLenum name, GLfloat *values)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    int index = StageOf(stage);
    if (index < 0 || !IsColorParameter(name)) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    const GLfloat *color = context->state.registerCombiners.stages[index].constantColors[name - GL_CONSTANT_COLOR0_NV];
    std::copy(color, color + 4, values);
}

}  // namespace xodk::graphics::gl
