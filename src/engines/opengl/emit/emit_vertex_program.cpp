// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Vertex programs as NV2A methods (emit/emit_vertex_program.h).
//
// One program is resident at a time, loaded from slot 0 when the bound program is not the one the GPU holds. Programs
// read c0-c95 (the NV2A's constant slots 96-191): NV programs the environment parameters there, ARB programs the
// parameters the assembler placed (state, env, local, numbers), each recomputed from the context's state at a draw that
// follows a change and sent where it differs from what the GPU holds. The fixed-function pipeline keeps its matrices,
// lights and viewport in slots 0-95, so switching back needs no constants again, only its own groups (the viewport
// constants c-38 and c-37 that the program's viewport transform reads are written here, and the fixed-function VIEWPORT
// group sets them back). Programs run in the privileged transform range, as fixed function must on the NV2A and as
// shader::VertexProgram::Bind runs them: the viewport transform reads the privileged c-38 and c-37.

#include "engines/opengl/emit/emit_vertex_program.h"

#include "engines/opengl/emit/emitter.h"
#include "engines/opengl/state/same_words.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace xodk::graphics::gl {

namespace {

// Register c0 is the transform engine's constant slot 96.
constexpr uint32_t CONSTANT_SLOT_OF_C0 = 96;

// The words of the microcode (its load address and the program in methods of eight slots), of the constants (at worst
// one run per register: address, header, vector) and of the rest (mode, start, constant writes, viewport, colours).
constexpr size_t MICROCODE_WORDS = 2 + shader::PROGRAM_SLOTS * 4 + (shader::PROGRAM_SLOTS + gpu::PROGRAM_WORDS_PER_METHOD - 1) / gpu::PROGRAM_WORDS_PER_METHOD;
constexpr size_t CONSTANT_WORDS = PROGRAM_CONSTANT_REGISTERS * (2 + 1 + 4);
constexpr size_t MODE_WORDS = 6 + 10 + 8;

// The groups whose methods the program's mode words override (the fixed-function viewport constants and lighting
// switches) or that say another program runs: the mode words go again when one of them is dirty.
constexpr uint64_t MODE_GROUPS = static_cast<uint64_t>(Dirty::VERTEX_PROGRAM) | static_cast<uint64_t>(Dirty::PROGRAM_RESIDENCY)
                                 | static_cast<uint64_t>(Dirty::VIEWPORT) | static_cast<uint64_t>(Dirty::LIGHTS);

// The groups whose state the program's constants are made of (its parameters, state bindings, tracked matrices): the
// constants are worked out again when one of them is dirty.
constexpr uint64_t CONSTANT_GROUPS = MODE_GROUPS | static_cast<uint64_t>(Dirty::PROGRAM_CONSTANTS) | static_cast<uint64_t>(Dirty::TRANSFORM)
                                     | static_cast<uint64_t>(Dirty::TEXTURE_MATRICES) | static_cast<uint64_t>(Dirty::FOG)
                                     | static_cast<uint64_t>(Dirty::TEXTURE_GENERATION) | static_cast<uint64_t>(Dirty::CLIP_PLANES)
                                     | static_cast<uint64_t>(Dirty::POINTS_AND_LINES);

// The bound program, or its variant with the distances to the clip planes when they take stages (the fixed-function
// group COMBINERS chooses them, before the program is written).
const CompiledVertexProgram *ActiveProgram(const Context &context)
{
    const VertexProgramState &state = context.vertexProgram;
    if (!state.enabled)
        return nullptr;
    return ClipPlaneVariant(BoundVertexProgram(state), context.state.fixedFunction.derived.clipPlaneStages);
}

}  // namespace

const CompiledVertexProgram *ActiveVertexProgram(const Context &context)
{
    return ActiveProgram(context);
}

namespace {

// --- Matrices

void RowOf(const mat4 &matrix, int row, float value[4])
{
    for (int column = 0; column < 4; column++)
        value[column] = matrix[column][row];
}

// The matrix a binding names, its modifier applied.
void BoundMatrix(const Context &context, shader::StateMatrix which, int index, shader::MatrixModifier modifier, mat4 matrix)
{
    const TransformState &transform = context.state.transform;
    switch (which) {
    case shader::StateMatrix::MODEL_VIEW:
        glm_mat4_copy(const_cast<vec4 *>(transform.modelView.Top()), matrix);
        break;
    case shader::StateMatrix::PROJECTION:
        glm_mat4_copy(const_cast<vec4 *>(transform.projection.Top()), matrix);
        break;
    case shader::StateMatrix::MODEL_VIEW_PROJECTION:
        glm_mat4_mul(const_cast<vec4 *>(transform.projection.Top()), const_cast<vec4 *>(transform.modelView.Top()), matrix);
        break;
    case shader::StateMatrix::TEXTURE:
        glm_mat4_copy(const_cast<vec4 *>(transform.texture[std::clamp(index, 0, TEXTURE_UNITS - 1)].Top()), matrix);
        break;
    case shader::StateMatrix::PROGRAM:
        glm_mat4_copy(const_cast<vec4 *>(transform.program[std::clamp(index, 0, PROGRAM_MATRICES - 1)].Top()), matrix);
        break;
    }
    switch (modifier) {
    case shader::MatrixModifier::NONE:
        break;
    case shader::MatrixModifier::INVERSE:
        glm_mat4_inv(matrix, matrix);
        break;
    case shader::MatrixModifier::TRANSPOSE:
        glm_mat4_transpose(matrix);
        break;
    case shader::MatrixModifier::INVERSE_TRANSPOSE:
        glm_mat4_inv(matrix, matrix);
        glm_mat4_transpose(matrix);
        break;
    }
}

// NV_vertex_program's names for the same matrices.
bool TrackedMatrixOf(const Context &context, const TrackedMatrix &tracked, mat4 matrix)
{
    shader::StateMatrix which = shader::StateMatrix::MODEL_VIEW;
    int index = 0;
    if (tracked.matrix == GL_MODELVIEW) {
        which = shader::StateMatrix::MODEL_VIEW;
    } else if (tracked.matrix == GL_PROJECTION) {
        which = shader::StateMatrix::PROJECTION;
    } else if (tracked.matrix == GL_MODELVIEW_PROJECTION_NV) {
        which = shader::StateMatrix::MODEL_VIEW_PROJECTION;
    } else if (tracked.matrix == GL_TEXTURE) {
        which = shader::StateMatrix::TEXTURE;
        index = tracked.unit;
    } else if (tracked.matrix >= GL_TEXTURE0 && tracked.matrix < GL_TEXTURE0 + TEXTURE_UNITS) {
        which = shader::StateMatrix::TEXTURE;
        index = static_cast<int>(tracked.matrix - GL_TEXTURE0);
    } else if (tracked.matrix >= GL_MATRIX0_NV && tracked.matrix < GL_MATRIX0_NV + PROGRAM_MATRICES) {
        which = shader::StateMatrix::PROGRAM;
        index = static_cast<int>(tracked.matrix - GL_MATRIX0_NV);
    } else {
        return false;
    }
    shader::MatrixModifier modifier = shader::MatrixModifier::NONE;
    if (tracked.transform == GL_INVERSE_NV)
        modifier = shader::MatrixModifier::INVERSE;
    else if (tracked.transform == GL_TRANSPOSE_NV)
        modifier = shader::MatrixModifier::TRANSPOSE;
    else if (tracked.transform == GL_INVERSE_TRANSPOSE_NV)
        modifier = shader::MatrixModifier::INVERSE_TRANSPOSE;
    BoundMatrix(context, which, index, modifier, matrix);
    return true;
}

// --- State bindings (ARB_vertex_program tables 2.17ff)

// The last matrix a state binding's row was taken from, so that the four rows of one matrix are worked out once.
struct MatrixMemo {
    bool known = false;
    shader::StateItem item = shader::StateItem::MATRIX_ROW;
    shader::StateMatrix which = shader::StateMatrix::MODEL_VIEW;
    int index = 0;
    shader::MatrixModifier modifier = shader::MatrixModifier::NONE;
    mat4 matrix;
};

void Copy4(const GLfloat *from, float value[4])
{
    std::copy(from, from + 4, value);
}

void Set4(float value[4], float x, float y, float z, float w)
{
    value[0] = x;
    value[1] = y;
    value[2] = z;
    value[3] = w;
}

void MaterialValue(const Material &material, shader::StateProperty property, float value[4])
{
    switch (property) {
    case shader::StateProperty::AMBIENT:
        Copy4(material.ambient, value);
        return;
    case shader::StateProperty::DIFFUSE:
        Copy4(material.diffuse, value);
        return;
    case shader::StateProperty::SPECULAR:
        Copy4(material.specular, value);
        return;
    case shader::StateProperty::EMISSION:
        Copy4(material.emission, value);
        return;
    default:
        Set4(value, material.shininess, 0.0f, 0.0f, 1.0f);
        return;
    }
}

void LightValue(const LightSource &light, shader::StateProperty property, float value[4])
{
    switch (property) {
    case shader::StateProperty::AMBIENT:
        Copy4(light.ambient, value);
        return;
    case shader::StateProperty::DIFFUSE:
        Copy4(light.diffuse, value);
        return;
    case shader::StateProperty::SPECULAR:
        Copy4(light.specular, value);
        return;
    case shader::StateProperty::POSITION:
        Copy4(light.position, value);
        return;
    case shader::StateProperty::ATTENUATION:
        Set4(value, light.constantAttenuation, light.linearAttenuation, light.quadraticAttenuation, light.spotExponent);
        return;
    case shader::StateProperty::SPOT_DIRECTION:
        Set4(value, light.spotDirection[0], light.spotDirection[1], light.spotDirection[2], std::cos(glm_rad(light.spotCutoff)));
        return;
    default: {
        // The half-angle vector for a viewer at infinity: normalize(normalize(light direction) + (0, 0, 1)).
        vec3 direction = {light.position[0], light.position[1], light.position[2]};
        glm_vec3_normalize(direction);
        direction[2] += 1.0f;
        glm_vec3_normalize(direction);
        Set4(value, direction[0], direction[1], direction[2], 1.0f);
        return;
    }
    }
}

void StateValue(const Context &context, const shader::StateBinding &binding, MatrixMemo &memo, float value[4])
{
    const FixedFunctionState &fixedFunction = context.state.fixedFunction;
    const LightingState &lighting = fixedFunction.lighting;
    const Material &material = lighting.materials[binding.back ? 1 : 0];
    int light = std::clamp<int>(binding.index, 0, LIGHT_COUNT - 1);
    switch (binding.item) {
    case shader::StateItem::MATERIAL:
        MaterialValue(material, binding.property, value);
        return;
    case shader::StateItem::LIGHT:
        LightValue(lighting.lights[light], binding.property, value);
        return;
    case shader::StateItem::LIGHT_MODEL_AMBIENT:
        Copy4(lighting.modelAmbient, value);
        return;
    case shader::StateItem::LIGHT_MODEL_SCENE_COLOR:
        for (int channel = 0; channel < 3; channel++)
            value[channel] = material.emission[channel] + material.ambient[channel] * lighting.modelAmbient[channel];
        value[3] = material.diffuse[3];
        return;
    case shader::StateItem::LIGHT_PRODUCT: {
        float lightColor[4];
        float materialColor[4];
        LightValue(lighting.lights[light], binding.property, lightColor);
        MaterialValue(material, binding.property, materialColor);
        for (int channel = 0; channel < 4; channel++)
            value[channel] = lightColor[channel] * materialColor[channel];
        return;
    }
    case shader::StateItem::TEXTURE_GENERATION: {
        const CoordinateGeneration &generation =
            fixedFunction.textureGeneration[std::clamp<int>(binding.index, 0, TEXTURE_UNITS - 1)].coordinates[binding.row & 3];
        Copy4(binding.property == shader::StateProperty::EYE_PLANE ? generation.eyePlane : generation.objectPlane, value);
        return;
    }
    case shader::StateItem::FOG_COLOR:
        Copy4(fixedFunction.fog.color, value);
        return;
    case shader::StateItem::FOG_PARAMETERS: {
        const FogState &fog = fixedFunction.fog;
        float range = fog.end - fog.start;
        Set4(value, fog.density, fog.start, fog.end, range != 0.0f ? 1.0f / range : 0.0f);
        return;
    }
    case shader::StateItem::CLIP_PLANE:
        Copy4(fixedFunction.clipPlanes.planes[std::clamp<int>(binding.index, 0, CLIP_PLANE_COUNT - 1)], value);
        return;
    case shader::StateItem::CLIP_SPACE_PLANE: {
        // The index-th enabled plane (in eye coordinates; past the last, w >= 0, which every point meets) times the
        // inverse projection: its dot product with the program's clip-space position is the eye-space one, as long as
        // the program puts the projection last (state.matrix.mvp, or projection times model-view).
        GLfloat plane[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        int found = 0;
        for (int index = 0; index < CLIP_PLANE_COUNT; index++) {
            if (fixedFunction.clipPlanes.enabled[index] && found++ == binding.index)
                Copy4(fixedFunction.clipPlanes.planes[index], plane);
        }
        mat4 inverse;
        glm_mat4_inv(const_cast<vec4 *>(context.state.transform.projection.Top()), inverse);
        for (int column = 0; column < 4; column++)
            value[column] = plane[0] * inverse[column][0] + plane[1] * inverse[column][1] + plane[2] * inverse[column][2] + plane[3] * inverse[column][3];
        return;
    }
    case shader::StateItem::POINT_SIZE: {
        const PointState &points = fixedFunction.points;
        Set4(value, points.size, points.minimumSize, points.maximumSize, points.fadeThreshold);
        return;
    }
    case shader::StateItem::POINT_ATTENUATION: {
        const GLfloat *attenuation = fixedFunction.points.distanceAttenuation;
        Set4(value, attenuation[0], attenuation[1], attenuation[2], 1.0f);
        return;
    }
    case shader::StateItem::MATRIX_ROW: {
        bool same = memo.known && memo.item == binding.item && memo.which == binding.matrix && memo.index == binding.index
                    && memo.modifier == binding.modifier;
        if (!same) {
            memo = MatrixMemo{true, binding.item, binding.matrix, binding.index, binding.modifier, {}};
            BoundMatrix(context, binding.matrix, binding.index, binding.modifier, memo.matrix);
        }
        RowOf(memo.matrix, binding.row & 3, value);
        return;
    }
    case shader::StateItem::POSITION_ROW: {
        // The fixed-function transform as emitter.cpp sends it: viewport x projection x model-view.
        if (!memo.known || memo.item != binding.item) {
            mat4 viewport;
            ViewportMatrix(context, viewport);
            mat4 viewportProjection;
            glm_mat4_mul(viewport, const_cast<vec4 *>(context.state.transform.projection.Top()), viewportProjection);
            memo = MatrixMemo{true, binding.item, shader::StateMatrix::MODEL_VIEW, 0, shader::MatrixModifier::NONE, {}};
            glm_mat4_mul(viewportProjection, const_cast<vec4 *>(context.state.transform.modelView.Top()), memo.matrix);
        }
        RowOf(memo.matrix, binding.row & 3, value);
        return;
    }
    }
}

void ParameterValue(const Context &context, const VertexProgramObject &object, const shader::ProgramParameter &parameter, MatrixMemo &memo, float value[4])
{
    switch (parameter.source) {
    case shader::ParameterSource::LITERAL:
        std::copy(parameter.value, parameter.value + 4, value);
        return;
    case shader::ParameterSource::ENVIRONMENT:
        Copy4(context.vertexProgram.environment[parameter.index], value);
        return;
    case shader::ParameterSource::LOCAL:
        Copy4(object.local[parameter.index], value);
        return;
    case shader::ParameterSource::STATE:
        StateValue(context, parameter.state, memo, value);
        return;
    }
}

// --- Writing

// The program memory holds several programs one after another (they have no jumps, so any start works): a program
// loaded once runs again from where it is. When the next one does not fit, the memory is started over.
const ResidentProgram *FindResidentProgram(const VertexProgramState &state, uint64_t serial)
{
    for (uint32_t index = 0; index < state.residentCount; index++) {
        if (state.resident[index].serial == serial)
            return &state.resident[index];
    }
    return nullptr;
}

const ResidentProgram *MakeResident(VertexProgramState &state, const CompiledVertexProgram &program)
{
    uint32_t start = 0;
    if (state.residentCount > 0) {
        const ResidentProgram &last = state.resident[state.residentCount - 1];
        start = last.start + last.slots;
    }
    if (state.residentCount == RESIDENT_PROGRAMS || start + program.slotCount > shader::PROGRAM_SLOTS) {
        state.residentCount = 0;
        start = 0;
    }
    ResidentProgram &entry = state.resident[state.residentCount++];
    entry = ResidentProgram{program.serial, start, program.slotCount};
    return &entry;
}

void WriteMicrocode(const CompiledVertexProgram &program, uint32_t start, gpu::PushBuffer &push)
{
    push.SetProgramLoadAddress(start);
    for (uint32_t done = 0; done < program.slotCount; done += gpu::PROGRAM_WORDS_PER_METHOD)
        push.LoadProgram(&program.instructions[done], std::min(program.slotCount - done, gpu::PROGRAM_WORDS_PER_METHOD));
}

// The constant registers, three words of bits: those a program's constants change.
struct ConstantMask {
    uint32_t words[(PROGRAM_CONSTANT_REGISTERS + 31) / 32] = {};

    void Set(int number)
    {
        words[number / 32] |= 1u << (number % 32);
    }

    [[nodiscard]] bool Test(int number) const
    {
        return (words[number / 32] & (1u << (number % 32))) != 0;
    }
};

// Register number holds value now: true (and the GPU's copy taken as written) when that differs from what the GPU holds.
bool ConstantChanged(VertexProgramState &state, int number, const float value[4])
{
    auto slot = static_cast<size_t>(number);
    if (state.uploadedKnown.test(slot) && SameWords(state.uploaded[number], *reinterpret_cast<const float(*)[4]>(value)))
        return false;
    std::memcpy(state.uploaded[number], value, sizeof(state.uploaded[number]));
    state.uploadedKnown.set(slot);
    return true;
}

// The registers the program reads, with their values now, sent where the GPU does not hold them already: each run of
// changed registers in one load.
void WriteConstants(Context &context, const CompiledVertexProgram &program, gpu::PushBuffer &push)
{
    VertexProgramState &state = context.vertexProgram;
    ConstantMask changed;
    if (program.readsEnvironment) {
        UpdateTrackedMatrices(context);
        for (int number = 0; number < PROGRAM_CONSTANT_REGISTERS; number++) {
            if (ConstantChanged(state, number, state.environment[number]))
                changed.Set(number);
        }
    } else {
        const VertexProgramObject &object = BoundVertexProgram(state);
        MatrixMemo memo;
        for (uint32_t index = 0; index < program.parameters.count; index++) {
            const shader::ProgramParameter &parameter = program.parameters.entries[index];
            float value[4];
            ParameterValue(context, object, parameter, memo, value);
            if (ConstantChanged(state, parameter.registerNumber, value))
                changed.Set(parameter.registerNumber);
        }
    }
    int registerNumber = 0;
    while (registerNumber < PROGRAM_CONSTANT_REGISTERS) {
        if (!changed.Test(registerNumber)) {
            registerNumber++;
            continue;
        }
        int first = registerNumber;
        while (registerNumber < PROGRAM_CONSTANT_REGISTERS && changed.Test(registerNumber))
            registerNumber++;
        auto count = static_cast<uint32_t>(registerNumber - first);
        push.SetConstantLoadAddress(CONSTANT_SLOT_OF_C0 + static_cast<uint32_t>(first));
        for (uint32_t done = 0; done < count; done += gpu::PROGRAM_WORDS_PER_METHOD)
            push.LoadConstants(state.uploaded[first + static_cast<int>(done)], std::min(count - done, gpu::PROGRAM_WORDS_PER_METHOD));
    }
}

}  // namespace

bool VertexProgramActive(const Context &context)
{
    return ActiveProgram(context) != nullptr;
}

bool CheckVertexProgramForDraw(Context &context)
{
    if (!context.vertexProgram.enabled || ActiveProgram(context) != nullptr)
        return true;
    RecordError(context, GL_INVALID_OPERATION);
    return false;
}

AttributeMask UnusedAttributes(const Context &context)
{
    return VertexProgramActive(context) ? 0 : PROGRAM_ONLY_ATTRIBUTES;
}

size_t VertexProgramWords(const Context &context)
{
    const CompiledVertexProgram *program = ActiveProgram(context);
    if (program == nullptr)
        return 0;
    // The clip planes may change the program to another variant once the draw's stages are chosen.
    bool clipping = context.state.fixedFunction.derived.clipPlaneStages != 0
                    || std::any_of(std::begin(context.state.fixedFunction.clipPlanes.enabled), std::end(context.state.fixedFunction.clipPlanes.enabled),
                                   [](bool enabled) { return enabled; });
    bool resident = !clipping && !context.IsDirty(Dirty::PROGRAM_RESIDENCY) && FindResidentProgram(context.vertexProgram, program->serial) != nullptr;
    return MODE_WORDS + CONSTANT_WORDS + (resident ? 0 : MICROCODE_WORDS);
}

void UpdateTrackedMatrices(Context &context)
{
    VertexProgramState &state = context.vertexProgram;
    for (int index = 0; index < TRACKED_MATRICES; index++) {
        mat4 matrix;
        if (!TrackedMatrixOf(context, state.tracked[index], matrix))
            continue;
        for (int row = 0; row < 4; row++)
            RowOf(matrix, row, state.environment[index * 4 + row]);
    }
}

void VertexProgramModeChanged(Context &context)
{
    VertexProgramState &state = context.vertexProgram;
    context.state.arrays.genericArraysInUse = state.enabled;
    context.MarkDirty(Dirty::VERTEX_PROGRAM);
    context.MarkDirty(Dirty::PROGRAM_CONSTANTS);
    bool active = VertexProgramActive(context);
    if (active == state.active)
        return;
    state.active = active;
    // The colour sum and the combiner set-ups differ between the modes.
    context.MarkDirty(Dirty::COMBINER_MODE);
    // Into a program, WriteVertexProgram sends its transform mode, viewport and lighting switches (VERTEX_PROGRAM).
    if (active)
        return;
    // Back to the fixed function: its own transform mode, its identity viewport (the matrices hold the viewport) and
    // lighting switches. The matrices and lights stay on the GPU while a program runs (the program's constants load
    // from c0 on), so they go again only when they changed meanwhile.
    context.MarkDirty(Dirty::VIEWPORT);
    context.MarkDirty(Dirty::FIXED_FUNCTION_MODE);
    if (state.transformChangedUnderProgram) {
        context.MarkDirty(Dirty::TRANSFORM);
        state.transformChangedUnderProgram = false;
    }
}

void WriteVertexProgram(Context &context, gpu::PushBuffer &push)
{
    VertexProgramState &state = context.vertexProgram;
    if (context.IsDirty(Dirty::PROGRAM_RESIDENCY)) {
        state.residentCount = 0;
        state.uploadedKnown.reset();
    }
    const CompiledVertexProgram *program = ActiveProgram(context);
    if (program == nullptr)
        return;
    const ResidentProgram *resident = FindResidentProgram(state, program->serial);
    bool loaded = resident == nullptr;
    if (loaded) {
        resident = MakeResident(state, *program);
        WriteMicrocode(*program, resident->start, push);
    }
    if (!loaded && (context.dirty & CONSTANT_GROUPS) == 0)
        return;
    if (!loaded && (context.dirty & MODE_GROUPS) == 0) {
        WriteConstants(context, *program, push);
        return;
    }
    push.SetProgramStartAddress(resident->start)
        .SetTransformMode(gpu::TransformMode::PROGRAM, gpu::TransformRange::PRIVATE)
        .SetProgramConstantWriteEnabled(false);
    // The viewport transform the assembler appends reads its scale from c-38 and its offset from c-37 (the
    // fixed-function pipeline has the viewport in its matrix instead).
    mat4 viewport;
    ViewportMatrix(context, viewport);
    push.SetViewportScale(viewport[0][0], viewport[1][1], viewport[2][2], 0.0f).SetViewportOffset(viewport[3][0], viewport[3][1], viewport[3][2], 0.0f);
    // The program's colours pass as it writes them: no lighting, the secondary colour kept apart (the final combiner
    // adds it with GL_COLOR_SUM), and the back colours for back faces with GL_VERTEX_PROGRAM_TWO_SIDE_ARB.
    push.SetLightingEnabled(false)
        .SetSpecularEnabled(true)
        .Method(NV097_SET_LIGHT_CONTROL, NV097_SET_LIGHT_CONTROL_V_SEPARATE_SPECULAR)
        .SetTwoSidedLightingEnabled(state.twoSide);
    WriteConstants(context, *program, push);
}

}  // namespace xodk::graphics::gl
