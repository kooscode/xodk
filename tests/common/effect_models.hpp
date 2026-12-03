// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Reference models of the GP program's processing (src/audio/dsp/effects.a56), in the DSP's own fixed-point arithmetic,
// so a test can compare the program's output with them word for word: tests/apu_effects_host on the build machine (the
// program on tools/dsp_frame_runner) and tests/apu_effects on a console. Each model takes the parameter words the driver
// writes (src/audio/apu/effect_design.cpp) and keeps its own state between frames, as the program does.

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace tests::effect_models {

inline constexpr int FRAME_SAMPLES = 32;
inline constexpr int MIXBINS = 32;

// A DSP56300 accumulator: 56 bits, here as the value in units of 2^-47 (a2:a1:a0 with a1:a0 as 48 bits).
struct Accumulator {
    int64_t value = 0;
};

// The DSP's words: 24-bit two's complement in the low bits of an int32_t (sign-extended).
[[nodiscard]] int32_t SignExtend(uint32_t word);
[[nodiscard]] Accumulator Load(int32_t word);                         // move x:,a
void Add(Accumulator &accumulator, int32_t word);                     // add x0,a
void MultiplyAdd(Accumulator &accumulator, int32_t first, int32_t second);       // mac x0,y0,a
void MultiplySubtract(Accumulator &accumulator, int32_t first, int32_t second);  // mac -x0,y0,a
[[nodiscard]] Accumulator Multiply(int32_t first, int32_t second);   // mpy x0,y0,a
[[nodiscard]] int32_t Store(const Accumulator &accumulator);          // move a,x: (saturated, truncated)

// One frame of MIXBUF as the program sees it: 32 mixbins of 32 samples.
using Mixbuf = std::array<std::array<int32_t, FRAME_SAMPLES>, MIXBINS>;
// One frame of a stereo signal: left then right.
using StereoFrame = std::array<std::array<int32_t, FRAME_SAMPLES>, 2>;

enum class OutputMode : uint32_t {
    STEREO = 0,
    MONO = 1,
    SURROUND = 2,
};

// The fold of the speaker and HRTF mixbins into the main mix (fold_main_mix).
[[nodiscard]] StereoFrame FoldMainMix(const Mixbuf &mixbuf, OutputMode mode, int32_t centreGain, int32_t lowFrequencyGain, int32_t rearGain);

// main += 2 gain x chain (chain_mix: a Q2.22 gain applied with two macs).
void MixChain(StereoFrame &main, const StereoFrame &chain, int32_t gain);

// main x the output gain (the gain divided by 16 as a fraction): multiplied, shifted left 4 bits, saturated.
void ApplyOutputGain(StereoFrame &main, int32_t gainWord);

// A delay line as the program's DMA makes it: every sample written, read back delay samples later (zero before).
class DelayLine {
public:
    void Write(int32_t value);
    [[nodiscard]] int32_t Read(int64_t time) const;
    [[nodiscard]] int64_t Time() const;

private:
    std::vector<int32_t> written;
};

// The reverb (reverb.a56) from its parameter words (REVERB_PARAMETER_WORDS) and first state (REVERB_STATE_WORDS, for the
// rings' sizes). Process replaces frame (the reverb bus) with the reverb's output, as the routine does WORK.
class Reverb {
public:
    Reverb(const uint32_t *parameters, const uint32_t *state);
    void Process(StereoFrame &frame);

private:
    std::vector<int32_t> parameters;
    int32_t tapDelays[5];
    int32_t diffuserDelays[4];
    int32_t lineDelays[8];
    int32_t inputFilter = 0;
    int32_t lineFilters[8] = {};
    DelayLine preDelay;
    DelayLine diffusers[4];
    DelayLine lines[8];
    int64_t time = 0;
};

// The other effects (effect_routines.a56), each from its parameter words and first state words as the driver writes
// them (and, for the modulated delay, its rings' size); Process changes a frame in place, as the routine does WORK.
class Effect {
public:
    virtual ~Effect() = default;
    virtual void Process(StereoFrame &frame) = 0;
};

class Echo : public Effect {
public:
    Echo(const uint32_t *parameters, const uint32_t *state);
    void Process(StereoFrame &frame) override;

private:
    int32_t dry;
    int32_t wet;
    int32_t feedbackSame;
    int32_t feedbackCross;
    int32_t delays[2];
    DelayLine lines[2];
    int64_t time = 0;
};

class ModulatedDelay : public Effect {
public:
    ModulatedDelay(const uint32_t *parameters, uint32_t ringWords);
    void Process(StereoFrame &frame) override;

private:
    std::vector<int32_t> words;
    std::vector<int32_t> rings[2];
    uint32_t positions[2] = {};
    int32_t phase = 0;
};

class Compressor : public Effect {
public:
    Compressor(const uint32_t *parameters, const uint32_t *state);
    void Process(StereoFrame &frame) override;

private:
    std::vector<int32_t> words;
    int32_t envelope = 0;
    int32_t gain;
    StereoFrame delayed{};
};

// A direct form I biquad over one side's frame (run_biquad), coefficients / 8.
struct BiquadState {
    int32_t x1 = 0;
    int32_t x2 = 0;
    int32_t y1 = 0;
    int32_t y2 = 0;
};

void RunBiquad(std::array<int32_t, FRAME_SAMPLES> &side, BiquadState &state, const int32_t *coefficients);

class Distortion : public Effect {
public:
    explicit Distortion(const uint32_t *parameters);
    void Process(StereoFrame &frame) override;

private:
    std::vector<int32_t> words;
    int32_t lowPass[2] = {};
    BiquadState bandPass[2];
};

class Equalizer : public Effect {
public:
    explicit Equalizer(const uint32_t *parameters);
    void Process(StereoFrame &frame) override;

private:
    std::vector<int32_t> words;
    BiquadState sides[2];
};

class Gargle : public Effect {
public:
    explicit Gargle(const uint32_t *parameters);
    void Process(StereoFrame &frame) override;

private:
    int32_t step;
    int32_t square;
    int32_t phase = 0;
};

}  // namespace tests::effect_models
