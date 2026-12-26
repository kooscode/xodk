// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Vertex program objects and the microcode cache (state/vertex_program.h): the bound object, objects by name, and the
// programs compiled from text, kept per text while an object uses them, so loading text again (a title that loads its
// programs each level, or the same program into several objects) does not assemble it again.

#include "engines/opengl/state/vertex_program.h"

#include <cstring>
#include <xodk/debug/output.hpp>

namespace xodk::graphics::gl {

namespace {

// The programs compiled from each text, while any object holds them.
std::unordered_map<std::string, std::weak_ptr<const CompiledVertexProgram>> compiledPrograms;
// The serial the next compiled program gets.
uint64_t nextSerial = 1;

// Drops the cache's entries whose programs are gone.
void ForgetUnusedPrograms()
{
    for (auto entry = compiledPrograms.begin(); entry != compiledPrograms.end();) {
        if (entry->second.expired())
            entry = compiledPrograms.erase(entry);
        else
            ++entry;
    }
}

}  // namespace

// --- Objects

VertexProgramObject &BoundVertexProgram(VertexProgramState &state)
{
    return state.boundObject != nullptr ? *state.boundObject : state.defaultObject;
}

const VertexProgramObject &BoundVertexProgram(const VertexProgramState &state)
{
    return state.boundObject != nullptr ? *state.boundObject : state.defaultObject;
}

VertexProgramObject *FindVertexProgram(VertexProgramState &state, GLuint name, bool make)
{
    if (name == 0)
        return &state.defaultObject;
    auto found = state.objects.find(name);
    if (found != state.objects.end() && found->second)
        return found->second.get();
    if (!make)
        return nullptr;
    std::unique_ptr<VertexProgramObject> &slot = state.objects[name];
    slot = std::make_unique<VertexProgramObject>();
    return slot.get();
}

// --- Compiling

std::shared_ptr<const CompiledVertexProgram> CompileVertexProgram(std::string_view text, shader::Diagnostic &diagnostic)
{
    std::string key(text);
    auto cached = compiledPrograms.find(key);
    if (cached != compiledPrograms.end()) {
        if (std::shared_ptr<const CompiledVertexProgram> program = cached->second.lock())
            return program;
    }
    // The assembler's program is large (its microcode, parameters and names): it lives on the heap for the assembly.
    auto assembled = std::make_unique<shader::VertexProgram>();
    if (assembled->Assemble(text) != shader::AssembleResult::SUCCESS) {
        diagnostic = assembled->GetDiagnostic();
        return nullptr;
    }
    auto compiled = std::make_shared<CompiledVertexProgram>();
    compiled->serial = nextSerial++;
    compiled->slotCount = assembled->GetSlotCount();
    std::memcpy(compiled->instructions.data(), assembled->GetInstructions(), compiled->slotCount * sizeof(gpu::ProgramInstruction));
    compiled->parameters = assembled->GetParameters();
    compiled->information = assembled->GetInformation();
    compiled->readsEnvironment = !text.starts_with("!!ARBvp1.0");
    compiled->kind = compiled->readsEnvironment ? 1 : 0;
    ForgetUnusedPrograms();
    compiledPrograms[key] = compiled;
    return compiled;
}

const CompiledVertexProgram *ClipPlaneVariant(const VertexProgramObject &object, uint8_t stages)
{
    const CompiledVertexProgram *program = object.compiled.get();
    if (program == nullptr || stages == 0 || stages >= program->clipPlaneVariants.size())
        return program;
    if (const CompiledVertexProgram *variant = program->clipPlaneVariants[stages].get())
        return variant;
    if ((program->unusableClipPlaneVariants & (1u << stages)) != 0)
        return program;
    auto assembled = std::make_unique<shader::VertexProgram>();
    shader::VertexProgramOptions options;
    options.clipDistanceStages = stages;
    bool arb = !program->readsEnvironment && !program->information.positionInvariant;
    if (!arb || assembled->Assemble(object.text, options) != shader::AssembleResult::SUCCESS) {
        program->unusableClipPlaneVariants = static_cast<uint16_t>(program->unusableClipPlaneVariants | (1u << stages));
        debug::output::Print("OpenGL: clip planes do not clip this vertex program's draws (%s)\n",
                             arb ? assembled->GetDiagnostic().message : "only ARB programs without ARB_position_invariant get them");
        return program;
    }
    auto variant = std::make_shared<CompiledVertexProgram>();
    variant->serial = nextSerial++;
    variant->slotCount = assembled->GetSlotCount();
    std::memcpy(variant->instructions.data(), assembled->GetInstructions(), variant->slotCount * sizeof(gpu::ProgramInstruction));
    variant->parameters = assembled->GetParameters();
    variant->information = assembled->GetInformation();
    variant->kind = 2;
    program->clipPlaneVariants[stages] = variant;
    return variant.get();
}

std::shared_ptr<const CompiledVertexProgram> ProgramFromMicrocode(const uint32_t *words, size_t count)
{
    if (words == nullptr || count == 0 || count % 4 != 0 || count / 4 > shader::PROGRAM_SLOTS)
        return nullptr;
    auto compiled = std::make_shared<CompiledVertexProgram>();
    compiled->serial = nextSerial++;
    compiled->slotCount = static_cast<uint32_t>(count / 4);
    std::memcpy(compiled->instructions.data(), words, count * sizeof(uint32_t));
    compiled->information.instructions = static_cast<uint16_t>(compiled->slotCount);
    compiled->readsEnvironment = true;
    compiled->kind = 1;
    return compiled;
}

}  // namespace xodk::graphics::gl
