// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The ARB_vertex_program front end's tests (src/graphics/shader/vertex_program_arb.cpp), on the build machine: native
// instructions against their NV_vertex_program twins and hand-encoded words, and every instruction, swizzle, mask,
// relative address, literal and macro run on a model of the NV2A's transform engine (the instruction fields as main.cpp
// decodes them, the operations as the NV_vertex_program specification defines them) against the ARB_vertex_program
// specification's results; the parameters a text binds; the temporaries' allocation; the errors and their places.

#include "arb_vertex_programs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <xodk/graphics/shader.hpp>
#include <string>

using namespace xodk::graphics;
using shader::AssembleResult;

namespace {

TestCounts counts = {0, 0};

void Check(bool passed, const std::string &name, const std::string &why = "")
{
    if (passed) {
        counts.passes++;
        std::printf("shader_host: PASS %s\n", name.c_str());
    } else {
        counts.failures++;
        std::printf("shader_host: FAIL %s: %s\n", name.c_str(), why.c_str());
    }
}

constexpr shader::VertexProgramOptions PLAIN = {false, false};

uint32_t Bits(const gpu::ProgramInstruction &instruction, int word, int shift, int bits)
{
    return (instruction.words[word] >> shift) & ((1u << bits) - 1);
}

// The program "!!ARBvp1.0\n" + body + "MOV result.position, vertex.position;\nEND\n".
std::string ArbText(const std::string &body)
{
    return "!!ARBvp1.0\n" + body + "MOV result.position, vertex.position;\nEND\n";
}

// --- A model of the transform engine

struct Vector {
    float lanes[4];
};

struct Machine {
    Vector temporaries[12] = {};
    Vector constants[192] = {};
    Vector attributes[16] = {};
    Vector outputs[16] = {};
    int address = 0;
};

Vector ReadInput(const Machine &machine, const gpu::ProgramInstruction &instruction, int input)
{
    uint32_t multiplexer = 0;
    uint32_t temporary = 0;
    uint32_t negate = 0;
    uint32_t swizzle = 0;
    switch (input) {
    case 0:
        multiplexer = Bits(instruction, 2, 26, 2);
        temporary = Bits(instruction, 2, 28, 4);
        negate = Bits(instruction, 1, 8, 1);
        swizzle = Bits(instruction, 1, 0, 8);
        break;
    case 1:
        multiplexer = Bits(instruction, 2, 11, 2);
        temporary = Bits(instruction, 2, 13, 4);
        negate = Bits(instruction, 2, 25, 1);
        swizzle = Bits(instruction, 2, 17, 8);
        break;
    default:
        multiplexer = Bits(instruction, 3, 28, 2);
        temporary = (Bits(instruction, 2, 0, 2) << 2) | Bits(instruction, 3, 30, 2);
        negate = Bits(instruction, 2, 10, 1);
        swizzle = Bits(instruction, 2, 2, 8);
        break;
    }
    Vector value = {};
    if (multiplexer == 1) {
        value = temporary == 12 ? machine.outputs[0] : machine.temporaries[temporary];
    } else if (multiplexer == 2) {
        value = machine.attributes[Bits(instruction, 1, 9, 4)];
    } else if (multiplexer == 3) {
        int slot = static_cast<int>(Bits(instruction, 1, 13, 8)) + (Bits(instruction, 3, 1, 1) != 0 ? machine.address : 0);
        value = machine.constants[std::clamp(slot, 0, 191)];
    }
    Vector swizzled;
    for (int lane = 0; lane < 4; lane++) {
        float component = value.lanes[(swizzle >> (6 - 2 * lane)) & 3];
        swizzled.lanes[lane] = negate != 0 ? -component : component;
    }
    return swizzled;
}

Vector Splat(float value)
{
    return Vector{{value, value, value, value}};
}

Vector MacResult(uint32_t operation, const Vector &a, const Vector &b, const Vector &c, Machine &machine)
{
    Vector result = {};
    const float *x = a.lanes;
    const float *y = b.lanes;
    switch (operation) {
    case 1:
        return a;
    case 2:
        for (int lane = 0; lane < 4; lane++)
            result.lanes[lane] = x[lane] * y[lane];
        return result;
    case 3:
        for (int lane = 0; lane < 4; lane++)
            result.lanes[lane] = x[lane] + c.lanes[lane];
        return result;
    case 4:
        for (int lane = 0; lane < 4; lane++)
            result.lanes[lane] = x[lane] * y[lane] + c.lanes[lane];
        return result;
    case 5:
        return Splat(x[0] * y[0] + x[1] * y[1] + x[2] * y[2]);
    case 6:
        return Splat(x[0] * y[0] + x[1] * y[1] + x[2] * y[2] + y[3]);
    case 7:
        return Splat(x[0] * y[0] + x[1] * y[1] + x[2] * y[2] + x[3] * y[3]);
    case 8:
        return Vector{{1.0f, x[1] * y[1], x[2], y[3]}};
    case 9:
    case 10:
        for (int lane = 0; lane < 4; lane++)
            result.lanes[lane] = operation == 9 ? std::min(x[lane], y[lane]) : std::max(x[lane], y[lane]);
        return result;
    case 11:
    case 12:
        for (int lane = 0; lane < 4; lane++)
            result.lanes[lane] = (operation == 11 ? x[lane] < y[lane] : x[lane] >= y[lane]) ? 1.0f : 0.0f;
        return result;
    case 13:
        machine.address = static_cast<int>(std::floor(x[0]));
        return result;
    default:
        return result;
    }
}

Vector IluResult(uint32_t operation, const Vector &c)
{
    float s = c.lanes[0];
    switch (operation) {
    case 2:
        return Splat(1.0f / s);
    case 3: {
        float reciprocal = 1.0f / s;
        float magnitude = std::clamp(std::fabs(reciprocal), 5.42101e-20f, 1.84467e19f);
        return Splat(std::copysign(magnitude, reciprocal));
    }
    case 4:
        return Splat(1.0f / std::sqrt(std::fabs(s)));
    case 5: {
        float floor = std::floor(s);
        return Vector{{std::exp2(floor), s - floor, std::exp2(s), 1.0f}};
    }
    case 6: {
        float magnitude = std::fabs(s);
        float exponent = std::floor(std::log2(magnitude));
        return Vector{{exponent, magnitude / std::exp2(exponent), std::log2(magnitude), 1.0f}};
    }
    case 7: {
        float diffuse = std::max(c.lanes[0], 0.0f);
        float base = std::max(c.lanes[1], 0.0f);
        float power = std::clamp(c.lanes[3], -128.0f, 128.0f);
        float specular = c.lanes[0] > 0.0f ? (base > 0.0f ? std::pow(base, power) : 0.0f) : 0.0f;
        return Vector{{1.0f, diffuse, specular, 1.0f}};
    }
    default:
        return Vector{};
    }
}

void WriteMasked(Vector &target, const Vector &value, uint32_t mask)
{
    for (int lane = 0; lane < 4; lane++) {
        if ((mask & (8u >> lane)) != 0)
            target.lanes[lane] = value.lanes[lane];
    }
}

// Runs the program's slots on machine: each slot reads its inputs, then writes (a pair reads before either writes).
void Run(const shader::VertexProgram &program, Machine &machine)
{
    for (uint32_t slot = 0; slot < program.GetSlotCount(); slot++) {
        const gpu::ProgramInstruction &instruction = program.GetInstructions()[slot];
        Vector a = ReadInput(machine, instruction, 0);
        Vector b = ReadInput(machine, instruction, 1);
        Vector c = ReadInput(machine, instruction, 2);
        uint32_t mac = Bits(instruction, 1, 21, 4);
        uint32_t ilu = Bits(instruction, 1, 25, 3);
        Vector macValue = MacResult(mac, a, b, c, machine);
        Vector iluValue = IluResult(ilu, c);
        uint32_t temporary = Bits(instruction, 3, 20, 4);
        if (Bits(instruction, 3, 24, 4) != 0 && temporary < 12)
            WriteMasked(machine.temporaries[temporary], macValue, Bits(instruction, 3, 24, 4));
        uint32_t iluTemporary = mac != 0 ? 1 : temporary;
        if (Bits(instruction, 3, 16, 4) != 0 && iluTemporary < 12)
            WriteMasked(machine.temporaries[iluTemporary], iluValue, Bits(instruction, 3, 16, 4));
        if (Bits(instruction, 3, 12, 4) != 0 && Bits(instruction, 3, 11, 1) != 0) {
            const Vector &written = Bits(instruction, 3, 2, 1) != 0 ? iluValue : macValue;
            WriteMasked(machine.outputs[Bits(instruction, 3, 3, 8)], written, Bits(instruction, 3, 12, 4));
        }
        if (Bits(instruction, 3, 0, 1) != 0)
            break;
    }
}

// --- Running ARB programs

// The values a test gives program.env, program.local and the state a program binds.
struct Inputs {
    Vector environment[96] = {};
    Vector local[96] = {};
    Vector attributes[16] = {};
    // Every state binding reads this (tests of the binding table look at the table itself).
    Vector state = {};
    // POSITION_ROW rows.
    Vector positionRows[4] = {};
};

// The constant slot of register cN.
constexpr int SLOT_OF_C0 = 96;

void LoadParameters(const shader::VertexProgram &program, const Inputs &inputs, Machine &machine)
{
    const shader::ProgramParameters &parameters = program.GetParameters();
    for (uint32_t index = 0; index < parameters.count; index++) {
        const shader::ProgramParameter &parameter = parameters.entries[index];
        Vector value = {};
        switch (parameter.source) {
        case shader::ParameterSource::LITERAL:
            std::memcpy(value.lanes, parameter.value, sizeof(value.lanes));
            break;
        case shader::ParameterSource::ENVIRONMENT:
            value = inputs.environment[parameter.index];
            break;
        case shader::ParameterSource::LOCAL:
            value = inputs.local[parameter.index];
            break;
        case shader::ParameterSource::STATE:
            value = parameter.state.item == shader::StateItem::POSITION_ROW ? inputs.positionRows[parameter.state.row] : inputs.state;
            break;
        }
        machine.constants[parameter.registerNumber + SLOT_OF_C0] = value;
    }
}

// Assembles text (without the viewport transform), runs it on inputs and gives output register output; false with why
// set when it does not assemble.
bool RunArb(const std::string &text, const Inputs &inputs, int output, Vector *result, std::string *why)
{
    shader::VertexProgram program;
    if (program.Assemble(text, PLAIN) != AssembleResult::SUCCESS) {
        *why = program.GetDiagnostic().message;
        return false;
    }
    Machine machine;
    std::copy(std::begin(inputs.attributes), std::end(inputs.attributes), machine.attributes);
    LoadParameters(program, inputs, machine);
    Run(program, machine);
    *result = machine.outputs[output];
    return true;
}

std::string Describe(const Vector &value)
{
    char text[96];
    std::snprintf(text, sizeof(text), "(%g, %g, %g, %g)", value.lanes[0], value.lanes[1], value.lanes[2], value.lanes[3]);
    return text;
}

// The NV2A's output numbers the tests read.
constexpr int POSITION = 0;
constexpr int DIFFUSE = 3;
constexpr int TEXTURE_1 = 10;

// Runs body (on attributes a = vertex.attrib[6], b = vertex.attrib[7], env[0..3]) and expects result.color to be
// expected in the lanes of mask (x bit 3), within tolerance.
void ExpectColor(const char *name, const std::string &body, const Vector &expected, uint32_t mask = 15, float tolerance = 1e-5f)
{
    Inputs inputs;
    inputs.attributes[0] = Vector{{0.5f, -0.25f, 0.75f, 1.0f}};
    inputs.attributes[6] = Vector{{1.0f, 2.0f, -3.0f, 4.0f}};
    inputs.attributes[7] = Vector{{0.5f, -1.5f, 2.5f, 0.25f}};
    inputs.environment[0] = Vector{{2.0f, 0.5f, -1.0f, 3.0f}};
    inputs.environment[1] = Vector{{-0.5f, 1.0f, 4.0f, -2.0f}};
    inputs.environment[2] = Vector{{7.0f, 8.0f, 9.0f, 10.0f}};
    inputs.environment[3] = Vector{{11.0f, 12.0f, 13.0f, 14.0f}};
    Vector result;
    std::string why;
    if (!RunArb(ArbText(body), inputs, DIFFUSE, &result, &why)) {
        Check(false, name, why);
        return;
    }
    bool same = true;
    for (int lane = 0; lane < 4; lane++) {
        if ((mask & (8u >> lane)) != 0 && std::fabs(result.lanes[lane] - expected.lanes[lane]) > tolerance * std::max(1.0f, std::fabs(expected.lanes[lane])))
            same = false;
    }
    Check(same, name, "result.color " + Describe(result) + ", expected " + Describe(expected));
}

void ExpectArbResult(const char *name, const std::string &text, AssembleResult expected, uint32_t line = 0, const char *message = nullptr)
{
    shader::VertexProgram program;
    AssembleResult result = program.Assemble(text, PLAIN);
    const shader::Diagnostic &diagnostic = program.GetDiagnostic();
    bool passed = result == expected && (line == 0 || diagnostic.line == line) && (message == nullptr || std::strstr(diagnostic.message, message) != nullptr);
    Check(passed, name, std::string(shader::DescribeAssembleResult(result)) + ": " + diagnostic.message);
}

// --- Encodings

void TestEncodings()
{
    shader::VertexProgram move;
    bool assembled = move.Assemble("!!ARBvp1.0\nMOV result.position, vertex.position;\nEND\n", PLAIN) == AssembleResult::SUCCESS;
    const uint32_t expected[4] = {0x00000000, 0x0020001B, 0x0836106C, 0x2070F801};
    Check(assembled && move.GetSlotCount() == 1 && std::memcmp(move.GetInstructions()[0].words, expected, 16) == 0,
          "ARB MOV result.position, vertex.position is the hand-encoded mov oPos, v0");

    // Native instructions with output destinations, attribute and parameter sources against NV text that names the same
    // registers (program.env[0] is the first parameter: c0).
    struct Twin {
        const char *arb;
        const char *nv;
    };
    constexpr Twin TWINS[] = {
        {"MOV result.color, vertex.attrib[3];", "MOV o[COL0], v[3];"},
        {"ADD result.color, -vertex.normal, program.env[0];", "ADD o[COL0], -v[2], c[0];"},
        {"MUL result.color.xy, vertex.position.yxzw, program.env[0];", "MUL o[COL0].xy, v[0].yxzw, c[0];"},
        {"MAD result.color.w, vertex.texcoord[1].z, program.env[0], vertex.texcoord[1];", "MAD o[COL0].w, v[9].z, c[0], v[9];"},
        {"DP3 result.texcoord[1].x, vertex.position, program.env[0];", "DP3 o[TEX1].x, v[0], c[0];"},
        {"DP4 result.texcoord[1].y, vertex.color, program.env[0];", "DP4 o[TEX1].y, v[3], c[0];"},
        {"DPH result.texcoord[1].z, vertex.color.secondary, program.env[0];", "DPH o[TEX1].z, v[4], c[0];"},
        {"DST result.color, vertex.attrib[6], program.env[0];", "DST o[COL0], v[6], c[0];"},
        {"MIN result.color.z, vertex.fogcoord, program.env[0];", "MIN o[COL0].z, v[5], c[0];"},
        {"MAX result.color, vertex.weight, -program.env[0];", "MAX o[COL0], v[1], -c[0];"},
        {"SLT result.color, vertex.attrib[7], program.env[0].wzyx;", "SLT o[COL0], v[7], c[0].wzyx;"},
        {"SGE result.color, vertex.attrib[15], program.env[0].xxyy;", "SGE o[COL0], v[15], c[0].xxyy;"},
        {"RCP result.fogcoord.x, vertex.position.w;", "RCP o[FOGC].x, v[0].w;"},
        {"RSQ result.pointsize.x, -vertex.normal.z;", "RSQ o[PSIZ].x, -v[2].z;"},
        {"EXP result.color.back, vertex.attrib[4].x;", "EXP o[BFC0], v[4].x;"},
        {"LOG result.color.back.secondary, vertex.attrib[4].y;", "LOG o[BFC1], v[4].y;"},
        {"LIT result.color.secondary, vertex.attrib[9];", "LIT o[COL1], v[9];"},
        {"SUB result.color, vertex.position, program.env[0];", "ADD o[COL0], v[0], -c[0];"},
        {"ABS result.color, vertex.attrib[2];", "MAX o[COL0], v[2], -v[2];"},
    };
    for (const Twin &twin : TWINS) {
        shader::VertexProgram a;
        shader::VertexProgram b;
        bool ok = a.Assemble(std::string("!!ARBvp1.0\nPARAM p = program.env[0];\nMOV result.position, vertex.position;\n") + twin.arb + "\nEND\n", PLAIN)
                  == AssembleResult::SUCCESS;
        ok = b.Assemble(std::string("!!VP1.1\nMOV o[HPOS], v[0];\n") + twin.nv + "\nEND\n", PLAIN) == AssembleResult::SUCCESS && ok;
        bool same = ok && a.GetSlotCount() == 2 && b.GetSlotCount() == 2 && std::memcmp(a.GetInstructions(), b.GetInstructions(), 32) == 0;
        Check(same, std::string("ARB \"") + twin.arb + "\" = NV \"" + twin.nv + "\"",
              ok ? "slots " + std::to_string(a.GetSlotCount()) + " and " + std::to_string(b.GetSlotCount()) : a.GetDiagnostic().message);
    }

    // ARL and a relative parameter: arr[A0.x + 2] is c[A0.x + 2] when arr starts at c0.
    shader::VertexProgram relativeArb;
    shader::VertexProgram relativeNv;
    bool relativeOk = relativeArb.Assemble("!!ARBvp1.0\nPARAM arr[4] = { program.env[0..3] };\nADDRESS a;\nARL a.x, vertex.attrib[1].x;\n"
                                           "MOV result.position, arr[a.x + 2];\nEND\n",
                                           PLAIN)
                      == AssembleResult::SUCCESS;
    relativeOk = relativeNv.Assemble("!!VP1.0\nARL A0.x, v[1].x;\nMOV o[HPOS], c[A0.x + 2];\nEND\n", PLAIN) == AssembleResult::SUCCESS && relativeOk;
    Check(relativeOk && relativeArb.GetSlotCount() == 2 && std::memcmp(relativeArb.GetInstructions(), relativeNv.GetInstructions(), 32) == 0,
          "ARL and arr[a.x + 2] = NV ARL and c[A0.x + 2]");
}

// --- Every instruction, run

void TestInstructions()
{
    // a = (1, 2, -3, 4), b = (0.5, -1.5, 2.5, 0.25), e0 = (2, 0.5, -1, 3), e1 = (-0.5, 1, 4, -2).
    const std::string declarations = "ATTRIB a = vertex.attrib[6];\nATTRIB b = vertex.attrib[7];\nPARAM e0 = program.env[0];\nPARAM e1 = program.env[1];\n"
                                     "TEMP t;\n";
    ExpectColor("MOV", declarations + "MOV result.color, a;\n", {{1, 2, -3, 4}});
    ExpectColor("MOV swizzle and negation", declarations + "MOV result.color, -a.wzyx;\n", {{-4, 3, -2, -1}});
    ExpectColor("MOV replicated component", declarations + "MOV result.color, a.z;\n", {{-3, -3, -3, -3}});
    ExpectColor("write mask", declarations + "MOV result.color, b;\nMOV result.color.yw, a;\n", {{0.5f, 2, 2.5f, 4}});
    ExpectColor("ADD", declarations + "ADD result.color, a, e0;\n", {{3, 2.5f, -4, 7}});
    ExpectColor("SUB", declarations + "SUB result.color, a, e0;\n", {{-1, 1.5f, -2, 1}});
    ExpectColor("MUL", declarations + "MUL result.color, a, b;\n", {{0.5f, -3, -7.5f, 1}});
    ExpectColor("MAD of two parameters", declarations + "MAD result.color, a, e0, e1;\n", {{1.5f, 2, 7, 10}});
    ExpectColor("MAD of two attributes", declarations + "MAD result.color, a, b, e0;\n", {{2.5f, -2.5f, -8.5f, 4}});
    ExpectColor("DP3", declarations + "DP3 result.color, a, b;\n", {{-10, -10, -10, -10}});
    ExpectColor("DP4", declarations + "DP4 result.color, a, b;\n", {{-9, -9, -9, -9}});
    ExpectColor("DPH", declarations + "DPH result.color, a, b;\n", {{-9.75f, -9.75f, -9.75f, -9.75f}});
    ExpectColor("DST", declarations + "DST result.color, a, b;\n", {{1, -3, -3, 0.25f}});
    ExpectColor("MIN", declarations + "MIN result.color, a, b;\n", {{0.5f, -1.5f, -3, 0.25f}});
    ExpectColor("MAX", declarations + "MAX result.color, a, b;\n", {{1, 2, 2.5f, 4}});
    ExpectColor("SLT", declarations + "SLT result.color, a, b;\n", {{0, 0, 1, 0}});
    ExpectColor("SGE", declarations + "SGE result.color, a, b;\n", {{1, 1, 0, 1}});
    ExpectColor("ABS", declarations + "ABS result.color, a;\n", {{1, 2, 3, 4}});
    ExpectColor("RCP", declarations + "RCP result.color, a.w;\n", {{0.25f, 0.25f, 0.25f, 0.25f}});
    ExpectColor("RSQ", declarations + "RSQ result.color, a.w;\n", {{0.5f, 0.5f, 0.5f, 0.5f}});
    ExpectColor("EXP", declarations + "EXP result.color, b.z;\n", {{4, 0.5f, std::exp2(2.5f), 1}});
    ExpectColor("LOG", declarations + "LOG result.color, a.w;\n", {{2, 1, 2, 1}});
    ExpectColor("EX2", declarations + "EX2 result.color, b.z;\n", {{std::exp2(2.5f), std::exp2(2.5f), std::exp2(2.5f), std::exp2(2.5f)}});
    ExpectColor("LG2", declarations + "LG2 result.color.xz, b.w;\n", {{-2, 0, -2, 0}}, 0xA);
    ExpectColor("POW", declarations + "POW result.color, a.w, b.x;\n", {{2, 2, 2, 2}});
    ExpectColor("LIT", declarations + "MOV t, {0.5, 4, 0, 2};\nLIT result.color, t;\n", {{1, 0.5f, 16, 1}});
    ExpectColor("LIT with no diffuse", declarations + "LIT result.color, -a.xyzw;\n", {{1, 0, 0, 1}});
    ExpectColor("FLR", declarations + "FLR result.color, b;\n", {{0, -2, 2, 0}});
    ExpectColor("FRC", declarations + "FRC result.color, b;\n", {{0.5f, 0.5f, 0.5f, 0.25f}});
    ExpectColor("FLR of a temporary into itself", declarations + "MOV t, b.wzyx;\nFLR t, t.yxwz;\nMOV result.color, t;\n", {{2, 0, 0, -2}});
    ExpectColor("XPD", declarations + "XPD result.color.xyz, a, b;\n", {{0.5f, -4, -2.5f, 0}}, 0xE);
    ExpectColor("XPD into its own source", declarations + "MOV t, a;\nXPD t.xyz, t, b;\nMOV result.color, t;\n", {{0.5f, -4, -2.5f, 4}});
    ExpectColor("SWZ", declarations + "SWZ result.color, a, -w, 0, x, -1;\n", {{-4, 0, 1, -1}});
    ExpectColor("SWZ into its source", declarations + "MOV t, a;\nSWZ t, t, y, -x, 1, -z;\nMOV result.color, t;\n", {{2, -1, 1, 3}});
    ExpectColor("SWZ with a mask", declarations + "MOV result.color, b;\nSWZ result.color.xw, a, 1, 0, 0, -y;\n", {{1, -1.5f, 2.5f, -2}});
    ExpectColor("ARL and a relative parameter",
                "PARAM arr[4] = { program.env[0..3] };\nADDRESS a0;\nARL a0.x, vertex.attrib[7].w;\nMOV result.color, arr[a0.x + 3];\n",
                {{11, 12, 13, 14}});
    ExpectColor("ARL floors",
                "PARAM arr[] = { program.env[0..3] };\nADDRESS a0;\nARL a0.x, vertex.attrib[6].x;\nMOV result.color, arr[a0.x + 1];\n",
                {{7, 8, 9, 10}});
    ExpectColor("ARL and a negative offset",
                "PARAM arr[] = { program.env[0..3] };\nADDRESS a0;\nARL a0.x, vertex.attrib[6].w;\nMOV result.color, arr[a0.x - 2];\n",
                {{7, 8, 9, 10}});
    ExpectColor("a vector literal", declarations + "ADD result.color, a, {1, 2.5, -3, 0.125};\n", {{2, 4.5f, -6, 4.125f}});
    ExpectColor("a short vector literal", declarations + "MOV result.color, {3, .5};\n", {{3, 0.5f, 0, 1}});
    ExpectColor("a scalar literal", declarations + "MUL result.color, a, 0.5;\n", {{0.5f, 1, -1.5f, 2}});
    ExpectColor("a negated scalar literal in RCP", declarations + "RCP result.color, -2.0;\n", {{-0.5f, -0.5f, -0.5f, -0.5f}});
    ExpectColor("a literal and a parameter", declarations + "MAD result.color, a, {2, 2, 2, 2}, e0;\n", {{4, 4.5f, -7, 11}});
    ExpectColor("an exponent literal", declarations + "MOV result.color, 1.5e1;\n", {{15, 15, 15, 15}});
    ExpectColor("PARAM of a literal", "PARAM half = 0.5;\nPARAM v = {1, 2, 3, 4};\nMUL result.color, v, half;\n", {{0.5f, 1, 1.5f, 2}});
    ExpectColor("PARAM array of literals and env", "PARAM list[3] = { {1, 2, 3, 4}, -2, program.env[1] };\nMOV result.color, list[2];\n",
                {{-0.5f, 1, 4, -2}});
    ExpectColor("ALIAS", declarations + "ALIAS other = a;\nMOV result.color, other;\n", {{1, 2, -3, 4}});
    ExpectColor("OUTPUT", declarations + "OUTPUT colour = result.color;\nMOV colour, b;\n", {{0.5f, -1.5f, 2.5f, 0.25f}});
    ExpectColor("comments", declarations + "# a comment\nMOV result.color, a; # and another\n", {{1, 2, -3, 4}});

    // The position-invariant program: oPos = (M v).xyz / w with the fixed-function transform M.
    Inputs inputs;
    inputs.attributes[0] = Vector{{1.0f, 2.0f, 3.0f, 1.0f}};
    inputs.positionRows[0] = Vector{{2.0f, 0.0f, 0.0f, 1.0f}};
    inputs.positionRows[1] = Vector{{0.0f, 3.0f, 0.0f, 0.0f}};
    inputs.positionRows[2] = Vector{{0.0f, 0.0f, 1.0f, 1.0f}};
    inputs.positionRows[3] = Vector{{0.0f, 0.0f, 0.0f, 2.0f}};
    Vector position;
    std::string why;
    bool ran = RunArb("!!ARBvp1.0\nOPTION ARB_position_invariant;\nMOV result.color, vertex.color;\nEND\n", inputs, POSITION, &position, &why);
    bool invariant = ran && std::fabs(position.lanes[0] - 1.5f) < 1e-5f && std::fabs(position.lanes[1] - 3.0f) < 1e-5f
                     && std::fabs(position.lanes[2] - 2.0f) < 1e-5f && std::fabs(position.lanes[3] - 2.0f) < 1e-5f;
    Check(invariant, "ARB_position_invariant divides the fixed-function transform by w", ran ? Describe(position) : why);
    Vector texture;
    bool wrote = RunArb("!!ARBvp1.0\nMOV result.texcoord[1], vertex.texcoord[1];\nMOV result.position, vertex.position;\nEND\n", Inputs{}, TEXTURE_1, &texture,
                        &why);
    Check(wrote, "result.texcoord[1] from vertex.texcoord[1]", why);
}

// --- Parameters and temporaries

void TestParameters()
{
    shader::VertexProgram program;
    AssembleResult result = program.Assemble(ArbText("PARAM mvp[4] = { state.matrix.mvp };\nPARAM light = state.light[2].diffuse;\n"
                                                     "PARAM rows[] = { state.matrix.modelview.invtrans.row[1..2] };\nTEMP t;\n"
                                                     "DP4 t.x, mvp[0], vertex.position;\nMUL t, state.light[2].diffuse, program.local[5];\n"
                                                     "ADD result.color, t, state.material.back.emission;\nMOV result.color.w, 0.5;\n"
                                                     "MOV result.texcoord, state.texgen[1].object.r;\nADD result.texcoord[2], t, {1, 2, 3, 4};\n"
                                                     "MOV result.texcoord[3], state.lightprod[1].front.specular;\n"),
                                             PLAIN);
    const shader::ProgramParameters &parameters = program.GetParameters();
    auto state = [&parameters](uint32_t index) {
        return parameters.entries[index].state;
    };
    bool table = result == AssembleResult::SUCCESS && parameters.count == 13;
    for (uint32_t row = 0; table && row < 4; row++) {
        table = parameters.entries[row].source == shader::ParameterSource::STATE && state(row).item == shader::StateItem::MATRIX_ROW
                && state(row).matrix == shader::StateMatrix::MODEL_VIEW_PROJECTION && state(row).row == row
                && parameters.entries[row].registerNumber == static_cast<int16_t>(row);
    }
    table = table && state(4).item == shader::StateItem::LIGHT && state(4).index == 2 && state(4).property == shader::StateProperty::DIFFUSE;
    table = table && state(5).modifier == shader::MatrixModifier::INVERSE_TRANSPOSE && state(5).row == 1 && state(6).row == 2;
    table = table && parameters.entries[7].source == shader::ParameterSource::LOCAL && parameters.entries[7].index == 5;
    table = table && state(8).item == shader::StateItem::MATERIAL && state(8).back && state(8).property == shader::StateProperty::EMISSION;
    table = table && parameters.entries[9].source == shader::ParameterSource::LITERAL && parameters.entries[9].value[3] == 0.5f;
    table = table && state(10).item == shader::StateItem::TEXTURE_GENERATION && state(10).index == 1
            && state(10).property == shader::StateProperty::OBJECT_PLANE && state(10).row == 2;
    table = table && parameters.entries[11].value[1] == 2.0f;
    table = table && state(12).item == shader::StateItem::LIGHT_PRODUCT && !state(12).back && state(12).property == shader::StateProperty::SPECULAR;
    Check(table, "the parameter table: state matrices by rows, the same binding once, env, local and literals in order",
          result == AssembleResult::SUCCESS ? "count " + std::to_string(parameters.count) : program.GetDiagnostic().message);

    shader::VertexProgram more;
    result = more.Assemble(ArbText("PARAM a = state.lightmodel.ambient;\nPARAM b = state.lightmodel.back.scenecolor;\nPARAM c = state.fog.params;\n"
                                   "PARAM d = state.fog.color;\nPARAM e = state.clip[3].plane;\nPARAM f = state.point.size;\n"
                                   "PARAM g = state.point.attenuation;\nPARAM h = state.light[0].spot.direction;\nPARAM i = state.light[7].half;\n"
                                   "PARAM j = state.matrix.program[3].transpose.row[3];\nPARAM k = state.matrix.texture[2].inverse.row[0];\n"
                                   "PARAM l = state.matrix.projection.row[1];\nPARAM m = state.material.shininess;\n"
                                   "MOV result.color, a;\nMOV result.color, b;\nMOV result.color, c;\nMOV result.color, d;\nMOV result.color, e;\n"
                                   "MOV result.color, f;\nMOV result.color, g;\nMOV result.color, h;\nMOV result.color, i;\nMOV result.color, j;\n"
                                   "MOV result.color, k;\nMOV result.color, l;\nMOV result.color, m;\n"),
                           PLAIN);
    const shader::ProgramParameters &others = more.GetParameters();
    auto item = [&others](uint32_t index) {
        return others.entries[index].state;
    };
    bool items = result == AssembleResult::SUCCESS && others.count == 13 && item(0).item == shader::StateItem::LIGHT_MODEL_AMBIENT
                 && item(1).item == shader::StateItem::LIGHT_MODEL_SCENE_COLOR && item(1).back && item(2).item == shader::StateItem::FOG_PARAMETERS
                 && item(3).item == shader::StateItem::FOG_COLOR && item(4).item == shader::StateItem::CLIP_PLANE && item(4).index == 3
                 && item(5).item == shader::StateItem::POINT_SIZE && item(6).item == shader::StateItem::POINT_ATTENUATION
                 && item(7).property == shader::StateProperty::SPOT_DIRECTION && item(8).index == 7 && item(8).property == shader::StateProperty::HALF
                 && item(9).matrix == shader::StateMatrix::PROGRAM && item(9).index == 3 && item(9).modifier == shader::MatrixModifier::TRANSPOSE
                 && item(9).row == 3 && item(10).matrix == shader::StateMatrix::TEXTURE && item(10).index == 2
                 && item(10).modifier == shader::MatrixModifier::INVERSE && item(11).matrix == shader::StateMatrix::PROJECTION && item(11).row == 1
                 && item(12).item == shader::StateItem::MATERIAL && item(12).property == shader::StateProperty::SHININESS;
    Check(items, "every kind of state binding", result == AssembleResult::SUCCESS ? "" : more.GetDiagnostic().message);

    const shader::ProgramInformation &information = program.GetInformation();
    Check(information.instructions == 8 && information.temporaries == 1 && information.attributes == 1 && information.attributesRead == 1,
          "what the program uses", std::to_string(information.instructions) + " instructions, " + std::to_string(information.attributes) + " attributes");

    // Twelve temporaries live at once, then a macro that needs one more, fails; used one after the other they leave room.
    std::string twelve = "TEMP t0, t1, t2, t3, t4, t5, t6, t7, t8, t9, t10, t11;\n";
    std::string writes;
    for (int index = 0; index < 12; index++)
        writes += "MOV t" + std::to_string(index) + ", vertex.attrib[" + std::to_string(index % 8 + 1) + "];\n";
    std::string allLive = twelve + writes + "XPD t0.xyz, t0, t1;\n";
    for (int index = 0; index < 12; index++)
        allLive += "MOV result.texcoord, t" + std::to_string(index) + ";\n";
    ExpectArbResult("twelve live temporaries and XPD's scratch do not fit", ArbText(allLive), AssembleResult::NO_FREE_TEMPORARY, 0,
                    "more than 12 temporary registers");
    std::string sequential = twelve;
    for (int index = 0; index < 12; index++)
        sequential += "MOV t" + std::to_string(index) + ", vertex.position;\nXPD t" + std::to_string(index) + ".xyz, t" + std::to_string(index)
                      + ", vertex.normal;\nMOV result.texcoord[1], t" + std::to_string(index) + ";\n";
    shader::VertexProgram reused;
    result = reused.Assemble(ArbText(sequential), PLAIN);
    Check(result == AssembleResult::SUCCESS && reused.GetInformation().nativeTemporaries <= 3 && reused.GetInformation().temporaries == 12,
          "temporaries whose lives do not overlap share registers",
          result == AssembleResult::SUCCESS ? std::to_string(reused.GetInformation().nativeTemporaries) + " registers" : reused.GetDiagnostic().message);
}

// --- Errors

void TestErrors()
{
    ExpectArbResult("no END", "!!ARBvp1.0\nMOV result.position, vertex.position;\n", AssembleResult::SYNTAX_ERROR, 0, "no END");
    ExpectArbResult("an unknown instruction", "!!ARBvp1.0\nFOO result.position, vertex.position;\nEND\n", AssembleResult::UNKNOWN_INSTRUCTION, 2, "FOO");
    ExpectArbResult("case matters", "!!ARBvp1.0\nmov result.position, vertex.position;\nEND\n", AssembleResult::UNKNOWN_INSTRUCTION, 2);
    ExpectArbResult("an undeclared name", ArbText("MOV result.color, colour;\n"), AssembleResult::INVALID_REGISTER, 2, "\"colour\" is not declared");
    ExpectArbResult("the place of an error", "!!ARBvp1.0\nTEMP t;\nMOV t, vertex.position;\n  ADD t, t,, t;\nEND\n", AssembleResult::SYNTAX_ERROR, 4,
                    "line 4, column 12");
    ExpectArbResult("a reserved word as a name", ArbText("TEMP vertex;\n"), AssembleResult::SYNTAX_ERROR, 2, "reserved");
    ExpectArbResult("a name twice", ArbText("TEMP t, t;\n"), AssembleResult::SYNTAX_ERROR, 2, "declared already");
    ExpectArbResult("thirteen temporaries", ArbText("TEMP a, b, c, d, e, f, g, h, i, j, k, l, m;\n"), AssembleResult::NO_FREE_TEMPORARY, 2, "12");
    ExpectArbResult("two address registers", ArbText("ADDRESS a, b;\n"), AssembleResult::NO_FREE_TEMPORARY, 2);
    std::string parameters;
    for (int index = 0; index < 97; index++)
        parameters += "PARAM p" + std::to_string(index) + " = " + std::to_string(index) + ".5;\n";
    ExpectArbResult("97 parameters", ArbText(parameters), AssembleResult::TOO_MANY_CONSTANTS, 0, "more than 96 parameters");
    ExpectArbResult("96 parameters", ArbText(parameters.substr(0, parameters.rfind("PARAM p96"))), AssembleResult::SUCCESS);
    std::string instructions;
    for (int index = 0; index < 128; index++)
        instructions += "MOV result.color, vertex.color;\n";
    ExpectArbResult("128 instructions and the position", ArbText(instructions), AssembleResult::TOO_MANY_INSTRUCTIONS, 0, "at most 128");
    ExpectArbResult("127 instructions and the position", ArbText(instructions.substr(32)), AssembleResult::SUCCESS);
    ExpectArbResult("a result cannot be read", ArbText("MOV result.color, result.position;\n"), AssembleResult::INVALID_REGISTER, 2);
    ExpectArbResult("an attribute cannot be written", ArbText("ATTRIB a = vertex.color;\nMOV a, vertex.position;\n"), AssembleResult::INVALID_REGISTER, 3);
    ExpectArbResult("a generic and its conventional attribute", ArbText("ADD result.color, vertex.attrib[3], vertex.color;\n"),
                    AssembleResult::INVALID_REGISTER, 2, "generic attribute");
    ExpectArbResult("a scalar instruction needs a component", ArbText("RCP result.color, vertex.position;\n"), AssembleResult::INVALID_SWIZZLE, 2);
    ExpectArbResult("two-component swizzles", ArbText("MOV result.color, vertex.position.xy;\n"), AssembleResult::INVALID_SWIZZLE, 2);
    ExpectArbResult("a mask out of order", ArbText("MOV result.color.yx, vertex.position;\n"), AssembleResult::INVALID_SWIZZLE, 2);
    ExpectArbResult("an array element past its end", ArbText("PARAM a[2] = { program.env[0..1] };\nMOV result.color, a[2];\n"),
                    AssembleResult::INVALID_REGISTER, 3);
    ExpectArbResult("an array's declared size", ArbText("PARAM a[3] = { program.env[0..1] };\n"), AssembleResult::SYNTAX_ERROR, 2, "not the 3");
    ExpectArbResult("an unknown option", "!!ARBvp1.0\nOPTION NV_position_invariant;\nEND\n", AssembleResult::UNSUPPORTED, 2);
    ExpectArbResult("a position-invariant program writes no position",
                    "!!ARBvp1.0\nOPTION ARB_position_invariant;\nMOV result.position, vertex.position;\nEND\n", AssembleResult::INVALID_REGISTER, 3);
    ExpectArbResult("matrix palettes", ArbText("MOV result.color, vertex.matrixindex;\n"), AssembleResult::UNSUPPORTED, 2);
    ExpectArbResult("texture coordinate set 4", ArbText("MOV result.color, vertex.texcoord[4];\n"), AssembleResult::INVALID_REGISTER, 2);
    ExpectArbResult("env 96", ArbText("MOV result.color, program.env[96];\n"), AssembleResult::INVALID_REGISTER, 2);
    ExpectArbResult("a matrix row in an instruction", ArbText("MOV result.color, state.matrix.mvp;\n"), AssembleResult::SYNTAX_ERROR, 2, "row");
}

// --- Clip distances

// clipDistanceStages: the distances to the planes, from the clip-space position before the viewport transform, into the
// stages' coordinates (a coordinate the text writes itself included), with the planes as parameters after the text's.
void TestClipDistances()
{
    shader::VertexProgramOptions options;
    options.clipDistanceStages = 1u << 3;
    shader::VertexProgram program;
    std::string text = "!!ARBvp1.0\nPARAM scale = {2, 2, 2, 1};\nMUL result.position, vertex.position, scale;\n"
                       "MOV result.texcoord[3], vertex.position;\nEND\n";
    bool assembled = program.Assemble(text, options) == AssembleResult::SUCCESS;
    Check(assembled, "clip distances assemble", assembled ? "" : program.GetDiagnostic().message);
    if (!assembled)
        return;
    const shader::ProgramParameters &parameters = program.GetParameters();
    bool table = parameters.count == 5;
    for (uint32_t index = 1; table && index < 5; index++) {
        const shader::ProgramParameter &parameter = parameters.entries[index];
        table = parameter.source == shader::ParameterSource::STATE && parameter.state.item == shader::StateItem::CLIP_SPACE_PLANE
                && parameter.state.index == index - 1 && parameter.registerNumber == static_cast<int>(index);
    }
    Check(table, "the clip planes are parameters after the text's, in order");

    Machine machine;
    machine.attributes[0] = Vector{{1.0f, 2.0f, 3.0f, 1.0f}};
    Inputs inputs;
    LoadParameters(program, inputs, machine);
    machine.constants[1 + SLOT_OF_C0] = Vector{{1.0f, 0.0f, 0.0f, 0.0f}};   // x
    machine.constants[2 + SLOT_OF_C0] = Vector{{0.0f, 1.0f, 0.0f, -5.0f}};  // y - 5w
    machine.constants[3 + SLOT_OF_C0] = Vector{{0.0f, 0.0f, 0.0f, 1.0f}};   // w
    machine.constants[4 + SLOT_OF_C0] = Vector{{0.0f, 0.0f, -1.0f, 0.0f}};  // -z
    machine.constants[shader::VIEWPORT_SCALE_REGISTER + SLOT_OF_C0] = Vector{{100.0f, 100.0f, 1.0f, 0.0f}};
    Run(program, machine);
    // The clip-space position is (2, 4, 6, 1): the distances come from it, not from the screen position written after.
    const Vector &distances = machine.outputs[TEXTURE_1 + 2];
    bool right = std::fabs(distances.lanes[0] - 2.0f) < 1e-5f && std::fabs(distances.lanes[1] + 1.0f) < 1e-5f
                 && std::fabs(distances.lanes[2] - 1.0f) < 1e-5f && std::fabs(distances.lanes[3] + 6.0f) < 1e-5f;
    Check(right, "the distances to the planes from the clip-space position, over the text's own texcoord[3]", Describe(distances));

    shader::VertexProgram invariant;
    bool refused = invariant.Assemble("!!ARBvp1.0\nOPTION ARB_position_invariant;\nMOV result.color, vertex.color;\nEND\n", options)
                   == AssembleResult::UNSUPPORTED;
    Check(refused, "clip distances need a clip-space position (not ARB_position_invariant)", invariant.GetDiagnostic().message);
}

}  // namespace

TestCounts TestArbVertexPrograms()
{
    TestEncodings();
    TestInstructions();
    TestParameters();
    TestClipDistances();
    TestErrors();
    return counts;
}
