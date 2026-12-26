// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Shaders for the NV2A without writing its methods by hand: vertex programs assembled at run time from text, and the
// pixel pipeline (texture shader stages and register combiners) built in code or from text. The C API is
// <xodk/graphics/shader.h>; the text formats and their limits are in docs/shaders.md.
//
// A vertex program:
//
//     shader::VertexProgram program;
//     if (program.Assemble(text) != shader::AssembleResult::SUCCESS)
//         printf("%s\n", program.GetDiagnostic().message);   // "line 4, column 9: ..."
//     program.Load();                                          // into the GPU's program memory, slot 0 on
//     program.Bind();                                          // runs it for the draws that follow
//     program.SetConstantMatrix("modelViewProjection", matrix);
//
// A pixel setup:
//
//     shader::PixelSetup pixels;
//     pixels.Assemble("ps.1.1\n tex t0\n mul r0, t0, v0\n");
//     pixels.Bind();
//
// Bind, Load and the constant functions write the push buffer in one block each, in order with the title's other
// methods; they say the 3D engine's state changed (gpu::InvalidateState), so SDL's renderer or OpenGL ES sends its own
// state again before it next draws.

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <xodk/graphics/gpu/push_buffer.hpp>
#include <string_view>

namespace xodk::graphics::shader {

// --- Results

enum class AssembleResult : uint8_t {
    SUCCESS,
    NO_VERSION,             // the text does not start with a version line (!!VP1.0, !!VP1.1, vs.1.1, ps.1.1, ...)
    SYNTAX_ERROR,           // something other than what the grammar allows there
    UNKNOWN_INSTRUCTION,
    INVALID_REGISTER,       // no such register, or one the instruction cannot read or write there
    INVALID_SWIZZLE,        // a swizzle, write mask or channel the instruction cannot take
    TOO_MANY_CONSTANTS,     // one instruction (or one hardware slot) reads two different constants
    TOO_MANY_ATTRIBUTES,    // one instruction reads two different vertex attributes
    PAIRING_IMPOSSIBLE,     // a '+' instruction that cannot share a slot with the one before it
    TOO_MANY_INSTRUCTIONS,  // more than 136 slots, 8 combiner stages or 4 texture stages
    NO_FREE_TEMPORARY,      // a macro needs a temporary register and the program uses all twelve
    POSITION_NOT_WRITTEN,   // a program written in clip space never writes oPos
    UNSUPPORTED,            // something the NV2A or this assembler does not do (the message names it)
    TOO_MANY_NAMES,         // more named or defined constants than a program keeps
    INVALID_SETUP,          // a pixel setup built in code that the hardware cannot run (the message says why)
};

[[nodiscard]] const char *DescribeAssembleResult(AssembleResult result);

// Why assembling failed, and where: message is "line L, column C: what is wrong" (or the reason alone when it is not
// about one place in the text).
struct Diagnostic {
    AssembleResult result = AssembleResult::SUCCESS;
    uint32_t line = 0;
    uint32_t column = 0;
    char message[192] = {};
};

// --- Vertex programs

// The NV2A's transform engine: 136 instruction slots (each one MAC and one ILU operation), 192 constant vectors (c-96
// to c95; c0 is slot 96), 12 temporary registers (r12 reads oPos), 16 attributes.
inline constexpr uint32_t PROGRAM_SLOTS = 136;
inline constexpr int FIRST_CONSTANT_REGISTER = -96;
inline constexpr int LAST_CONSTANT_REGISTER = 95;
inline constexpr uint32_t TEMPORARY_REGISTERS = 12;

// The viewport transform's constants, which gpu::SetViewport writes: scale in c-38 and offset in c-37 (slots 58, 59).
inline constexpr int VIEWPORT_SCALE_REGISTER = -38;
inline constexpr int VIEWPORT_OFFSET_REGISTER = -37;

// How many names and def/#const values one program keeps.
inline constexpr uint32_t MAX_NAMED_CONSTANTS = 32;
inline constexpr uint32_t MAX_DEFINED_CONSTANTS = 32;
inline constexpr uint32_t MAX_CONSTANT_NAME = 32;

struct VertexProgramOptions {
    // Appends the viewport transform after the program: oPos.xyz divided by w, scaled by c-38 and offset by c-37 (what
    // gpu::SetViewport sets), w kept. The program then writes oPos in clip space, as on other hardware, with depth 0
    // (near) to 1 (far) as xodk::math's projections give it. Off for a program that writes screen positions itself.
    bool viewportTransform = true;
    // Puts an ILU instruction (rcp, rcc, rsq, expp, logp, lit) and the MAC instruction next to it into one slot where
    // the hardware allows it. Instructions marked '+' are paired whatever this says.
    bool pairInstructions = true;
    // Texture stages (bit n: stage n) whose coordinates get distances to clip planes, for the NV2A's CLIP_PLANE texture
    // stages, which clip a program's draws only through the coordinates it gives them: stage 3 first, s, t, r and q in
    // turn, coordinate k of them is oPos in clip space (as the program wrote it, before the viewport transform) dot
    // c[clipPlaneRegister + k]. Needs the viewport transform. An ARB text's planes are parameters of their own after its
    // others (StateItem::CLIP_SPACE_PLANE), so clipPlaneRegister is not read for it.
    uint8_t clipDistanceStages = 0;
    int16_t clipPlaneRegister = 0;
};

// A name for count constant vectors from registerNumber on (# constant NAME cN COUNT, or cgc's #var lines).
struct NamedConstant {
    char name[MAX_CONSTANT_NAME];
    int16_t registerNumber;
    uint16_t count;
};

// A value the program defines for a constant (def cN, ... or cgc's #const c[N] = ...), loaded by Bind.
struct DefinedConstant {
    int16_t registerNumber;
    float value[4];
};

// What a program's text says about its constants.
struct ConstantSymbols {
    std::array<NamedConstant, MAX_NAMED_CONSTANTS> names{};
    uint32_t nameCount = 0;
    std::array<DefinedConstant, MAX_DEFINED_CONSTANTS> defined{};
    uint32_t definedCount = 0;
};

// The attribute (v0 to v15) each of OpenGL's generic vertex attributes 0 to 15 is (vertex.attrib[n], v[n]): the
// NV2A's numbers up to 7, then the texture coordinates from v9 on, and attribute 15 in v8, the one left.
inline constexpr uint8_t GENERIC_ATTRIBUTE_REGISTERS[16] = {0, 1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14, 15, 8};

// --- ARB_vertex_program's parameters

// An ARB_vertex_program text's parameters (its PARAM bindings, the numbers it writes and the OpenGL state it reads)
// take one constant register each, from c0 on in the order the text names them. Bind loads the numbers; the OpenGL
// engine fills the others (a title that assembles ARB text itself sets them with SetConstants).
inline constexpr uint32_t MAX_PROGRAM_PARAMETERS = 96;

enum class ParameterSource : uint8_t {
    LITERAL,      // a number in the text (value)
    ENVIRONMENT,  // program.env[index]
    LOCAL,        // program.local[index]
    STATE,        // state.* (state)
};

// The OpenGL state a parameter reads (the ARB_vertex_program specification's table 2.17ff), with the numbers in
// StateBinding.
enum class StateItem : uint8_t {
    MATERIAL,                 // state.material[.back].property
    LIGHT,                    // state.light[index].property (POSITION, ATTENUATION, SPOT_DIRECTION, HALF too)
    LIGHT_MODEL_AMBIENT,      // state.lightmodel.ambient
    LIGHT_MODEL_SCENE_COLOR,  // state.lightmodel[.back].scenecolor
    LIGHT_PRODUCT,            // state.lightprod[index][.back].property
    TEXTURE_GENERATION,       // state.texgen[index].eye|object.s|t|r|q: property EYE_PLANE or OBJECT_PLANE, row 0-3
    FOG_COLOR,                // state.fog.color
    FOG_PARAMETERS,           // state.fog.params: (density, start, end, 1 / (end - start))
    CLIP_PLANE,               // state.clip[index].plane
    POINT_SIZE,               // state.point.size: (size, minimum, maximum, fade threshold)
    POINT_ATTENUATION,        // state.point.attenuation
    MATRIX_ROW,               // state.matrix.matrix[index][.modifier].row[row]
    POSITION_ROW,             // the fixed-function pipeline's position transform (viewport included), row: for
                              // OPTION ARB_position_invariant
    CLIP_SPACE_PLANE,         // not in the text: the index-th clip plane enabled (in plane order; past the last, one
                              // every point is inside), in clip space, for VertexProgramOptions::clipDistanceStages
};

enum class StateProperty : uint8_t {
    NONE,
    AMBIENT,
    DIFFUSE,
    SPECULAR,
    EMISSION,
    SHININESS,
    POSITION,
    ATTENUATION,
    SPOT_DIRECTION,
    HALF,
    EYE_PLANE,
    OBJECT_PLANE,
};

enum class StateMatrix : uint8_t {
    MODEL_VIEW,
    PROJECTION,
    MODEL_VIEW_PROJECTION,
    TEXTURE,
    PROGRAM,  // state.matrix.program[index]: GL_MATRIX0_ARB + index
};

enum class MatrixModifier : uint8_t {
    NONE,
    INVERSE,
    TRANSPOSE,
    INVERSE_TRANSPOSE,
};

struct StateBinding {
    StateItem item = StateItem::MATERIAL;
    uint8_t index = 0;  // light, texture unit, clip plane or matrix number
    bool back = false;  // the back face's material, scene colour or light product
    StateProperty property = StateProperty::NONE;
    StateMatrix matrix = StateMatrix::MODEL_VIEW;
    MatrixModifier modifier = MatrixModifier::NONE;
    uint8_t row = 0;  // a matrix row, or the texture coordinate (0 s to 3 q)
};

struct ProgramParameter {
    ParameterSource source = ParameterSource::LITERAL;
    int16_t registerNumber = 0;
    uint16_t index = 0;  // ENVIRONMENT, LOCAL
    StateBinding state;
    float value[4] = {};  // LITERAL
};

struct ProgramParameters {
    std::array<ProgramParameter, MAX_PROGRAM_PARAMETERS> entries{};
    uint32_t count = 0;
};

// What a program uses, as glGetProgramivARB reports it: instructions as the text counts them (the slots are
// GetSlotCount), temporaries the text declares and the NV2A registers they take, attributes, address registers.
struct ProgramInformation {
    uint16_t instructions = 0;
    uint16_t temporaries = 0;
    uint16_t nativeTemporaries = 0;
    uint16_t attributes = 0;
    uint16_t addressRegisters = 0;
    uint16_t attributesRead = 0;  // one bit per attribute register (v0 to v15)
    uint16_t outputsWritten = 0;  // one bit per NV2A output number (oPos 0, oD0 3, oD1 4, oFog 5, oPts 6, oB0 7, oB1 8, oT0-3 9-12)
    uint8_t constantsRead = 0;    // distinct constant registers read (0 to 192)
    bool positionInvariant = false;  // OPTION ARB_position_invariant: oPos as the fixed-function pipeline computes it
};

class VertexProgram {
public:
    // Assembles text: ARB_vertex_program (!!ARBvp1.0), NV_vertex_program (!!VP1.0, !!VP1.1) or Direct3D's vs.1.1
    // instruction set (vs.1.0, vs.1.1). On failure the program is empty and GetDiagnostic says what is wrong and where.
    [[nodiscard]] AssembleResult Assemble(std::string_view text, const VertexProgramOptions &options = {});

    [[nodiscard]] const Diagnostic &GetDiagnostic() const;

    // The microcode: GetSlotCount instructions of four words each, the last one marked final.
    [[nodiscard]] const gpu::ProgramInstruction *GetInstructions() const;
    [[nodiscard]] uint32_t GetSlotCount() const;
    [[nodiscard]] const ConstantSymbols &GetSymbols() const;
    // ARB text's parameters (none for the other syntaxes), and what the program uses.
    [[nodiscard]] const ProgramParameters &GetParameters() const;
    [[nodiscard]] const ProgramInformation &GetInformation() const;

    // The first register of the constant named name, if the text names it.
    [[nodiscard]] std::optional<int> FindConstant(std::string_view name) const;

    // Loads the microcode into the GPU's program memory from slot address on; false (nothing sent) when the program is
    // empty or does not fit there. Several programs can be loaded side by side and bound in turn.
    [[nodiscard]] bool Load(uint32_t address = 0);

    // Runs the program from where Load put it for the draws that follow, and loads the constants its text defines
    // (def, #const, and an ARB text's numbers).
    void Bind() const;

    // Sets count vectors (4 floats each) of the constant named name, or the 4 x 4 matrix of 16 floats in xodk::math's
    // order (columns) as four rows, for programs that take a matrix with dp4 or m4x4. False when the text does not name
    // the constant or count is more than it has.
    [[nodiscard]] bool SetConstant(std::string_view name, const float *vectors, uint32_t count = 1) const;
    [[nodiscard]] bool SetConstantMatrix(std::string_view name, const float matrix[16]) const;

private:
    std::array<gpu::ProgramInstruction, PROGRAM_SLOTS> instructions{};
    uint32_t slotCount = 0;
    uint32_t loadAddress = 0;
    ConstantSymbols symbols;
    ProgramParameters parameters;
    ProgramInformation information;
    Diagnostic diagnostic;
};

// Sets count constant vectors (4 floats each) from register (c-96 to c95) on, or a 4 x 4 matrix (16 floats in
// xodk::math's order, columns) as four rows from register on.
void SetConstants(int registerNumber, const float *vectors, uint32_t count);
void SetConstantMatrix(int registerNumber, const float matrix[16]);

// The fixed-function vertex pipeline again (the transform and lighting state of gpu::PushBuffer's methods).
void UseFixedFunction();

// --- Register combiners

// What a combiner reads or writes. Reading: all; writing (general combiners): DIFFUSE, SPECULAR, the textures and the
// spares (ZERO discards). SPARE_0_PLUS_SPECULAR and E_TIMES_F only exist in the final combiner.
enum class CombinerRegister : uint8_t {
    ZERO = 0x0,
    CONSTANT_0 = 0x1,  // the stage's first constant
    CONSTANT_1 = 0x2,  // the stage's second constant
    FOG = 0x3,
    DIFFUSE = 0x4,     // the interpolated oD0
    SPECULAR = 0x5,    // the interpolated oD1
    TEXTURE_0 = 0x8,
    TEXTURE_1 = 0x9,
    TEXTURE_2 = 0xA,
    TEXTURE_3 = 0xB,
    SPARE_0 = 0xC,     // r0: the result the final combiner takes by default
    SPARE_1 = 0xD,     // r1
    SPARE_0_PLUS_SPECULAR = 0xE,
    E_TIMES_F = 0xF,
};

// How an input is mapped before it is used (x is the register's value). The final combiner takes only the first two.
enum class InputMapping : uint8_t {
    UNSIGNED_IDENTITY,  // max(0, x)
    UNSIGNED_INVERT,    // 1 - max(0, x)
    EXPAND_NORMAL,      // 2 max(0, x) - 1
    EXPAND_NEGATE,      // 1 - 2 max(0, x)
    HALF_BIAS_NORMAL,   // max(0, x) - 1/2
    HALF_BIAS_NEGATE,   // 1/2 - max(0, x)
    SIGNED_IDENTITY,    // x
    SIGNED_NEGATE,      // -x
};

struct CombinerInput {
    CombinerRegister source = CombinerRegister::ZERO;
    bool alpha = false;  // the register's alpha (replicated) instead of its RGB (or, in an alpha portion, its blue)
    InputMapping mapping = InputMapping::UNSIGNED_IDENTITY;
};

// The constant 1 and -1 as combiner inputs.
inline constexpr CombinerInput ONE = {CombinerRegister::ZERO, false, InputMapping::UNSIGNED_INVERT};
inline constexpr CombinerInput MINUS_ONE = {CombinerRegister::ZERO, false, InputMapping::EXPAND_NORMAL};

// What a stage does to its three results before writing them.
enum class OutputScale : uint8_t {
    NONE = 0,
    MINUS_HALF = 1,
    TIMES_TWO = 2,
    MINUS_HALF_TIMES_TWO = 3,
    TIMES_FOUR = 4,
    HALF = 6,
};

// One half (RGB or alpha) of a general combiner stage: AB = A * B (or the dot product A . B, RGB only), CD = C * D (or
// C . D), and the sum AB + CD (or, with mux, CD when spare 0's alpha is at least 1/2, else AB), each written to a
// register (ZERO: not written), scaled, and clamped to -1 to 1.
struct CombinerPortion {
    CombinerInput a, b, c, d;
    CombinerRegister abOutput = CombinerRegister::ZERO;
    CombinerRegister cdOutput = CombinerRegister::ZERO;
    CombinerRegister sumOutput = CombinerRegister::ZERO;
    bool abDotProduct = false;  // RGB only
    bool cdDotProduct = false;  // RGB only
    bool mux = false;
    OutputScale scale = OutputScale::NONE;
    bool abBlueToAlpha = false;  // RGB only: AB's blue also written to the alpha of abOutput
    bool cdBlueToAlpha = false;  // RGB only
};

// The stage's two constants are A8R8G8B8 colours (0xAARRGGBB).
struct CombinerStage {
    CombinerPortion rgb;
    CombinerPortion alpha;
    uint32_t constant0 = 0;
    uint32_t constant1 = 0;
};

// The final combiner: RGB = A * B + (1 - A) * C + D, alpha = G; E * F is available as E_TIMES_F, and spare 0 + specular
// as SPARE_0_PLUS_SPECULAR (each term complemented, and the sum clamped to 0 to 1, on request).
struct FinalCombiner {
    CombinerInput a, b, c, d, e, f, g;
    bool clampSum = false;
    bool complementSpecular = false;
    bool complementSpare0 = false;
    uint32_t constant0 = 0;
    uint32_t constant1 = 0;
};

inline constexpr uint32_t COMBINER_STAGES = 8;

// --- Texture shader stages

// What a texture stage computes. Stage 0 takes the first six; stages 1-3 also the bump, dependent and dot-product
// modes; DOT_ST, DOT_ZW and BRDF need stage 2 or 3; DOT_REFLECT_DIFFUSE stage 2; DOT_REFLECT_SPECULAR(_CONSTANT) and
// DOT_STR_3D / DOT_STR_CUBE stage 3. A stage the hardware cannot run in its place is written as NONE.
enum class TextureStageMode : uint8_t {
    NONE = 0x00,                       // the stage returns 0
    PROJECT_2D = 0x01,                 // a 2D texture at (s/q, t/q)
    PROJECT_3D = 0x02,
    CUBE_MAP = 0x03,
    PASS_THROUGH = 0x04,               // the texture coordinates themselves, clamped to 0 to 1
    CLIP_PLANE = 0x05,                 // kills the pixel by the signs of its coordinates (texkill)
    BUMP_ENVIRONMENT_MAP = 0x06,       // offsets (s, t) by the bump matrix times the input stage's (blue, green)
    BUMP_ENVIRONMENT_MAP_LUMINANCE = 0x07,
    BRDF = 0x08,
    DOT_ST = 0x09,                     // 2D texture at (previous stage's dot, this stage's dot)
    DOT_ZW = 0x0A,
    DOT_REFLECT_DIFFUSE = 0x0B,
    DOT_REFLECT_SPECULAR = 0x0C,       // cube map at the eye vector reflected about the dot products' normal
    DOT_STR_3D = 0x0D,                 // 3D texture at the three stages' dot products
    DOT_STR_CUBE = 0x0E,               // cube map at the three stages' dot products
    DEPENDENT_AR = 0x0F,               // 2D texture at the input stage's (alpha, red)
    DEPENDENT_GB = 0x10,               // 2D texture at the input stage's (green, blue)
    DOT_PRODUCT = 0x11,                // the dot product of the coordinates and the input stage's colour, for later stages
    DOT_REFLECT_SPECULAR_CONSTANT = 0x12,
};

// How a dot-product stage reads its input stage's colour.
enum class DotMapping : uint8_t {
    ZERO_TO_ONE = 0,
    MINUS_ONE_TO_ONE_D3D = 1,
    MINUS_ONE_TO_ONE_GL = 2,
    MINUS_ONE_TO_ONE = 3,
    HILO_ONE = 4,
    HILO_HEMISPHERE_D3D = 5,
    HILO_HEMISPHERE_GL = 6,
    HILO_HEMISPHERE = 7,
};

struct TextureStage {
    TextureStageMode mode = TextureStageMode::NONE;
    // The earlier stage a bump, dependent or dot-product mode reads (stage 1 always reads stage 0).
    uint8_t inputStage = 0;
    DotMapping dotMapping = DotMapping::ZERO_TO_ONE;
    // CLIP_PLANE: bit n set kills the pixel when coordinate n (s, t, r, q) is at least 0; clear, when it is below 0.
    uint8_t killWhenNotNegative = 0;
    // The bump matrix: s' = s + m00 du + m10 dv, t' = t + m01 du + m11 dv, as {m00, m01, m10, m11}; and the luminance
    // scale and offset (BUMP_ENVIRONMENT_MAP_LUMINANCE: colour times scale * input blue + offset).
    float bumpMatrix[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    float bumpScale = 1.0f;
    float bumpOffset = 0.0f;
};

inline constexpr uint32_t TEXTURE_SHADER_STAGES = 4;

// --- Pixel setups

// What a texture instruction in ps.1.x text samples (the text does not say): AUTOMATIC is a 2D texture for tex and a
// cube map for texm3x3tex and texm3x3vspec.
enum class TextureKind : uint8_t {
    AUTOMATIC,
    TWO_D,
    THREE_D,
    CUBE_MAP,
};

struct PixelSetupOptions {
    std::array<TextureKind, TEXTURE_SHADER_STAGES> textures{};
};

// The NV2A's pixel pipeline in one structure: four texture shader stages, up to eight general combiner stages and the
// final combiner. Fill it in code, or from ps.1.x text with Assemble; Bind sends it.
class PixelSetup {
public:
    std::array<TextureStage, TEXTURE_SHADER_STAGES> textureStages{};
    std::array<CombinerStage, COMBINER_STAGES> stages{};
    uint32_t stageCount = 1;
    FinalCombiner finalCombiner;
    // Each stage has its own two constants (stages[n].constant0/1); false: every stage uses stage 0's.
    bool constantsPerStage = true;

    // Replaces the setup with the one ps.1.0 - ps.1.3 text describes (docs/shaders.md lists the subset). On failure
    // the setup is left as it was and GetDiagnostic says what is wrong and where.
    [[nodiscard]] AssembleResult Assemble(std::string_view text, const PixelSetupOptions &options = {});

    [[nodiscard]] const Diagnostic &GetDiagnostic() const;

    // Sets constant cN (0 to 7) of text assembled with Assemble to an RGBA colour of 0 to 1 in every stage that reads
    // it; false for a register outside c0-c7.
    [[nodiscard]] bool SetConstant(int registerNumber, const float rgba[4]);

    // Whether the hardware can run the setup as it is (texture stage modes in their places, mappings the final combiner
    // takes, dot products in RGB only, 1 to 8 stages); GetDiagnostic says why not.
    [[nodiscard]] AssembleResult Validate();

    // Sends the whole setup in one push buffer block.
    void Bind() const;

    // The words Bind writes at most.
    static constexpr uint32_t BIND_WORDS = 160;

    // Writes the setup's methods with push (at most BIND_WORDS words), for a title that builds its own blocks.
    void Write(gpu::PushBuffer &push) const;

    // The words WriteConstants writes.
    static constexpr uint32_t CONSTANT_WORDS = 2 * (1 + COMBINER_STAGES) + 3;

    // Writes only the stages' and the final combiner's constants, for a setup the GPU holds otherwise as it is.
    void WriteConstants(gpu::PushBuffer &push) const;

private:
    // For each stage, which ps.1.x constant register its constant 0 and 1 hold: 0 none, n register c(n - 1).
    std::array<std::array<uint8_t, 2>, COMBINER_STAGES> constantRegisters{};
    Diagnostic diagnostic;
};

}  // namespace xodk::graphics::shader
