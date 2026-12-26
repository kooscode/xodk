// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// shader::VertexProgram (src/graphics/shader/shader.hpp): picks the front end by the text's version line, runs the
// back end, and keeps the microcode, the constants' names and an ARB text's parameters. What sends it to the GPU is in
// gpu_methods.cpp.

#include "graphics/shader/shader_private.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace xodk::graphics::shader {

namespace {

enum class VertexSyntax : uint8_t {
    NONE,
    ARB,
    NV,
    DIRECT3D,
};

bool StartsWith(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && SameWord(text.substr(0, prefix.size()), prefix);
}

// Which syntax the version line at the start of text names; a version this assembler knows of but does not take fails
// with diagnostic set.
VertexSyntax SyntaxOf(std::string_view text, Diagnostic &diagnostic)
{
    if (text.starts_with("!!VP1.0") || text.starts_with("!!VP1.1"))
        return VertexSyntax::NV;
    if (text.starts_with("!!ARBvp1.0"))
        return VertexSyntax::ARB;
    if (text.starts_with("!!VSP1.0")) {
        Fail(diagnostic, AssembleResult::UNSUPPORTED, 1, 1, "vertex state programs (!!VSP1.0) are not supported");
        return VertexSyntax::NONE;
    }
    for (std::string_view version : {"vs.1.0", "vs.1.1", "xvs.1.1", "vs_1_1", "vs_1_0"}) {
        if (StartsWith(text, version)) {
            char next = text.size() > version.size() ? text[version.size()] : '\n';
            if (next == '\n' || next == '\r' || next == ' ' || next == '\t' || next == ';')
                return VertexSyntax::DIRECT3D;
        }
    }
    if (StartsWith(text, "vs.") || StartsWith(text, "vs_")) {
        Fail(diagnostic, AssembleResult::UNSUPPORTED, 1, 1, "the NV2A runs vs.1.1 programs; later versions are not supported");
        return VertexSyntax::NONE;
    }
    Fail(diagnostic, AssembleResult::NO_VERSION, 1, 1, "a vertex program starts with !!ARBvp1.0, !!VP1.0, !!VP1.1 or vs.1.1");
    return VertexSyntax::NONE;
}

// The clip planes an ARB text's clip distances read: four parameters a stage, in the registers after its own.
AssembleResult AddClipSpacePlanes(uint8_t stages, ProgramParameters &parameters, VertexProgramOptions &generation, Diagnostic &diagnostic)
{
    int next = 0;
    for (uint32_t index = 0; index < parameters.count; index++)
        next = std::max(next, parameters.entries[index].registerNumber + 1);
    auto planes = static_cast<uint32_t>(std::popcount(stages) * 4);
    if (next + static_cast<int>(planes) > LAST_CONSTANT_REGISTER + 1 || parameters.count + planes > MAX_PROGRAM_PARAMETERS)
        return Fail(diagnostic, AssembleResult::UNSUPPORTED, 0, 0, "the program's parameters leave no room for %u clip planes", planes);
    for (uint32_t plane = 0; plane < planes; plane++) {
        ProgramParameter &parameter = parameters.entries[parameters.count++];
        parameter = ProgramParameter{};
        parameter.source = ParameterSource::STATE;
        parameter.registerNumber = static_cast<int16_t>(next + plane);
        parameter.state.item = StateItem::CLIP_SPACE_PLANE;
        parameter.state.index = static_cast<uint8_t>(plane);
    }
    generation.clipPlaneRegister = static_cast<int16_t>(next);
    return AssembleResult::SUCCESS;
}

}  // namespace

void DescribeProgram(const std::vector<Instruction> &program, ProgramInformation &information)
{
    information.instructions = static_cast<uint16_t>(program.size());
    bool temporaries[TEMPORARY_REGISTERS] = {};
    for (const Instruction &instruction : program) {
        for (uint32_t index = 0; index < instruction.sourceCount; index++) {
            const SourceOperand &source = instruction.sources[index];
            if (source.file == RegisterFile::ATTRIBUTE)
                information.attributesRead = static_cast<uint16_t>(information.attributesRead | (1u << source.index));
            if (source.file == RegisterFile::TEMPORARY && source.index < static_cast<int16_t>(TEMPORARY_REGISTERS))
                temporaries[source.index] = true;
        }
        if (instruction.destination.file == RegisterFile::TEMPORARY)
            temporaries[instruction.destination.index] = true;
        if (instruction.destination.file == RegisterFile::ADDRESS)
            information.addressRegisters = 1;
    }
    for (bool used : temporaries) {
        if (used)
            information.temporaries++;
    }
    information.nativeTemporaries = information.temporaries;
    information.attributes = static_cast<uint16_t>(std::popcount(information.attributesRead));
}

AssembleResult VertexProgram::Assemble(std::string_view text, const VertexProgramOptions &options)
{
    slotCount = 0;
    symbols = ConstantSymbols{};
    parameters = ProgramParameters{};
    information = ProgramInformation{};
    diagnostic = Diagnostic{};
    size_t start = SkipLeadingComments(text);
    VertexSyntax syntax = SyntaxOf(text.substr(start), diagnostic);
    if (syntax == VertexSyntax::NONE) {
        if (start > 0)
            LocateOffset(text, start, &diagnostic.line, &diagnostic.column);
        return diagnostic.result;
    }

    std::vector<Instruction> program;
    program.reserve(64);
    AssembleResult result = AssembleResult::SUCCESS;
    VertexProgramOptions generation = options;
    if (syntax == VertexSyntax::ARB) {
        result = ParseArbVertexProgram(text, start, program, parameters, information, diagnostic);
        // A position-invariant program's oPos is a screen position already.
        if (information.positionInvariant)
            generation.viewportTransform = false;
        if (result == AssembleResult::SUCCESS && options.clipDistanceStages != 0)
            result = AddClipSpacePlanes(options.clipDistanceStages, parameters, generation, diagnostic);
    } else {
        result = syntax == VertexSyntax::NV ? ParseNvVertexProgram(text, start, program, symbols, diagnostic)
                                            : ParseDirect3DVertexShader(text, start, program, symbols, diagnostic);
        if (result == AssembleResult::SUCCESS)
            DescribeProgram(program, information);
    }
    if (result == AssembleResult::SUCCESS) {
        // What the program writes and which constants it reads, for the profiler's pipeline records.
        bool constants[192] = {};
        uint32_t outputs = 0;
        uint32_t constantCount = 0;
        for (const Instruction &instruction : program) {
            if (instruction.destination.file == RegisterFile::OUTPUT && instruction.destination.index >= 0 && instruction.destination.index < 16)
                outputs |= 1u << instruction.destination.index;
            for (uint32_t index = 0; index < instruction.sourceCount; index++) {
                const SourceOperand &source = instruction.sources[index];
                if (source.file != RegisterFile::CONSTANT)
                    continue;
                int registerNumber = source.index + 96;
                if (registerNumber >= 0 && registerNumber < 192 && !constants[registerNumber]) {
                    constants[registerNumber] = true;
                    constantCount++;
                }
            }
        }
        information.outputsWritten = static_cast<uint16_t>(outputs);
        information.constantsRead = static_cast<uint8_t>(constantCount);
        result = GenerateVertexProgram(program, generation, instructions.data(), &slotCount, diagnostic);
    }
    if (result != AssembleResult::SUCCESS) {
        slotCount = 0;
        symbols = ConstantSymbols{};
        parameters = ProgramParameters{};
        information = ProgramInformation{};
    }
    return result;
}

const Diagnostic &VertexProgram::GetDiagnostic() const
{
    return diagnostic;
}

const gpu::ProgramInstruction *VertexProgram::GetInstructions() const
{
    return instructions.data();
}

uint32_t VertexProgram::GetSlotCount() const
{
    return slotCount;
}

const ConstantSymbols &VertexProgram::GetSymbols() const
{
    return symbols;
}

const ProgramParameters &VertexProgram::GetParameters() const
{
    return parameters;
}

const ProgramInformation &VertexProgram::GetInformation() const
{
    return information;
}

std::optional<int> VertexProgram::FindConstant(std::string_view name) const
{
    for (uint32_t index = 0; index < symbols.nameCount; index++) {
        if (std::string_view(symbols.names[index].name) == name)
            return symbols.names[index].registerNumber;
    }
    return std::nullopt;
}

}  // namespace xodk::graphics::shader
