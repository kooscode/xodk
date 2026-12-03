// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the GP program needs for each effect, worked out on the CPU: the memory an effect takes (parameter words in the
// configuration, state words in X, delay rings in Y, delay lines in scratch memory), its parameters as the DSP's
// fixed-point words, and its state's first contents (the DMA command blocks of its delay lines). Plain code with no
// hardware access, so tests/apu_effects_host compiles it on the build machine. The formats are the ones
// src/audio/dsp/effects.a56 documents.

#pragma once

#include <cstdint>
#include <xodk/audio/effects.hpp>

namespace xodk::audio::apu::design {

inline constexpr float SAMPLE_RATE = 48000.0f;
inline constexpr uint32_t FRAME_SAMPLES = 32;

// The memory an effect takes, and its cost.
struct Layout {
    uint32_t routine;          // its routine's P address (ROUTINE_EFFECT_...)
    uint32_t parameterWords;   // in the configuration
    uint32_t stateWords;       // in X (X_POOL)
    uint32_t ringWords;        // each Y delay ring (a power of two, aligned to its size); 0: none
    uint32_t ringCount;
    uint32_t scratchBytes;     // its delay lines in scratch memory; 0: none
    uint32_t cycles;           // DSP instruction cycles a frame (tools/dsp_frame_runner)
};

// Where an effect's memory was placed.
struct Placement {
    uint32_t parameters;  // X address of its block in LIVE (the host writes the same offset in STAGING)
    uint32_t state;       // X address
    uint32_t rings;       // Y address of its first ring (the rings follow each other)
    uint32_t scratch;     // scratch byte offset
};

// The memory parameters needs; false when the type has no DSP routine.
[[nodiscard]] bool LayoutOf(const EffectParameters &parameters, Layout *layout);

// Whether parameters still fit an effect placed with layout (a longer echo needs a bigger delay line).
[[nodiscard]] bool Fits(const EffectParameters &parameters, const Layout &layout);

// The parameter words (layout.parameterWords of them) and the state's first words (layout.stateWords; the rest of the
// state, the rings and the scratch lines start at zero).
void EncodeParameters(const EffectParameters &parameters, const Layout &layout, const Placement &placement, uint32_t *words);
void EncodeState(const EffectParameters &parameters, const Layout &layout, const Placement &placement, uint32_t *words);

// The same for the reverb (false when the program has none).
[[nodiscard]] bool LayoutOfReverb(Layout *layout);
void EncodeReverbParameters(const I3DL2Reverb &reverb, const Placement &placement, uint32_t *words);
void EncodeReverbState(const Placement &placement, uint32_t *words);

// The DSP's word for a gain (0 to 2) in Q2.22, and for a fraction (-1 to 1).
[[nodiscard]] uint32_t GainWord(float gain);

// The program's output gain word for a gain in decibels: the linear gain divided by 16, as a fraction (0 to 16).
[[nodiscard]] uint32_t OutputGainWord(float decibels);
[[nodiscard]] uint32_t FractionWord(float value);

// The cost of the program's own work in a frame (the folds, the copies, the output), without effects.
[[nodiscard]] uint32_t FrameworkCycles(uint32_t submixChainsRunning, bool reverbBus, bool masterChainRunning);

}  // namespace xodk::audio::apu::design
