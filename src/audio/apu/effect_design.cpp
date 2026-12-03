// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The effects' layouts and fixed-point parameters for the GP program (effect_design.hpp). The cycle counts are per
// frame of 32 samples: the frame runner's (tools/dsp_frame_runner, tests/apu_effects_host), or a console's where it
// measured more (tests/apu_effects "costs", the 1.6, 2026-11-28, to about 470 cycles).

#include "audio/apu/effect_design.hpp"

#include "audio/dsp/effects_symbols.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace xodk::audio::apu::design {

namespace {

namespace gp = xodk::audio::apu::gp;

// The program's own cost: the frame with every chain off (console 1613, runner 1260), a submix chain that runs, the
// reverb bus's fill, the master chain's copies (runner).
constexpr uint32_t FRAMEWORK_CYCLES = 1620;
constexpr uint32_t SUBMIX_CHAIN_CYCLES = 524;
constexpr uint32_t REVERB_BUS_CYCLES = 140;
constexpr uint32_t MASTER_CHAIN_CYCLES = 300;
// The effects. The ones with delay lines in scratch cost a console far more than the runner counts (reverb 26 250 with
// its bus, runner 14 195; echo 2 812 on the master chain, runner 1 221): their DMA runs beside the program's work.
// Chorus and flanger (7 500 on the master chain, runner 6 191) and distortion (4 687, runner 3 785) also measured more;
// the compressor (1 406), equalizer (2 344) and gargle (1 406) matched the runner within the measurement's step.
constexpr uint32_t REVERB_CYCLES = 26100;
constexpr uint32_t ECHO_CYCLES = 2500;
constexpr uint32_t MODULATION_CYCLES = 7200;
constexpr uint32_t COMPRESSOR_CYCLES = 1100;
constexpr uint32_t DISTORTION_CYCLES = 4400;
constexpr uint32_t EQUALIZER_CYCLES = 2190;
constexpr uint32_t GARGLE_CYCLES = 1100;

int32_t RoundToInteger(float value)
{
    return static_cast<int32_t>(std::lround(value));
}

// A level in millibels as a linear gain.
float GainOfMillibels(float millibels)
{
    return std::pow(10.0f, millibels / 2000.0f);
}

// The pole p of the one-pole low-pass s = p s + (1 - p) x whose gain at frequency (Hz) is ratio (< 1) of its gain at
// 0 Hz: (1 - p)^2 = ratio^2 (1 - 2 p cos w + p^2), the root below 1. 0 for a ratio of 1 or more (no filtering).
float LowPassPole(float ratio, float frequency)
{
    if (ratio >= 0.9999f)
        return 0.0f;
    ratio = std::max(ratio, 0.0001f);
    float cosine = std::cos(2.0f * std::numbers::pi_v<float> * std::clamp(frequency, 20.0f, SAMPLE_RATE / 2.0f - 1.0f) / SAMPLE_RATE);
    float square = ratio * ratio;
    float a = 1.0f - square;
    float b = 1.0f - square * cosine;
    float root = std::sqrt(std::max(b * b - a * a, 0.0f));
    return std::clamp((b - root) / a, 0.0f, 0.9999f);
}

// A delay line's ring in scratch memory: its base in the effect's scratch, and its size in bytes.
struct Ring {
    uint32_t base;
    uint32_t bytes;
};

// The ring that holds delays of up to samples: room for samples and a frame, in whole frames.
uint32_t RingBytes(uint32_t samples)
{
    uint32_t frames = (samples + 2 * FRAME_SAMPLES - 1) / FRAME_SAMPLES;
    return frames * FRAME_SAMPLES * 4;
}

// A read distance (LINE_...): the ring's size + a frame - the delay, in bytes; the delay is kept to 32 .. size / 4.
uint32_t ReadDistance(uint32_t ringBytes, int32_t delaySamples)
{
    int32_t delay = std::clamp(delaySamples, static_cast<int32_t>(FRAME_SAMPLES), static_cast<int32_t>(ringBytes / 4));
    return ringBytes + gp::LINE_FRAME_BYTES - 4 * static_cast<uint32_t>(delay);
}

// Writes a delay line's state (LINE_WORDS at words): its two DMA blocks for its buffer at bufferAddress and ring.
void EncodeLine(uint32_t *words, uint32_t bufferAddress, const Ring &ring)
{
    const uint32_t controls[2] = {gp::LINE_WRITE_CONTROL, gp::LINE_READ_CONTROL};
    for (uint32_t block = 0; block < 2; block++) {
        uint32_t *command = words + (block == 0 ? gp::LINE_WRITE_BLOCK : gp::LINE_READ_BLOCK);
        command[1] = controls[block];
        command[2] = FRAME_SAMPLES;
        command[3] = bufferAddress;
        command[5] = ring.base;
        command[6] = ring.bytes - 1;
    }
    words[gp::LINE_SIZE] = ring.bytes;
}

// --- The other effects (src/audio/dsp/effect_routines.a56)

constexpr uint32_t ECHO_MINIMUM_RING_SAMPLES = 24000;
constexpr uint32_t CHORUS_RING_WORDS = 1024;
constexpr uint32_t FLANGER_RING_WORDS = 512;

// An echo delay in milliseconds as samples (at least a frame).
uint32_t EchoDelay(float milliseconds)
{
    return static_cast<uint32_t>(std::max(RoundToInteger(std::clamp(milliseconds, 1.0f, 2000.0f) * SAMPLE_RATE / 1000.0f), 32));
}

// A level in decibels as the compressor's log2 / 32.
float LogOfDecibels(float decibels)
{
    return decibels / 6.0206f / 32.0f;
}

// A biquad's coefficients, normalised (a0 = 1).
struct Biquad {
    float b0;
    float b1;
    float b2;
    float a1;
    float a2;
};

// The band-pass of the Audio EQ Cookbook (R. Bristow-Johnson), 0 dB at its centre.
Biquad BandPass(float centre, float quality)
{
    float omega = 2.0f * std::numbers::pi_v<float> * centre / SAMPLE_RATE;
    float alpha = std::sin(omega) / (2.0f * std::max(quality, 0.05f));
    float a0 = 1.0f + alpha;
    return Biquad{alpha / a0, 0.0f, -alpha / a0, -2.0f * std::cos(omega) / a0, (1.0f - alpha) / a0};
}

// The cookbook's peaking equalizer, its bandwidth in octaves (semitones / 12).
Biquad Peaking(float centre, float semitones, float decibels)
{
    float amplitude = std::pow(10.0f, decibels / 40.0f);
    float omega = 2.0f * std::numbers::pi_v<float> * std::min(centre, SAMPLE_RATE * 0.45f) / SAMPLE_RATE;
    float sine = std::sin(omega);
    float alpha = sine * std::sinh(std::log(2.0f) / 2.0f * semitones / 12.0f * omega / sine);
    float a0 = 1.0f + alpha / amplitude;
    return Biquad{(1.0f + alpha * amplitude) / a0, -2.0f * std::cos(omega) / a0, (1.0f - alpha * amplitude) / a0, -2.0f * std::cos(omega) / a0,
                  (1.0f - alpha / amplitude) / a0};
}

// The biquad's five words, each coefficient / 8 (run_biquad scales the sum back).
void EncodeBiquad(const Biquad &biquad, uint32_t *words)
{
    const float coefficients[5] = {biquad.b0, biquad.b1, biquad.b2, biquad.a1, biquad.a2};
    for (int index = 0; index < 5; index++)
        words[index] = FractionWord(coefficients[index] / 8.0f);
}

// --- The reverb (src/audio/dsp/reverb.a56)

// The diffusers' and the network lines' delays (samples; the lines' at full density), the early reflections' tap
// offsets after the reflections delay and their weights, the network's level.
constexpr int32_t DIFFUSER_DELAYS[gp::REVERB_DIFFUSERS] = {142, 107, 379, 277};
constexpr int32_t LINE_DELAYS[gp::REVERB_LINES] = {1433, 1601, 1867, 2053, 2251, 2399, 2617, 2797};
constexpr int32_t REFLECTION_OFFSETS[4] = {0, 211, 433, 617};
constexpr float REFLECTION_WEIGHTS[4] = {1.0f, 0.84f, 0.71f, 0.6f};
constexpr float LATE_LEVEL = 1.0f;
constexpr float MAXIMUM_DIFFUSION = 0.7f;
// The pre-delay holds the longest reflections delay and reverb delay, and the last reflection's offset.
constexpr uint32_t PRE_DELAY_SAMPLES = 14400 + 4800 + 617;

// The reverb's rings, in its scratch memory: the pre-delay, the diffusers, the lines.
struct ReverbRings {
    Ring preDelay;
    Ring diffusers[gp::REVERB_DIFFUSERS];
    Ring lines[gp::REVERB_LINES];
    uint32_t bytes;
};

// A network line's delay: shorter at a lower density (half at 0 %).
uint32_t ReverbLineDelay(const I3DL2Reverb &reverb, uint32_t line)
{
    float size = 0.5f + 0.5f * std::clamp(reverb.density, 0.0f, 100.0f) / 100.0f;
    return static_cast<uint32_t>(RoundToInteger(static_cast<float>(LINE_DELAYS[line]) * size));
}

ReverbRings ReverbRingsAt(uint32_t scratch)
{
    ReverbRings rings{};
    uint32_t offset = scratch;
    rings.preDelay = Ring{offset, RingBytes(PRE_DELAY_SAMPLES)};
    offset += rings.preDelay.bytes;
    for (uint32_t index = 0; index < gp::REVERB_DIFFUSERS; index++) {
        rings.diffusers[index] = Ring{offset, RingBytes(static_cast<uint32_t>(DIFFUSER_DELAYS[index]))};
        offset += rings.diffusers[index].bytes;
    }
    for (uint32_t index = 0; index < gp::REVERB_LINES; index++) {
        rings.lines[index] = Ring{offset, RingBytes(static_cast<uint32_t>(LINE_DELAYS[index]))};
        offset += rings.lines[index].bytes;
    }
    rings.bytes = offset - scratch;
    return rings;
}

}  // namespace

uint32_t GainWord(float gain)
{
    int32_t word = RoundToInteger(std::clamp(gain, 0.0f, 2.0f) * 4194304.0f);
    return static_cast<uint32_t>(std::min(word, 0x7FFFFF));
}

uint32_t OutputGainWord(float decibels)
{
    if (decibels < -96.0f)
        return 0;
    float gain = std::pow(10.0f, std::min(decibels, 24.0f) / 20.0f);
    int32_t word = RoundToInteger(gain / 16.0f * 8388608.0f);
    return static_cast<uint32_t>(std::clamp(word, 0, 0x7FFFFF));
}

uint32_t FractionWord(float value)
{
    int32_t word = RoundToInteger(std::clamp(value, -1.0f, 1.0f) * 8388608.0f);
    word = std::clamp(word, -0x800000, 0x7FFFFF);
    return static_cast<uint32_t>(word) & 0xFFFFFF;
}

uint32_t FrameworkCycles(uint32_t submixChainsRunning, bool reverbBus, bool masterChainRunning)
{
    return FRAMEWORK_CYCLES + submixChainsRunning * SUBMIX_CHAIN_CYCLES + (reverbBus ? REVERB_BUS_CYCLES : 0)
           + (masterChainRunning ? MASTER_CHAIN_CYCLES : 0);
}

bool LayoutOf(const EffectParameters &parameters, Layout *layout)
{
    switch (parameters.type) {
    case EffectType::ECHO: {
        // Each side's ring holds the longer delay, and at least half a second (so small changes keep the line).
        uint32_t samples = std::max({EchoDelay(parameters.echo.leftDelay), EchoDelay(parameters.echo.rightDelay), ECHO_MINIMUM_RING_SAMPLES});
        *layout = Layout{gp::ROUTINE_EFFECT_ECHO, gp::ECHO_PARAMETER_WORDS, gp::ECHO_STATE_WORDS, 0, 0, 2 * RingBytes(samples), ECHO_CYCLES};
        return true;
    }
    case EffectType::CHORUS:
        *layout = Layout{gp::ROUTINE_EFFECT_MODULATED_DELAY, gp::MODULATION_PARAMETER_WORDS, gp::MODULATION_STATE_WORDS, CHORUS_RING_WORDS, 2, 0,
                         MODULATION_CYCLES};
        return true;
    case EffectType::FLANGER:
        *layout = Layout{gp::ROUTINE_EFFECT_MODULATED_DELAY, gp::MODULATION_PARAMETER_WORDS, gp::MODULATION_STATE_WORDS, FLANGER_RING_WORDS, 2, 0,
                         MODULATION_CYCLES};
        return true;
    case EffectType::COMPRESSOR:
        *layout = Layout{gp::ROUTINE_EFFECT_COMPRESSOR, gp::COMPRESSOR_PARAMETER_WORDS, gp::COMPRESSOR_STATE_WORDS, 0, 0, 0, COMPRESSOR_CYCLES};
        return true;
    case EffectType::DISTORTION:
        *layout = Layout{gp::ROUTINE_EFFECT_DISTORTION, gp::DISTORTION_PARAMETER_WORDS, gp::DISTORTION_STATE_WORDS, 0, 0, 0, DISTORTION_CYCLES};
        return true;
    case EffectType::PARAMETRIC_EQUALIZER:
        *layout = Layout{gp::ROUTINE_EFFECT_PARAMETRIC_EQUALIZER, gp::EQUALIZER_PARAMETER_WORDS, gp::EQUALIZER_STATE_WORDS, 0, 0, 0, EQUALIZER_CYCLES};
        return true;
    case EffectType::GARGLE:
        *layout = Layout{gp::ROUTINE_EFFECT_GARGLE, gp::GARGLE_PARAMETER_WORDS, gp::GARGLE_STATE_WORDS, 0, 0, 0, GARGLE_CYCLES};
        return true;
    }
    return false;
}

bool Fits(const EffectParameters &parameters, const Layout &layout)
{
    if (parameters.type != EffectType::ECHO)
        return true;
    uint32_t ringSamples = layout.scratchBytes / 2 / 4;
    return EchoDelay(parameters.echo.leftDelay) <= ringSamples && EchoDelay(parameters.echo.rightDelay) <= ringSamples;
}

void EncodeParameters(const EffectParameters &parameters, const Layout &layout, const Placement &, uint32_t *words)
{
    switch (parameters.type) {
    case EffectType::ECHO: {
        const EchoParameters &echo = parameters.echo;
        float wet = std::clamp(echo.wetDryMix, 0.0f, 100.0f) / 100.0f;
        float feedback = std::clamp(echo.feedback, 0.0f, 100.0f) / 100.0f;
        uint32_t ringBytes = layout.scratchBytes / 2;
        words[gp::ECHO_PARAMETER_DRY] = FractionWord(1.0f - wet);
        words[gp::ECHO_PARAMETER_WET] = FractionWord(wet);
        words[gp::ECHO_PARAMETER_FEEDBACK_SAME] = FractionWord(echo.panDelay ? 0.0f : feedback);
        words[gp::ECHO_PARAMETER_FEEDBACK_CROSS] = FractionWord(echo.panDelay ? feedback : 0.0f);
        words[gp::ECHO_PARAMETER_DISTANCE_LEFT] = ReadDistance(ringBytes, static_cast<int32_t>(EchoDelay(echo.leftDelay)));
        words[gp::ECHO_PARAMETER_DISTANCE_RIGHT] = ReadDistance(ringBytes, static_cast<int32_t>(EchoDelay(echo.rightDelay)));
        break;
    }
    case EffectType::CHORUS:
    case EffectType::FLANGER: {
        // The flanger's parameters have the chorus's shape.
        const ChorusParameters &chorus = parameters.type == EffectType::CHORUS ? parameters.chorus
                                                                                : reinterpret_cast<const ChorusParameters &>(parameters.flanger);
        float maximumDelay = parameters.type == EffectType::CHORUS ? 20.0f : 4.0f;
        float ring = static_cast<float>(layout.ringWords);
        float wet = std::clamp(chorus.wetDryMix, 0.0f, 100.0f) / 100.0f;
        // The sweep: delay (1 + depth x value); kept inside the ring, at least a sample.
        float centre = std::clamp(chorus.delay, 0.0f, maximumDelay) * SAMPLE_RATE / 1000.0f;
        float swing = centre * std::clamp(chorus.depth, 0.0f, 100.0f) / 100.0f;
        centre = std::clamp(centre, 2.0f, ring - 3.0f);
        swing = std::min({swing, centre - 1.0f, ring - 3.0f - centre});
        words[gp::MODULATION_PARAMETER_DRY] = FractionWord(1.0f - wet);
        words[gp::MODULATION_PARAMETER_WET] = FractionWord(wet);
        words[gp::MODULATION_PARAMETER_FEEDBACK] = FractionWord(std::clamp(chorus.feedback, -99.0f, 99.0f) / 100.0f);
        words[gp::MODULATION_PARAMETER_CENTRE] = static_cast<uint32_t>(RoundToInteger(centre * 256.0f));
        words[gp::MODULATION_PARAMETER_SWING] = static_cast<uint32_t>(RoundToInteger(swing * 256.0f));
        words[gp::MODULATION_PARAMETER_STEP] = FractionWord(2.0f * std::clamp(chorus.frequency, 0.0f, 10.0f) / SAMPLE_RATE);
        int32_t phase = chorus.phase;
        words[gp::MODULATION_PARAMETER_RIGHT_PHASE] = phase == 180 || phase == -180 ? 0x800000u : FractionWord(static_cast<float>(phase) / 180.0f);
        words[gp::MODULATION_PARAMETER_SINE] = chorus.waveform == Waveform::TRIANGLE ? 0 : 0x7FFFFFu;
        words[gp::MODULATION_PARAMETER_RING_MASK] = layout.ringWords - 1;
        break;
    }
    case EffectType::COMPRESSOR: {
        const CompressorParameters &compressor = parameters.compressor;
        float frame = static_cast<float>(FRAME_SAMPLES) / SAMPLE_RATE * 1000.0f;
        words[gp::COMPRESSOR_PARAMETER_ATTACK] = FractionWord(1.0f - std::exp(-frame / std::clamp(compressor.attack, 0.01f, 500.0f)));
        words[gp::COMPRESSOR_PARAMETER_RELEASE] = FractionWord(1.0f - std::exp(-frame / std::clamp(compressor.release, 50.0f, 3000.0f)));
        words[gp::COMPRESSOR_PARAMETER_THRESHOLD] = FractionWord(LogOfDecibels(std::clamp(compressor.threshold, -60.0f, 0.0f)));
        words[gp::COMPRESSOR_PARAMETER_SLOPE] = FractionWord(1.0f / std::clamp(compressor.ratio, 1.0f, 100.0f) - 1.0f);
        words[gp::COMPRESSOR_PARAMETER_MAKEUP] = FractionWord(LogOfDecibels(std::clamp(compressor.gain, -60.0f, 60.0f)) - 4.0f / 32.0f);
        break;
    }
    case EffectType::DISTORTION: {
        const DistortionParameters &distortion = parameters.distortion;
        float cutoff = std::clamp(distortion.preLowpassCutoff, 100.0f, 8000.0f);
        words[gp::DISTORTION_PARAMETER_LOWPASS] = FractionWord(1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * cutoff / SAMPLE_RATE));
        float edge = std::clamp(distortion.edge, 0.0f, 100.0f) / 100.0f;
        words[gp::DISTORTION_PARAMETER_DRIVE] = FractionWord((1.0f + 31.0f * edge * edge) / 32.0f);
        float centre = std::clamp(distortion.postEqCenterFrequency, 100.0f, 8000.0f);
        float bandwidth = std::clamp(distortion.postEqBandwidth, 100.0f, 8000.0f);
        Biquad bandpass = BandPass(centre, centre / bandwidth);
        EncodeBiquad(bandpass, words + gp::DISTORTION_PARAMETER_BANDPASS);
        words[gp::DISTORTION_PARAMETER_GAIN] = FractionWord(std::pow(10.0f, std::clamp(distortion.gain, -60.0f, 0.0f) / 20.0f));
        break;
    }
    case EffectType::PARAMETRIC_EQUALIZER: {
        const ParametricEqualizerParameters &equalizer = parameters.equalizer;
        Biquad peak = Peaking(std::clamp(equalizer.center, 80.0f, 16000.0f), std::clamp(equalizer.bandwidth, 1.0f, 36.0f),
                              std::clamp(equalizer.gain, -15.0f, 15.0f));
        EncodeBiquad(peak, words + gp::EQUALIZER_PARAMETER_COEFFICIENTS);
        break;
    }
    case EffectType::GARGLE:
        words[gp::GARGLE_PARAMETER_STEP] = FractionWord(2.0f * std::clamp(parameters.gargle.rate, 1.0f, 1000.0f) / SAMPLE_RATE);
        words[gp::GARGLE_PARAMETER_SQUARE] = parameters.gargle.waveShape == Waveform::SQUARE ? 0x7FFFFFu : 0;
        break;
    }
}

void EncodeState(const EffectParameters &parameters, const Layout &layout, const Placement &placement, uint32_t *words)
{
    switch (parameters.type) {
    case EffectType::ECHO: {
        uint32_t ringBytes = layout.scratchBytes / 2;
        EncodeLine(words + gp::ECHO_STATE_LEFT_LINE, placement.state + gp::ECHO_STATE_LEFT_BUFFER, Ring{placement.scratch, ringBytes});
        EncodeLine(words + gp::ECHO_STATE_RIGHT_LINE, placement.state + gp::ECHO_STATE_RIGHT_BUFFER, Ring{placement.scratch + ringBytes, ringBytes});
        break;
    }
    case EffectType::CHORUS:
    case EffectType::FLANGER:
        words[gp::MODULATION_STATE_LEFT_POSITION] = placement.rings;
        words[gp::MODULATION_STATE_RIGHT_POSITION] = placement.rings + layout.ringWords;
        words[gp::MODULATION_STATE_LEFT_RING] = placement.rings;
        words[gp::MODULATION_STATE_RIGHT_RING] = placement.rings + layout.ringWords;
        break;
    case EffectType::COMPRESSOR:
        // Unity gain (held / 16).
        words[gp::COMPRESSOR_STATE_GAIN] = FractionWord(1.0f / 16.0f);
        break;
    case EffectType::DISTORTION:
    case EffectType::PARAMETRIC_EQUALIZER:
    case EffectType::GARGLE:
        break;
    }
}

bool LayoutOfReverb(Layout *layout)
{
    *layout = Layout{gp::ROUTINE_EFFECT_REVERB, gp::REVERB_PARAMETER_WORDS, gp::REVERB_STATE_WORDS, 0, 0, ReverbRingsAt(0).bytes, REVERB_CYCLES};
    return true;
}

void EncodeReverbParameters(const I3DL2Reverb &reverb, const Placement &placement, uint32_t *words)
{
    ReverbRings rings = ReverbRingsAt(placement.scratch);
    float room = static_cast<float>(std::clamp(reverb.room, -10000, 0));
    // The input's low-pass: y += k (x - y), its gain at the HF reference the room HF level.
    float inputPole = LowPassPole(GainOfMillibels(static_cast<float>(std::clamp(reverb.roomHf, -10000, 0))), reverb.hfReference);
    words[gp::REVERB_PARAMETER_INPUT_COEFFICIENT] = FractionWord(1.0f - inputPole);
    float reflections = GainOfMillibels(room + static_cast<float>(std::clamp(reverb.reflections, -10000, 1000)));
    for (uint32_t tap = 0; tap < 4; tap++)
        words[gp::REVERB_PARAMETER_REFLECTION_GAINS + tap] = GainWord(reflections * REFLECTION_WEIGHTS[tap]);
    float late = GainOfMillibels(room + static_cast<float>(std::clamp(reverb.reverb, -10000, 2000))) * LATE_LEVEL;
    words[gp::REVERB_PARAMETER_LATE_GAIN] = GainWord(late);
    int32_t reflectionsDelay = RoundToInteger(std::clamp(reverb.reflectionsDelay, 0.0f, 0.3f) * SAMPLE_RATE);
    int32_t reverbDelay = RoundToInteger(std::clamp(reverb.reverbDelay, 0.0f, 0.1f) * SAMPLE_RATE);
    for (uint32_t tap = 0; tap < 4; tap++)
        words[gp::REVERB_PARAMETER_TAP_DISTANCES + tap] = ReadDistance(rings.preDelay.bytes, reflectionsDelay + REFLECTION_OFFSETS[tap]);
    words[gp::REVERB_PARAMETER_TAP_DISTANCES + 4] = ReadDistance(rings.preDelay.bytes, reflectionsDelay + reverbDelay);
    words[gp::REVERB_PARAMETER_DIFFUSION] = FractionWord(MAXIMUM_DIFFUSION * std::clamp(reverb.diffusion, 0.0f, 100.0f) / 100.0f);
    for (uint32_t index = 0; index < gp::REVERB_DIFFUSERS; index++)
        words[gp::REVERB_PARAMETER_DIFFUSER_DISTANCES + index] = ReadDistance(rings.diffusers[index].bytes, DIFFUSER_DELAYS[index]);
    float decayTime = std::clamp(reverb.decayTime, 0.1f, 20.0f);
    float ratio = std::clamp(reverb.decayHfRatio, 0.1f, 1.0f);
    for (uint32_t line = 0; line < gp::REVERB_LINES; line++) {
        uint32_t delay = ReverbLineDelay(reverb, line);
        words[gp::REVERB_PARAMETER_LINE_DISTANCES + line] = ReadDistance(rings.lines[line].bytes, static_cast<int32_t>(delay));
        // -60 dB in decayTime: each pass through the line loses 60 dB x delay / (decayTime x rate); at the HF reference
        // the same over decayTime x ratio.
        float passes = static_cast<float>(delay) / (decayTime * SAMPLE_RATE);
        float gain = std::pow(10.0f, -3.0f * passes);
        float highGain = std::pow(10.0f, -3.0f * passes / ratio);
        float pole = LowPassPole(highGain / gain, reverb.hfReference);
        words[gp::REVERB_PARAMETER_LINE_POLES + line] = FractionWord(pole);
        words[gp::REVERB_PARAMETER_LINE_GAINS + line] = FractionWord((1.0f - pole) * gain / 8.0f);
    }
}

void EncodeReverbState(const Placement &placement, uint32_t *words)
{
    ReverbRings rings = ReverbRingsAt(placement.scratch);
    // The pre-delay: a write block and the size, then the taps' read blocks.
    uint32_t *preDelay = words + gp::REVERB_STATE_PRE_DELAY;
    preDelay[1] = gp::LINE_WRITE_CONTROL;
    preDelay[2] = FRAME_SAMPLES;
    preDelay[3] = placement.state + gp::REVERB_STATE_PRE_DELAY_BUFFER;
    preDelay[5] = rings.preDelay.base;
    preDelay[6] = rings.preDelay.bytes - 1;
    preDelay[8] = rings.preDelay.bytes;
    for (uint32_t tap = 0; tap < gp::REVERB_TAPS; tap++) {
        uint32_t *block = words + gp::REVERB_STATE_TAP_BLOCKS + 7 * tap;
        block[1] = gp::LINE_READ_CONTROL;
        block[2] = FRAME_SAMPLES;
        block[3] = placement.state + gp::REVERB_STATE_TAP_BUFFERS + FRAME_SAMPLES * tap;
        block[5] = rings.preDelay.base;
        block[6] = rings.preDelay.bytes - 1;
    }
    for (uint32_t index = 0; index < gp::REVERB_DIFFUSERS; index++) {
        EncodeLine(words + gp::REVERB_STATE_DIFFUSERS + gp::LINE_WORDS * index,
                   placement.state + gp::REVERB_STATE_DIFFUSER_BUFFERS + FRAME_SAMPLES * index, rings.diffusers[index]);
    }
    for (uint32_t index = 0; index < gp::REVERB_LINES; index++) {
        EncodeLine(words + gp::REVERB_STATE_LINES + gp::LINE_WORDS * index, placement.state + gp::REVERB_STATE_LINE_BUFFERS + FRAME_SAMPLES * index,
                   rings.lines[index]);
    }
}

}  // namespace xodk::audio::apu::design
