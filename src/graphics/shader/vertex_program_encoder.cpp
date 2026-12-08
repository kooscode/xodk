// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The NV2A back end for vertex programs (src/graphics/shader/shader_private.h): lowers the macros to MAC and ILU operations,
// checks the hardware's rules, puts a MAC and an ILU operation into one slot where it can, appends the viewport
// transform, and encodes each slot as the transform engine's 128-bit instruction.
//
// The instruction's fields, the operations' numbers and the pairing rules (a paired ILU operation writes r1; the MAC
// operation of a pair cannot; both read before either writes) are the hardware's, as xemu's decoder
// (hw/xbox/nv2a/pgraph/glsl/vsh-prog.c) describes them.

#include "graphics/shader/shader_private.h"

#include <cstring>

namespace xodk::graphics::shader {

namespace {

// --- The instruction's fields

struct Field {
    uint8_t word;
    uint8_t shift;
    uint8_t bits;
};

constexpr Field ILU_OPERATION = {1, 25, 3};
constexpr Field MAC_OPERATION = {1, 21, 4};
constexpr Field CONSTANT_INDEX = {1, 13, 8};
constexpr Field ATTRIBUTE_INDEX = {1, 9, 4};
constexpr Field A_NEGATE = {1, 8, 1};
constexpr Field A_SWIZZLE = {1, 0, 8};
constexpr Field A_TEMPORARY = {2, 28, 4};
constexpr Field A_MULTIPLEXER = {2, 26, 2};
constexpr Field B_NEGATE = {2, 25, 1};
constexpr Field B_SWIZZLE = {2, 17, 8};
constexpr Field B_TEMPORARY = {2, 13, 4};
constexpr Field B_MULTIPLEXER = {2, 11, 2};
constexpr Field C_NEGATE = {2, 10, 1};
constexpr Field C_SWIZZLE = {2, 2, 8};
constexpr Field C_TEMPORARY_HIGH = {2, 0, 2};
constexpr Field C_TEMPORARY_LOW = {3, 30, 2};
constexpr Field C_MULTIPLEXER = {3, 28, 2};
constexpr Field MAC_TEMPORARY_MASK = {3, 24, 4};
constexpr Field OUTPUT_TEMPORARY = {3, 20, 4};
constexpr Field ILU_TEMPORARY_MASK = {3, 16, 4};
constexpr Field OUTPUT_MASK = {3, 12, 4};
constexpr Field OUTPUT_IS_REGISTER = {3, 11, 1};  // 1: an output register, 0: a constant
constexpr Field OUTPUT_ADDRESS = {3, 3, 8};
constexpr Field OUTPUT_FROM_ILU = {3, 2, 1};
constexpr Field RELATIVE_CONSTANT = {3, 1, 1};
constexpr Field FINAL = {3, 0, 1};

// What an input reads.
constexpr uint32_t MULTIPLEXER_TEMPORARY = 1;
constexpr uint32_t MULTIPLEXER_ATTRIBUTE = 2;
constexpr uint32_t MULTIPLEXER_CONSTANT = 3;

// Constant register c0 is slot 96.
constexpr int CONSTANT_SLOT_OFFSET = 96;

// The fields of an unused input or output, as NVIDIA's tools leave them.
constexpr uint32_t IDENTITY_SWIZZLE = 0x1B;
constexpr uint32_t NO_TEMPORARY = 7;
constexpr uint32_t NO_OUTPUT_ADDRESS = 0xFF;

void SetField(gpu::ProgramInstruction &instruction, Field field, uint32_t value)
{
    uint32_t mask = ((1u << field.bits) - 1) << field.shift;
    instruction.words[field.word] = (instruction.words[field.word] & ~mask) | ((value << field.shift) & mask);
}

// --- Operations

bool IsIluOperation(Operation operation)
{
    switch (operation) {
    case Operation::RCP:
    case Operation::RCC:
    case Operation::RSQ:
    case Operation::EXP:
    case Operation::LOG:
    case Operation::LIT:
        return true;
    default:
        return false;
    }
}

bool IsScalarOperation(Operation operation)
{
    return IsIluOperation(operation) && operation != Operation::LIT;
}

uint32_t MacNumber(Operation operation)
{
    return static_cast<uint32_t>(operation) - static_cast<uint32_t>(Operation::MOV) + 1;
}

uint32_t IluNumber(Operation operation)
{
    switch (operation) {
    case Operation::RCP:
        return 2;
    case Operation::RCC:
        return 3;
    case Operation::RSQ:
        return 4;
    case Operation::EXP:
        return 5;
    case Operation::LOG:
        return 6;
    case Operation::LIT:
        return 7;
    default:
        return 0;
    }
}

// Which of the inputs A (0), B (1) and C (2) a MAC operation's sources go to.
struct InputUse {
    int8_t inputs[3];
};

InputUse MacInputs(Operation operation)
{
    switch (operation) {
    case Operation::MOV:
    case Operation::ARL:
        return {{0, -1, -1}};
    case Operation::ADD:
        return {{0, 2, -1}};
    case Operation::MAD:
        return {{0, 1, 2}};
    default:
        return {{0, 1, -1}};
    }
}

bool UsesInputC(const Instruction &instruction)
{
    return !IsIluOperation(instruction.operation) && (instruction.operation == Operation::ADD || instruction.operation == Operation::MAD);
}

const char *OperationName(Operation operation)
{
    constexpr const char *NAMES[] = {"nop", "mov", "mul", "add", "mad", "dp3", "dph", "dp4", "dst", "min", "max", "slt", "sge", "arl", "rcp", "rcc",
                                     "rsq", "exp", "log", "lit", "sub", "abs", "frc", "exp", "log", "m4x4", "m4x3", "m3x4", "m3x3", "m3x2"};
    return NAMES[static_cast<size_t>(operation)];
}

// --- Lowering the macros

class Lowering {
public:
    Lowering(const std::vector<Instruction> &program, std::vector<Instruction> &lowered, Diagnostic &diagnostic)
        : program(program), lowered(lowered), diagnostic(diagnostic)
    {
        FindScratchTemporary();
    }

    AssembleResult Run();

private:
    void FindScratchTemporary();
    AssembleResult Scratch(const Instruction &instruction, int16_t *temporary);
    AssembleResult LowerFraction(const Instruction &instruction);
    AssembleResult LowerFullPrecision(const Instruction &instruction, Operation operation);
    AssembleResult LowerMatrix(const Instruction &instruction, int rows, Operation dotProduct);
    void Emit(const Instruction &from, Operation operation, DestinationOperand destination, std::initializer_list<SourceOperand> sources);

    const std::vector<Instruction> &program;
    std::vector<Instruction> &lowered;
    Diagnostic &diagnostic;
    int16_t scratchTemporary = -1;
};

// The highest temporary the program does not touch, for macros that need one.
void Lowering::FindScratchTemporary()
{
    bool used[TEMPORARY_REGISTERS] = {};
    for (const Instruction &instruction : program) {
        if (instruction.destination.file == RegisterFile::TEMPORARY)
            used[instruction.destination.index] = true;
        for (uint32_t index = 0; index < instruction.sourceCount; index++) {
            const SourceOperand &source = instruction.sources[index];
            if (source.file == RegisterFile::TEMPORARY && source.index < static_cast<int16_t>(TEMPORARY_REGISTERS))
                used[source.index] = true;
        }
    }
    for (int index = TEMPORARY_REGISTERS - 1; index >= 0; index--) {
        if (!used[index]) {
            scratchTemporary = static_cast<int16_t>(index);
            return;
        }
    }
}

AssembleResult Lowering::Scratch(const Instruction &instruction, int16_t *temporary)
{
    if (scratchTemporary < 0) {
        return Fail(diagnostic, AssembleResult::NO_FREE_TEMPORARY, instruction.line, instruction.column,
                    "%s needs a temporary register the program does not use, and it uses all twelve", OperationName(instruction.operation));
    }
    *temporary = scratchTemporary;
    return AssembleResult::SUCCESS;
}

void Lowering::Emit(const Instruction &from, Operation operation, DestinationOperand destination, std::initializer_list<SourceOperand> sources)
{
    Instruction instruction;
    instruction.operation = operation;
    instruction.destination = destination;
    instruction.sourceCount = static_cast<uint8_t>(sources.size());
    uint32_t index = 0;
    for (const SourceOperand &source : sources)
        instruction.sources[index++] = source;
    instruction.line = from.line;
    instruction.column = from.column;
    instruction.pairWithPrevious = false;
    lowered.push_back(instruction);
}

SourceOperand Replicated(const SourceOperand &source, uint8_t component)
{
    SourceOperand replicated = source;
    for (uint8_t &lane : replicated.swizzle)
        lane = component;
    return replicated;
}

SourceOperand TemporaryComponent(int16_t temporary, uint8_t component)
{
    SourceOperand source;
    source.file = RegisterFile::TEMPORARY;
    source.index = temporary;
    return Replicated(source, component);
}

DestinationOperand TemporaryDestination(int16_t temporary, uint8_t mask)
{
    return DestinationOperand{RegisterFile::TEMPORARY, temporary, mask};
}

// frc: EXP's y is the fraction of its scalar; y straight into the destination, the other components through a
// scratch temporary, y last (the destination may be the source).
AssembleResult Lowering::LowerFraction(const Instruction &instruction)
{
    const DestinationOperand &destination = instruction.destination;
    const SourceOperand &source = instruction.sources[0];
    for (uint8_t component : {0, 2, 3}) {
        uint8_t mask = static_cast<uint8_t>(MASK_X >> component);
        if ((destination.mask & mask) == 0)
            continue;
        int16_t scratch = 0;
        if (Scratch(instruction, &scratch) != AssembleResult::SUCCESS)
            return diagnostic.result;
        Emit(instruction, Operation::EXP, TemporaryDestination(scratch, MASK_Y), {Replicated(source, source.swizzle[component])});
        Emit(instruction, Operation::MOV, DestinationOperand{destination.file, destination.index, mask}, {TemporaryComponent(scratch, 1)});
    }
    if (destination.mask & MASK_Y)
        Emit(instruction, Operation::EXP, DestinationOperand{destination.file, destination.index, MASK_Y}, {Replicated(source, source.swizzle[1])});
    return AssembleResult::SUCCESS;
}

// exp and log: EXP's and LOG's z (2^x and log2 x at the hardware's precision) into every component written.
AssembleResult Lowering::LowerFullPrecision(const Instruction &instruction, Operation operation)
{
    const DestinationOperand &destination = instruction.destination;
    int16_t temporary = destination.index;
    if (destination.file != RegisterFile::TEMPORARY || (destination.mask & MASK_Z) == 0) {
        if (Scratch(instruction, &temporary) != AssembleResult::SUCCESS)
            return diagnostic.result;
    }
    Emit(instruction, operation, TemporaryDestination(temporary, MASK_Z), {instruction.sources[0]});
    bool done = destination.file == RegisterFile::TEMPORARY && temporary == destination.index && destination.mask == MASK_Z;
    if (!done)
        Emit(instruction, Operation::MOV, destination, {TemporaryComponent(temporary, 2)});
    return AssembleResult::SUCCESS;
}

// m4x4 and the like: one dp4 or dp3 per row, the rows in consecutive registers.
AssembleResult Lowering::LowerMatrix(const Instruction &instruction, int rows, Operation dotProduct)
{
    const DestinationOperand &destination = instruction.destination;
    const SourceOperand &vector = instruction.sources[0];
    const SourceOperand &matrix = instruction.sources[1];
    uint8_t allowed = static_cast<uint8_t>((0xF0 >> rows) & MASK_XYZW);
    if ((destination.mask & ~allowed) != 0) {
        return Fail(diagnostic, AssembleResult::INVALID_SWIZZLE, instruction.line, instruction.column, "%s writes %s only",
                    OperationName(instruction.operation), rows == 4 ? "x, y, z and w" : rows == 3 ? "x, y and z" : "x and y");
    }
    bool aliased = destination.file == RegisterFile::TEMPORARY
                   && ((vector.file == RegisterFile::TEMPORARY && vector.index == destination.index)
                       || (matrix.file == RegisterFile::TEMPORARY && matrix.index <= destination.index && destination.index < matrix.index + rows));
    if (aliased) {
        return Fail(diagnostic, AssembleResult::INVALID_REGISTER, instruction.line, instruction.column, "%s cannot write a register it reads",
                    OperationName(instruction.operation));
    }
    if (matrix.file != RegisterFile::CONSTANT && matrix.file != RegisterFile::TEMPORARY) {
        return Fail(diagnostic, AssembleResult::INVALID_REGISTER, instruction.line, instruction.column, "%s's matrix is in constants or temporaries",
                    OperationName(instruction.operation));
    }
    int last = matrix.index + rows - 1;
    if ((matrix.file == RegisterFile::CONSTANT && last > LAST_CONSTANT_REGISTER)
        || (matrix.file == RegisterFile::TEMPORARY && last >= static_cast<int>(TEMPORARY_REGISTERS))) {
        return Fail(diagnostic, AssembleResult::INVALID_REGISTER, instruction.line, instruction.column, "%s's matrix runs past the last register",
                    OperationName(instruction.operation));
    }
    for (int row = 0; row < rows; row++) {
        uint8_t mask = static_cast<uint8_t>(MASK_X >> row);
        if ((destination.mask & mask) == 0)
            continue;
        SourceOperand rowSource = matrix;
        rowSource.index = static_cast<int16_t>(matrix.index + row);
        Emit(instruction, dotProduct, DestinationOperand{destination.file, destination.index, mask}, {vector, rowSource});
    }
    return AssembleResult::SUCCESS;
}

AssembleResult Lowering::Run()
{
    for (const Instruction &instruction : program) {
        bool macro = instruction.operation >= Operation::FRACTION;
        if (macro && instruction.pairWithPrevious) {
            return Fail(diagnostic, AssembleResult::PAIRING_IMPOSSIBLE, instruction.line, instruction.column, "%s is several instructions: it cannot be paired",
                        OperationName(instruction.operation));
        }
        AssembleResult result = AssembleResult::SUCCESS;
        switch (instruction.operation) {
        case Operation::SUB: {
            Instruction add = instruction;
            add.operation = Operation::ADD;
            add.sources[1].negate = !add.sources[1].negate;
            lowered.push_back(add);
            break;
        }
        case Operation::ABS: {
            Instruction maximum = instruction;
            maximum.operation = Operation::MAX;
            maximum.sourceCount = 2;
            maximum.sources[1] = maximum.sources[0];
            maximum.sources[1].negate = !maximum.sources[0].negate;
            lowered.push_back(maximum);
            break;
        }
        case Operation::FRACTION:
            result = LowerFraction(instruction);
            break;
        case Operation::EXPONENT_FULL:
            result = LowerFullPrecision(instruction, Operation::EXP);
            break;
        case Operation::LOGARITHM_FULL:
            result = LowerFullPrecision(instruction, Operation::LOG);
            break;
        case Operation::MATRIX_4X4:
            result = LowerMatrix(instruction, 4, Operation::DP4);
            break;
        case Operation::MATRIX_4X3:
            result = LowerMatrix(instruction, 3, Operation::DP4);
            break;
        case Operation::MATRIX_3X4:
            result = LowerMatrix(instruction, 4, Operation::DP3);
            break;
        case Operation::MATRIX_3X3:
            result = LowerMatrix(instruction, 3, Operation::DP3);
            break;
        case Operation::MATRIX_3X2:
            result = LowerMatrix(instruction, 2, Operation::DP3);
            break;
        default:
            lowered.push_back(instruction);
            break;
        }
        if (result != AssembleResult::SUCCESS)
            return result;
    }
    return AssembleResult::SUCCESS;
}

// --- The hardware's rules for one instruction

const char *FileLetter(RegisterFile file)
{
    return file == RegisterFile::CONSTANT ? "c" : "v";
}

// One constant (one slot, relative or not) and one attribute per instruction.
AssembleResult CheckInstruction(const Instruction &instruction, Diagnostic &diagnostic)
{
    for (RegisterFile file : {RegisterFile::CONSTANT, RegisterFile::ATTRIBUTE}) {
        const SourceOperand *first = nullptr;
        for (uint32_t index = 0; index < instruction.sourceCount; index++) {
            const SourceOperand &source = instruction.sources[index];
            if (source.file != file)
                continue;
            if (first == nullptr) {
                first = &source;
                continue;
            }
            if (source.index != first->index || source.relative != first->relative) {
                bool constant = file == RegisterFile::CONSTANT;
                return Fail(diagnostic, constant ? AssembleResult::TOO_MANY_CONSTANTS : AssembleResult::TOO_MANY_ATTRIBUTES, instruction.line,
                            instruction.column, "%s reads %s%d and %s%d: an instruction reads one %s", OperationName(instruction.operation),
                            FileLetter(file), first->index, FileLetter(file), source.index, constant ? "constant" : "attribute");
            }
        }
    }
    if (IsScalarOperation(instruction.operation) || instruction.operation == Operation::ARL) {
        const uint8_t *swizzle = instruction.sources[0].swizzle;
        if (swizzle[0] != swizzle[1] || swizzle[1] != swizzle[2] || swizzle[2] != swizzle[3]) {
            return Fail(diagnostic, AssembleResult::INVALID_SWIZZLE, instruction.line, instruction.column, "%s reads one component",
                        OperationName(instruction.operation));
        }
    }
    return AssembleResult::SUCCESS;
}

// --- Pairing

// A register an instruction reads or writes, for the dependencies between two instructions.
struct RegisterUse {
    RegisterFile file;
    int16_t index;
};

// What instruction writes: its destination (oPos also as r12, which reads it back).
int WritesOf(const Instruction &instruction, RegisterUse uses[2])
{
    const DestinationOperand &destination = instruction.destination;
    if (destination.file == RegisterFile::NONE)
        return 0;
    uses[0] = {destination.file, destination.index};
    if (destination.file == RegisterFile::OUTPUT && destination.index == OUTPUT_POSITION) {
        uses[1] = {RegisterFile::TEMPORARY, POSITION_TEMPORARY};
        return 2;
    }
    return 1;
}

bool Reads(const Instruction &instruction, const RegisterUse &use)
{
    for (uint32_t index = 0; index < instruction.sourceCount; index++) {
        const SourceOperand &source = instruction.sources[index];
        if (source.file == use.file && source.index == use.index && (use.file == RegisterFile::TEMPORARY))
            return true;
        if (use.file == RegisterFile::ADDRESS && source.relative)
            return true;
    }
    return false;
}

const SourceOperand *ConstantOf(const Instruction &instruction, RegisterFile file)
{
    for (uint32_t index = 0; index < instruction.sourceCount; index++) {
        if (instruction.sources[index].file == file)
            return &instruction.sources[index];
    }
    return nullptr;
}

// Why first and the instruction after it, second, cannot share a slot (null: they can). Paired, both read their sources
// before either writes: a pair the text asks for ('+') means that; one the assembler makes must not change the result.
const char *WhyNotPaired(const Instruction &first, const Instruction &second, bool asked)
{
    bool firstIlu = IsIluOperation(first.operation);
    bool secondIlu = IsIluOperation(second.operation);
    if (firstIlu == secondIlu)
        return firstIlu ? "both are ILU instructions (rcp, rcc, rsq, expp, logp, lit)" : "both are MAC instructions";
    const Instruction &mac = firstIlu ? second : first;
    const Instruction &ilu = firstIlu ? first : second;

    RegisterUse firstWrites[2];
    int firstWriteCount = WritesOf(first, firstWrites);
    for (int index = 0; !asked && index < firstWriteCount; index++) {
        if (Reads(second, firstWrites[index]))
            return "the second reads what the first writes";
    }
    RegisterUse secondWrites[2];
    int secondWriteCount = WritesOf(second, secondWrites);
    for (int a = 0; a < firstWriteCount; a++) {
        for (int b = 0; b < secondWriteCount; b++) {
            if (firstWrites[a].file == secondWrites[b].file && firstWrites[a].index == secondWrites[b].index)
                return "both write the same register";
        }
    }
    for (RegisterFile file : {RegisterFile::CONSTANT, RegisterFile::ATTRIBUTE}) {
        const SourceOperand *macRead = ConstantOf(mac, file);
        const SourceOperand *iluRead = ConstantOf(ilu, file);
        if (macRead != nullptr && iluRead != nullptr && (macRead->index != iluRead->index || macRead->relative != iluRead->relative))
            return file == RegisterFile::CONSTANT ? "they read different constants" : "they read different attributes";
    }
    if (UsesInputC(mac))
        return "the MAC instruction (add, mad) needs the input the ILU instruction reads";
    if (mac.destination.file == RegisterFile::OUTPUT && ilu.destination.file == RegisterFile::OUTPUT)
        return "both write output registers";
    if (ilu.destination.file == RegisterFile::TEMPORARY && ilu.destination.index != 1)
        return "the ILU instruction of a pair can only write r1";
    if (mac.destination.file == RegisterFile::TEMPORARY && mac.destination.index == 1)
        return "the MAC instruction of a pair cannot write r1";
    return nullptr;
}

// A hardware slot: the MAC and the ILU instruction it runs (-1: none), indexes into the lowered program.
struct Slot {
    int mac = -1;
    int ilu = -1;
};

void AddSingle(std::vector<Slot> &slots, const std::vector<Instruction> &lowered, int index)
{
    Slot slot;
    if (IsIluOperation(lowered[index].operation))
        slot.ilu = index;
    else
        slot.mac = index;
    slots.push_back(slot);
}

void AddPair(std::vector<Slot> &slots, const std::vector<Instruction> &lowered, int first, int second)
{
    Slot slot;
    slot.mac = IsIluOperation(lowered[first].operation) ? second : first;
    slot.ilu = IsIluOperation(lowered[first].operation) ? first : second;
    slots.push_back(slot);
}

AssembleResult PairInstructions(const std::vector<Instruction> &lowered, bool pairFreely, std::vector<Slot> &slots, Diagnostic &diagnostic)
{
    int count = static_cast<int>(lowered.size());
    int index = 0;
    while (index < count) {
        const Instruction &current = lowered[index];
        if (current.pairWithPrevious) {
            return Fail(diagnostic, AssembleResult::PAIRING_IMPOSSIBLE, current.line, current.column,
                        "the instruction before is already paired: a slot holds two instructions");
        }
        bool nextWantsPair = index + 1 < count && lowered[index + 1].pairWithPrevious;
        if (nextWantsPair) {
            const Instruction &next = lowered[index + 1];
            const char *reason = WhyNotPaired(current, next, true);
            if (reason != nullptr) {
                return Fail(diagnostic, AssembleResult::PAIRING_IMPOSSIBLE, next.line, next.column, "cannot pair with the instruction before: %s",
                            reason);
            }
            AddPair(slots, lowered, index, index + 1);
            index += 2;
            continue;
        }
        bool nextPairsOnward = index + 2 < count && lowered[index + 2].pairWithPrevious;
        if (pairFreely && index + 1 < count && !nextPairsOnward && WhyNotPaired(current, lowered[index + 1], false) == nullptr) {
            AddPair(slots, lowered, index, index + 1);
            index += 2;
            continue;
        }
        AddSingle(slots, lowered, index);
        index++;
    }
    return AssembleResult::SUCCESS;
}

// --- The viewport transform

// After the program: oPos.xyz = r12.xyz * c-38 with rcc(r12.w) into r1.x in the same slot, then oPos.xyz = r12.xyz *
// r1.x + c-37 (r12 reading oPos as the first slot left it). Every temporary is free once the program has ended.
void AppendViewportTransform(std::vector<Instruction> &lowered, std::vector<Slot> &slots)
{
    SourceOperand position;
    position.file = RegisterFile::TEMPORARY;
    position.index = POSITION_TEMPORARY;
    SourceOperand scale;
    scale.file = RegisterFile::CONSTANT;
    scale.index = VIEWPORT_SCALE_REGISTER;
    SourceOperand offset = scale;
    offset.index = VIEWPORT_OFFSET_REGISTER;
    DestinationOperand positionXyz = {RegisterFile::OUTPUT, OUTPUT_POSITION, MASK_X | MASK_Y | MASK_Z};

    Instruction scaleByViewport;
    scaleByViewport.operation = Operation::MUL;
    scaleByViewport.destination = positionXyz;
    scaleByViewport.sources[0] = position;
    scaleByViewport.sources[1] = scale;
    scaleByViewport.sourceCount = 2;

    Instruction reciprocal;
    reciprocal.operation = Operation::RCC;
    reciprocal.destination = TemporaryDestination(1, MASK_X);
    reciprocal.sources[0] = Replicated(position, 3);
    reciprocal.sourceCount = 1;

    Instruction divideAndOffset;
    divideAndOffset.operation = Operation::MAD;
    divideAndOffset.destination = positionXyz;
    divideAndOffset.sources[0] = position;
    divideAndOffset.sources[1] = TemporaryComponent(1, 0);
    divideAndOffset.sources[2] = offset;
    divideAndOffset.sourceCount = 3;

    int first = static_cast<int>(lowered.size());
    lowered.push_back(scaleByViewport);
    lowered.push_back(reciprocal);
    lowered.push_back(divideAndOffset);
    slots.push_back(Slot{first, first + 1});
    slots.push_back(Slot{first + 2, -1});
}

// --- Clip distances

// After the program, before the viewport transform: o[TEXn].c = r12 . c[clipPlaneRegister + k] for each coordinate of
// each stage in options.clipDistanceStages (stage 3 first, s to q), r12 reading oPos in clip space as the program left it.
void AppendClipDistances(const VertexProgramOptions &options, std::vector<Instruction> &lowered, std::vector<Slot> &slots)
{
    SourceOperand position;
    position.file = RegisterFile::TEMPORARY;
    position.index = POSITION_TEMPORARY;
    int plane = 0;
    for (int stage = OUTPUT_TEXTURES - 1; stage >= 0; stage--) {
        if ((options.clipDistanceStages & (1u << stage)) == 0)
            continue;
        for (int coordinate = 0; coordinate < 4; coordinate++) {
            Instruction distance;
            distance.operation = Operation::DP4;
            distance.destination = {RegisterFile::OUTPUT, static_cast<int16_t>(OUTPUT_TEXTURE_0 + stage), static_cast<uint8_t>(MASK_X >> coordinate)};
            distance.sources[0] = position;
            distance.sources[1].file = RegisterFile::CONSTANT;
            distance.sources[1].index = static_cast<int16_t>(options.clipPlaneRegister + plane++);
            distance.sourceCount = 2;
            int index = static_cast<int>(lowered.size());
            lowered.push_back(distance);
            slots.push_back(Slot{index, -1});
        }
    }
}

// --- Encoding

uint32_t SwizzleBits(const uint8_t swizzle[4])
{
    return (static_cast<uint32_t>(swizzle[0]) << 6) | (static_cast<uint32_t>(swizzle[1]) << 4) | (static_cast<uint32_t>(swizzle[2]) << 2) | swizzle[3];
}

void EncodeInput(gpu::ProgramInstruction &encoded, int input, const SourceOperand &source)
{
    uint32_t multiplexer = MULTIPLEXER_TEMPORARY;
    uint32_t temporary = 0;
    if (source.file == RegisterFile::TEMPORARY) {
        temporary = static_cast<uint32_t>(source.index);
    } else if (source.file == RegisterFile::ATTRIBUTE) {
        multiplexer = MULTIPLEXER_ATTRIBUTE;
        SetField(encoded, ATTRIBUTE_INDEX, static_cast<uint32_t>(source.index));
    } else {
        multiplexer = MULTIPLEXER_CONSTANT;
        SetField(encoded, CONSTANT_INDEX, static_cast<uint32_t>(source.index + CONSTANT_SLOT_OFFSET));
        SetField(encoded, RELATIVE_CONSTANT, source.relative ? 1 : 0);
    }
    uint32_t negate = source.negate ? 1 : 0;
    uint32_t swizzle = SwizzleBits(source.swizzle);
    switch (input) {
    case 0:
        SetField(encoded, A_NEGATE, negate);
        SetField(encoded, A_SWIZZLE, swizzle);
        SetField(encoded, A_TEMPORARY, temporary);
        SetField(encoded, A_MULTIPLEXER, multiplexer);
        break;
    case 1:
        SetField(encoded, B_NEGATE, negate);
        SetField(encoded, B_SWIZZLE, swizzle);
        SetField(encoded, B_TEMPORARY, temporary);
        SetField(encoded, B_MULTIPLEXER, multiplexer);
        break;
    default:
        SetField(encoded, C_NEGATE, negate);
        SetField(encoded, C_SWIZZLE, swizzle);
        SetField(encoded, C_TEMPORARY_HIGH, temporary >> 2);
        SetField(encoded, C_TEMPORARY_LOW, temporary & 3);
        SetField(encoded, C_MULTIPLEXER, multiplexer);
        break;
    }
}

void EncodeOutput(gpu::ProgramInstruction &encoded, const DestinationOperand &destination, bool fromIlu)
{
    SetField(encoded, OUTPUT_MASK, destination.mask);
    SetField(encoded, OUTPUT_ADDRESS, static_cast<uint32_t>(destination.index));
    SetField(encoded, OUTPUT_IS_REGISTER, 1);
    SetField(encoded, OUTPUT_FROM_ILU, fromIlu ? 1 : 0);
}

gpu::ProgramInstruction EncodeSlot(const std::vector<Instruction> &lowered, const Slot &slot)
{
    gpu::ProgramInstruction encoded = {{0, 0, 0, 0}};
    SetField(encoded, A_SWIZZLE, IDENTITY_SWIZZLE);
    SetField(encoded, A_MULTIPLEXER, MULTIPLEXER_ATTRIBUTE);
    SetField(encoded, B_SWIZZLE, IDENTITY_SWIZZLE);
    SetField(encoded, B_MULTIPLEXER, MULTIPLEXER_ATTRIBUTE);
    SetField(encoded, C_SWIZZLE, IDENTITY_SWIZZLE);
    SetField(encoded, C_MULTIPLEXER, MULTIPLEXER_ATTRIBUTE);
    SetField(encoded, OUTPUT_TEMPORARY, NO_TEMPORARY);
    SetField(encoded, OUTPUT_ADDRESS, NO_OUTPUT_ADDRESS);

    if (slot.mac >= 0) {
        const Instruction &mac = lowered[slot.mac];
        SetField(encoded, MAC_OPERATION, MacNumber(mac.operation));
        InputUse inputs = MacInputs(mac.operation);
        for (uint32_t index = 0; index < mac.sourceCount; index++)
            EncodeInput(encoded, inputs.inputs[index], mac.sources[index]);
        if (mac.destination.file == RegisterFile::TEMPORARY) {
            SetField(encoded, OUTPUT_TEMPORARY, static_cast<uint32_t>(mac.destination.index));
            SetField(encoded, MAC_TEMPORARY_MASK, mac.destination.mask);
        } else if (mac.destination.file == RegisterFile::OUTPUT) {
            EncodeOutput(encoded, mac.destination, false);
        }
    }
    if (slot.ilu >= 0) {
        const Instruction &ilu = lowered[slot.ilu];
        SetField(encoded, ILU_OPERATION, IluNumber(ilu.operation));
        EncodeInput(encoded, 2, ilu.sources[0]);
        if (ilu.destination.file == RegisterFile::TEMPORARY) {
            // Paired, the ILU operation writes r1 whatever the field says; the field is the MAC operation's.
            if (slot.mac < 0)
                SetField(encoded, OUTPUT_TEMPORARY, static_cast<uint32_t>(ilu.destination.index));
            SetField(encoded, ILU_TEMPORARY_MASK, ilu.destination.mask);
        } else if (ilu.destination.file == RegisterFile::OUTPUT) {
            EncodeOutput(encoded, ilu.destination, true);
        }
    }
    return encoded;
}

bool WritesPosition(const std::vector<Instruction> &program)
{
    for (const Instruction &instruction : program) {
        if (instruction.destination.file == RegisterFile::OUTPUT && instruction.destination.index == OUTPUT_POSITION)
            return true;
    }
    return false;
}

}  // namespace

AssembleResult GenerateVertexProgram(const std::vector<Instruction> &program, const VertexProgramOptions &options, gpu::ProgramInstruction *instructions,
                                     uint32_t *slotCount, Diagnostic &diagnostic)
{
    *slotCount = 0;
    if (program.empty())
        return Fail(diagnostic, AssembleResult::SYNTAX_ERROR, 0, 0, "the program has no instructions");
    std::vector<Instruction> lowered;
    lowered.reserve(program.size() * 2 + 4);
    Lowering lowering(program, lowered, diagnostic);
    if (lowering.Run() != AssembleResult::SUCCESS)
        return diagnostic.result;
    for (const Instruction &instruction : lowered) {
        if (CheckInstruction(instruction, diagnostic) != AssembleResult::SUCCESS)
            return diagnostic.result;
    }

    std::vector<Slot> slots;
    slots.reserve(lowered.size() + 2);
    if (PairInstructions(lowered, options.pairInstructions, slots, diagnostic) != AssembleResult::SUCCESS)
        return diagnostic.result;
    if (options.clipDistanceStages != 0) {
        if (!options.viewportTransform || (options.clipDistanceStages & ~((1u << OUTPUT_TEXTURES) - 1)) != 0)
            return Fail(diagnostic, AssembleResult::UNSUPPORTED, 0, 0, "clip distances need the viewport transform and stages 0 to 3");
        AppendClipDistances(options, lowered, slots);
    }
    if (options.viewportTransform) {
        if (!WritesPosition(lowered)) {
            return Fail(diagnostic, AssembleResult::POSITION_NOT_WRITTEN, 0, 0,
                        "the program never writes oPos (o[HPOS]); a program that writes screen positions turns viewportTransform off");
        }
        AppendViewportTransform(lowered, slots);
    }
    if (slots.size() > PROGRAM_SLOTS) {
        return Fail(diagnostic, AssembleResult::TOO_MANY_INSTRUCTIONS, 0, 0, "the program needs %u slots%s; the NV2A has %u",
                    static_cast<unsigned>(slots.size()), options.viewportTransform ? " with the viewport transform" : "", PROGRAM_SLOTS);
    }
    for (size_t index = 0; index < slots.size(); index++)
        instructions[index] = EncodeSlot(lowered, slots[index]);
    SetField(instructions[slots.size() - 1], FINAL, 1);
    *slotCount = static_cast<uint32_t>(slots.size());
    return AssembleResult::SUCCESS;
}

}  // namespace xodk::graphics::shader
