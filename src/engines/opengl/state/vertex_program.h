// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The vertex program state of OpenGL: ARB_vertex_program and
// NV_vertex_program(1.1) program objects (one namespace for both), their microcode from the shader assembler
// (xodk::graphics::shader) shared through a cache keyed by the program text, the environment parameters (which are
// NV_vertex_program's program parameters), NV_vertex_program's tracked matrices, the errors of the last load, and what
// the GPU holds. The generic attributes, their arrays and the program matrices are in state.h's groups; the emission is
// in emit/emit_vertex_program.cpp, the entry points in api/vertex_programs.cpp and api/vertex_program_attributes.cpp.

#pragma once

#include <GL/gl.h>
#include <GL/glext.h>
#include <array>
#include <bitset>
#include <cstdint>
#include <memory>
#include <xodk/graphics/shader.hpp>
#include <string>
#include <string_view>
#include <unordered_map>

namespace xodk::graphics::gl {

// --- Limits (glGetProgramivARB, glGetIntegerv)

inline constexpr int GENERIC_ATTRIBUTES = 16;
inline constexpr int PROGRAM_ENVIRONMENT_PARAMETERS = 96;
inline constexpr int PROGRAM_LOCAL_PARAMETERS = 96;
inline constexpr int PROGRAM_MATRICES = 8;
inline constexpr int PROGRAM_MATRIX_STACK_DEPTH = 4;
// NV_vertex_program tracks a matrix into four parameters from a multiple of four on.
inline constexpr int TRACKED_MATRICES = PROGRAM_ENVIRONMENT_PARAMETERS / 4;
inline constexpr int MAX_PROGRAM_INSTRUCTIONS = 128;
// The NV2A's slots less the two of the viewport transform the assembler appends.
inline constexpr int MAX_PROGRAM_NATIVE_INSTRUCTIONS = static_cast<int>(shader::PROGRAM_SLOTS) - 2;
inline constexpr int MAX_PROGRAM_TEMPORARIES = static_cast<int>(shader::TEMPORARY_REGISTERS);
inline constexpr int MAX_PROGRAM_PARAMETERS = static_cast<int>(shader::MAX_PROGRAM_PARAMETERS);
inline constexpr int MAX_PROGRAM_ATTRIBUTES = GENERIC_ATTRIBUTES;
inline constexpr int MAX_PROGRAM_ADDRESS_REGISTERS = 1;
// The constant registers c0-c95 programs read (the NV2A's slots 96-191; the fixed-function pipeline keeps its own
// state below them).
inline constexpr int PROGRAM_CONSTANT_REGISTERS = 96;

// --- Programs

// A program's microcode and what it reads, compiled once per text and shared by the program objects that load it.
struct CompiledVertexProgram {
    // Unique among every program compiled, so the emitter can tell which program the GPU holds.
    uint64_t serial = 0;
    std::array<gpu::ProgramInstruction, shader::PROGRAM_SLOTS> instructions{};
    uint32_t slotCount = 0;
    // For the profiler's PIPELINE_PROGRAM record: 0 ARB, 1 NV (or Direct3D/microcode), 2 the clip-plane variant.
    uint8_t kind = 0;
    // The recording epoch whose PIPELINE_PROGRAM record was written, so a program is recorded once per recording.
    mutable uint32_t profileEpoch = 0;
    // ARB text's parameters (state, env, local, numbers), each in its constant register.
    shader::ProgramParameters parameters;
    shader::ProgramInformation information;
    // NV text and microcode read c0-c95 as the program parameters (program.env) themselves.
    bool readsEnvironment = false;
    // An ARB program compiled again with distances to the clip planes for the stages they take (index: the stages'
    // bits), made at the first draw that needs it (ClipPlaneVariant); unusable marks those that did not assemble.
    mutable std::array<std::shared_ptr<const CompiledVertexProgram>, 16> clipPlaneVariants;
    mutable uint16_t unusableClipPlaneVariants = 0;
};

struct VertexProgramObject {
    // GL_VERTEX_PROGRAM_ARB once bound or loaded, 0 before.
    GLenum target = 0;
    std::string text;
    // Null while the object has no program that loaded.
    std::shared_ptr<const CompiledVertexProgram> compiled;
    GLfloat local[PROGRAM_LOCAL_PARAMETERS][4] = {};
};

// One glTrackMatrixNV entry: the matrix (GL_NONE: none) and its transform; unit is the texture unit of GL_TEXTURE.
struct TrackedMatrix {
    GLenum matrix = GL_NONE;
    GLenum transform = GL_IDENTITY_NV;
    int unit = 0;
};

// A program in the GPU's program memory: its serial (CompiledVertexProgram::serial), its first slot and its slots.
struct ResidentProgram {
    uint64_t serial = 0;
    uint32_t start = 0;
    uint32_t slots = 0;
};

inline constexpr uint32_t RESIDENT_PROGRAMS = 16;

struct VertexProgramState {
    bool enabled = false;    // GL_VERTEX_PROGRAM_ARB (GL_VERTEX_PROGRAM_NV)
    bool twoSide = false;    // GL_VERTEX_PROGRAM_TWO_SIDE_ARB: back faces take result.color.back
    bool pointSize = false;  // GL_VERTEX_PROGRAM_POINT_SIZE_ARB (recorded)
    // Whether draws ran the program when the mode last changed (VertexProgramModeChanged).
    bool active = false;
    // The fixed-function transform changed while a program ran: its matrices go again when draws go back to it. They
    // stay on the GPU meanwhile (the program's constants load from c0 on, above them).
    bool transformChangedUnderProgram = false;
    GLuint bound = 0;
    // The object bound is (null: name 0's), kept with bound so that draws do not look it up.
    VertexProgramObject *boundObject = nullptr;
    // Name 0's object (ARB_vertex_program's default program), and the others: null until first bound.
    VertexProgramObject defaultObject;
    std::unordered_map<GLuint, std::unique_ptr<VertexProgramObject>> objects;
    GLuint nextName = 1;
    GLfloat environment[PROGRAM_ENVIRONMENT_PARAMETERS][4] = {};
    TrackedMatrix tracked[TRACKED_MATRICES];
    // GL_PROGRAM_ERROR_POSITION_ARB (-1: the last load succeeded) and GL_PROGRAM_ERROR_STRING_ARB.
    GLint errorPosition = -1;
    std::string errorString;
    // What the GPU holds: the programs in its program memory, in the order they were loaded (emit/emit_vertex_program.cpp),
    // and the constant registers c0-c95 as last sent (the bits say which are known).
    ResidentProgram resident[RESIDENT_PROGRAMS];
    uint32_t residentCount = 0;
    GLfloat uploaded[PROGRAM_CONSTANT_REGISTERS][4] = {};
    std::bitset<PROGRAM_CONSTANT_REGISTERS> uploadedKnown;
};

// --- What the other folders use (vertex_program.cpp)

// The bound program object (name 0's when 0 is bound).
[[nodiscard]] VertexProgramObject &BoundVertexProgram(VertexProgramState &state);
[[nodiscard]] const VertexProgramObject &BoundVertexProgram(const VertexProgramState &state);

// The program object of name (0: the default one); when it does not exist yet, made if make is true, else null.
[[nodiscard]] VertexProgramObject *FindVertexProgram(VertexProgramState &state, GLuint name, bool make);

// Compiles program text (ARB, NV or vs.1.1) through the cache: the same text gives the same compiled program. Null on
// failure, with diagnostic saying why.
[[nodiscard]] std::shared_ptr<const CompiledVertexProgram> CompileVertexProgram(std::string_view text, shader::Diagnostic &diagnostic);

// A program from microcode (count words, four per slot), reading c0-c95 as the program parameters; null when count is
// not a whole number of slots or more than the NV2A has.
[[nodiscard]] std::shared_ptr<const CompiledVertexProgram> ProgramFromMicrocode(const uint32_t *words, size_t count);

// The bound object's program for draws whose clip planes take stages (bit n: texture stage n): an ARB program with the
// distances to the planes added (the NV2A clips a program's draws only through the coordinates it writes), else the
// program itself (NV text, microcode, position-invariant programs, or one with no room left; noted once).
[[nodiscard]] const CompiledVertexProgram *ClipPlaneVariant(const VertexProgramObject &object, uint8_t stages);

}  // namespace xodk::graphics::gl
