// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 Ryzee119
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the APU driver's files share: register access, the memory the voice processor reads, the voices it plays, and
// the helpers for formats and buffer entries. The driver is <xodk/audio/apu.hpp>'s implementation.

#pragma once

#include "audio/apu/registers.h"

#include <cstdint>
#include <initializer_list>
#include <xodk/audio/apu.hpp>
#include "runtime/kernel/kernel.h"
#include <utility>

namespace xodk::audio::apu {

// --- Registers

inline void WriteRegister(uint32_t offset, uint32_t value)
{
    *reinterpret_cast<volatile uint32_t *>(APU_REGISTERS + offset) = value;
}

[[nodiscard]] inline uint32_t ReadRegister(uint32_t offset)
{
    return *reinterpret_cast<volatile uint32_t *>(APU_REGISTERS + offset);
}

// A voice processor PIO method.
inline void WriteMethod(uint32_t method, uint32_t value)
{
    WriteRegister(VOICE_PROCESSOR + method, value);
}

// value placed in the bit field mask covers.
[[nodiscard]] constexpr uint32_t Field(uint32_t mask, uint32_t value)
{
    return (value << __builtin_ctz(mask)) & mask;
}

// Waits until the PIO FIFO has room for count words (at most PIO_FIFO_WORDS). False when it has none after 50 ms: the
// front end takes no methods (halted, or at a trap nobody releases), the debug output has its state, and the caller
// writes nothing.
[[nodiscard]] bool WaitForPio(uint32_t count);

// Holds DISPATCH_LEVEL for a PIO sequence or a change to the driver's shared tables. A voice's methods go through a
// "current voice" register and its lock, so a thread or the DPC writing between them would put one voice's settings on
// another; raising the IRQL keeps the sequence whole (the console has one processor). Sections may nest.
class PioSection {
public:
    PioSection()
        : previous(KeRaiseIrqlToDpcLevel())
    {
    }

    PioSection(const PioSection &) = delete;
    PioSection &operator=(const PioSection &) = delete;

    ~PioSection()
    {
        KfLowerIrql(previous);
    }

private:
    KIRQL previous;
};

// --- The GP DSP's memory, through its window: one 24-bit word in each 32-bit access. Only while
// the GP runs: an access while it is held in reset can hang the console.

inline void WriteGpX(uint32_t address, uint32_t value)
{
    WriteRegister(GLOBAL_PROCESSOR + GP_X_MEMORY + address * 4, value & 0xFFFFFF);
}

[[nodiscard]] inline uint32_t ReadGpX(uint32_t address)
{
    return ReadRegister(GLOBAL_PROCESSOR + GP_X_MEMORY + address * 4) & 0xFFFFFF;
}

inline void WriteGpY(uint32_t address, uint32_t value)
{
    WriteRegister(GLOBAL_PROCESSOR + GP_Y_MEMORY + address * 4, value & 0xFFFFFF);
}

// --- Scratch memory (scratch.cpp): system memory the GP reaches by DMA through its page table, a page an entry.
// Offset 0 holds the GP's program (the two pages its boot loader reads); the effects' delay lines get the rest.

// Allocates the page table and the program's two pages (zeroed; WriteScratch fills them); false when there is no
// memory.
[[nodiscard]] bool StartScratch();

// Frees the table and every page. Only with the GP stopped.
void StopScratch();

// Allocates bytes (rounded up to pages) of zeroed scratch memory; returns its offset, or 0 when there is no memory.
[[nodiscard]] uint32_t AllocateScratch(uint32_t bytes);

// Gives back a range AllocateScratch returned (once the GP no longer uses it).
void FreeScratch(uint32_t offset, uint32_t bytes);

// Copies bytes between scratch memory at offset and the CPU's memory (a test's input and capture).
void WriteScratch(uint32_t offset, const void *data, uint32_t bytes);
void ReadScratch(uint32_t offset, void *data, uint32_t bytes);

// --- Effects (effects.cpp)

// After the GP's program started: waits until it runs, then gives it the configuration (the speaker mode). Returns
// whether it runs; without it the effects calls return UNSUPPORTED (the sound still plays: the program's start-up
// takes place before its first frame).
bool StartEffects();

// Before the APU stops: forgets the effects (their scratch memory goes with StopScratch).
void StopEffects();

// A voice sends to submix (0-3): its chain runs from then on, effects or not. UNSUPPORTED without the program.
[[nodiscard]] Result FeedSubmix(uint32_t submix);

// The first (left) mixbin of a send (the Send's value: 0 the reverb, 1-4 the submixes).
[[nodiscard]] uint32_t SendMixbin(uint32_t send);

// --- Memory and voices

// The voice processor's voices (MAX_VOICES), and the notifiers it writes.
extern volatile HardwareVoice *hardwareVoices;
extern volatile Notifier *notifiers;

// The voices started, by hardware voice, for the DPC; and the free hardware voices (a set bit is free).
extern Voice *startedVoices[MAX_VOICES];
extern uint32_t freeVoices[MAX_VOICES / 32];

// The notifier of a voice's segment list (0 A, 1 B).
[[nodiscard]] inline uint32_t NotifierOf(uint32_t voiceIndex, uint32_t list)
{
    return FIRST_VOICE_NOTIFIER + voiceIndex * NOTIFIERS_PER_VOICE + list;
}

// Writes the whole shadow configuration of voice to the voice processor.
void WriteVoiceConfiguration(const Voice &voice);

// Locks voice in the voice processor, writes one or more configuration methods, and unlocks it.
void WriteVoiceMethods(const Voice &voice, std::initializer_list<std::pair<uint32_t, uint32_t>> methods);

// --- Formats

// The container and sample size field values of a format.
[[nodiscard]] uint32_t ContainerSizeOf(const Format &format);
[[nodiscard]] uint32_t SampleSizeOf(const Format &format);

// A block is one sample of each channel (36 bytes a channel for ADPCM).
[[nodiscard]] uint32_t BytesToBlocks(const Format &format, uint32_t bytes);
[[nodiscard]] uint32_t BlocksToBytes(const Format &format, uint32_t blocks);

// The samples (of each channel) bytes hold: one a block, 64 a block for ADPCM. The voice processor counts a buffer's
// offsets (current, loop, end) and a segment's length in samples, for ADPCM as for PCM.
[[nodiscard]] uint32_t BytesToSamples(const Format &format, uint32_t bytes);

// --- Buffer entries (the voice processor's scatter-gather entries for static buffers, a page each)

// Frees count entries from first on.
void FreeBufferEntries(uint32_t first, uint32_t count);

// Locks or unlocks the pages of a buffer the voice processor reads.
void LockBuffer(const Buffer &buffer);
void UnlockBuffer(const Buffer &buffer);

}  // namespace xodk::audio::apu
