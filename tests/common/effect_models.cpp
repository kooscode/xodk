// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The GP program's reference models (effect_models.hpp). The arithmetic follows the DSP56300 Family Manual: a
// fractional multiply of two 24-bit words gives their product shifted left one place in the 48 bits below the
// accumulator's extension; a store takes the upper 24 of those 48 bits (truncating) and saturates when the extension
// holds more than a sign.

#include "effect_models.hpp"

#include "audio/dsp/effects_symbols.h"

namespace tests::effect_models {

namespace {

constexpr int64_t LARGEST = (int64_t{1} << 47) - 1;
constexpr int64_t SMALLEST = -(int64_t{1} << 47);

}  // namespace

int32_t SignExtend(uint32_t word)
{
    return static_cast<int32_t>(word << 8) >> 8;
}

Accumulator Load(int32_t word)
{
    return Accumulator{static_cast<int64_t>(word) * (int64_t{1} << 24)};
}

void Add(Accumulator &accumulator, int32_t word)
{
    accumulator.value += static_cast<int64_t>(word) * (int64_t{1} << 24);
}

void MultiplyAdd(Accumulator &accumulator, int32_t first, int32_t second)
{
    accumulator.value += static_cast<int64_t>(first) * second * 2;
}

void MultiplySubtract(Accumulator &accumulator, int32_t first, int32_t second)
{
    accumulator.value -= static_cast<int64_t>(first) * second * 2;
}

Accumulator Multiply(int32_t first, int32_t second)
{
    return Accumulator{static_cast<int64_t>(first) * second * 2};
}

int32_t Store(const Accumulator &accumulator)
{
    if (accumulator.value > LARGEST)
        return 0x7FFFFF;
    if (accumulator.value < SMALLEST)
        return -0x800000;
    // An arithmetic shift: the truncation of the 48-bit fraction towards minus infinity.
    return static_cast<int32_t>(accumulator.value >> 24);
}

StereoFrame FoldMainMix(const Mixbuf &mixbuf, OutputMode mode, int32_t centreGain, int32_t lowFrequencyGain, int32_t rearGain)
{
    StereoFrame main{};
    for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
        Accumulator sides[2];
        for (int side = 0; side < 2; side++) {
            Accumulator &accumulator = sides[side];
            accumulator = Load(mixbuf[0 + side][sample]);
            Add(accumulator, mixbuf[6 + side][sample]);
            Add(accumulator, mixbuf[8 + side][sample]);
            MultiplyAdd(accumulator, mixbuf[2][sample], centreGain);
            MultiplyAdd(accumulator, mixbuf[3][sample], lowFrequencyGain);
            if (mode != OutputMode::SURROUND) {
                MultiplyAdd(accumulator, mixbuf[4 + side][sample], rearGain);
            } else if (side == 0) {
                MultiplySubtract(accumulator, mixbuf[4][sample], rearGain);
                MultiplySubtract(accumulator, mixbuf[5][sample], rearGain);
            } else {
                MultiplyAdd(accumulator, mixbuf[4][sample], rearGain);
                MultiplyAdd(accumulator, mixbuf[5][sample], rearGain);
            }
        }
        if (mode == OutputMode::MONO) {
            // Half of each front and HRTF mixbin, the centre and LFE once, the rears at half the rear gain.
            int32_t halfRear = Store(Multiply(rearGain, 0x400000));
            Accumulator mono{};
            for (int mixbin : {1, 0, 7, 6, 9, 8})
                MultiplyAdd(mono, mixbuf[mixbin][sample], 0x400000);
            MultiplyAdd(mono, mixbuf[2][sample], centreGain);
            MultiplyAdd(mono, mixbuf[3][sample], lowFrequencyGain);
            MultiplyAdd(mono, mixbuf[5][sample], halfRear);
            MultiplyAdd(mono, mixbuf[4][sample], halfRear);
            main[0][sample] = Store(mono);
            main[1][sample] = Store(mono);
        } else {
            main[0][sample] = Store(sides[0]);
            main[1][sample] = Store(sides[1]);
        }
    }
    return main;
}

void MixChain(StereoFrame &main, const StereoFrame &chain, int32_t gain)
{
    for (int side = 0; side < 2; side++) {
        for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
            Accumulator accumulator = Load(main[side][sample]);
            MultiplyAdd(accumulator, chain[side][sample], gain);
            MultiplyAdd(accumulator, chain[side][sample], gain);
            main[side][sample] = Store(accumulator);
        }
    }
}

void ApplyOutputGain(StereoFrame &main, int32_t gainWord)
{
    for (int side = 0; side < 2; side++) {
        for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
            Accumulator accumulator = Multiply(main[side][sample], gainWord);
            accumulator.value *= 16;
            main[side][sample] = Store(accumulator);
        }
    }
}

// --- Delay lines

void DelayLine::Write(int32_t value)
{
    written.push_back(value);
}

int32_t DelayLine::Read(int64_t time) const
{
    if (time < 0 || time >= static_cast<int64_t>(written.size()))
        return 0;
    return written[static_cast<size_t>(time)];
}

int64_t DelayLine::Time() const
{
    return static_cast<int64_t>(written.size());
}

// --- The reverb

namespace {

namespace gp = xodk::audio::apu::gp;

// A read distance back to a delay in samples (the inverse of effect_design.cpp's ReadDistance).
int32_t DelayOf(uint32_t distance, uint32_t ringBytes)
{
    return static_cast<int32_t>((ringBytes + gp::LINE_FRAME_BYTES - distance) / 4);
}

// (x, y) -> (x + y, x - y), each stored.
void Butterfly(int32_t &first, int32_t &second)
{
    Accumulator sum = Load(first);
    Accumulator difference = sum;
    Add(sum, second);
    difference.value -= static_cast<int64_t>(second) * (int64_t{1} << 24);
    first = Store(sum);
    second = Store(difference);
}

}  // namespace

Reverb::Reverb(const uint32_t *parameterWords, const uint32_t *state)
{
    for (uint32_t word = 0; word < gp::REVERB_PARAMETER_WORDS; word++)
        parameters.push_back(SignExtend(parameterWords[word]));
    uint32_t preDelayBytes = state[gp::REVERB_STATE_PRE_DELAY + 8];
    for (int tap = 0; tap < 5; tap++)
        tapDelays[tap] = DelayOf(parameterWords[gp::REVERB_PARAMETER_TAP_DISTANCES + tap], preDelayBytes);
    for (int index = 0; index < 4; index++) {
        uint32_t bytes = state[gp::REVERB_STATE_DIFFUSERS + gp::LINE_WORDS * index + gp::LINE_SIZE];
        diffuserDelays[index] = DelayOf(parameterWords[gp::REVERB_PARAMETER_DIFFUSER_DISTANCES + index], bytes);
    }
    for (int index = 0; index < 8; index++) {
        uint32_t bytes = state[gp::REVERB_STATE_LINES + gp::LINE_WORDS * index + gp::LINE_SIZE];
        lineDelays[index] = DelayOf(parameterWords[gp::REVERB_PARAMETER_LINE_DISTANCES + index], bytes);
    }
}

void Reverb::Process(StereoFrame &frame)
{
    const int32_t *words = parameters.data();
    // The input low-pass, its state kept in the accumulator for the frame.
    std::array<int32_t, FRAME_SAMPLES> input{};
    Accumulator filter = Load(inputFilter);
    for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
        Accumulator mean = Load(frame[0][sample]);
        Add(mean, frame[1][sample]);
        mean.value >>= 1;
        mean.value -= filter.value;
        MultiplyAdd(filter, Store(mean), words[gp::REVERB_PARAMETER_INPUT_COEFFICIENT]);
        input[sample] = Store(filter);
    }
    inputFilter = Store(filter);
    // The taps, as read at the end of the frame before.
    std::array<std::array<int32_t, FRAME_SAMPLES>, 5> taps{};
    for (int tap = 0; tap < 5; tap++) {
        for (int sample = 0; sample < FRAME_SAMPLES; sample++)
            taps[tap][sample] = preDelay.Read(time + sample - tapDelays[tap]);
    }
    // The early reflections.
    for (int side = 0; side < 2; side++) {
        int32_t first = words[gp::REVERB_PARAMETER_REFLECTION_GAINS + side];
        int32_t second = words[gp::REVERB_PARAMETER_REFLECTION_GAINS + side + 2];
        for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
            Accumulator sum = Multiply(taps[side][sample], first);
            MultiplyAdd(sum, taps[side][sample], first);
            MultiplyAdd(sum, taps[side + 2][sample], second);
            MultiplyAdd(sum, taps[side + 2][sample], second);
            frame[side][sample] = Store(sum);
        }
    }
    // The diffusers, in place on the late tap.
    std::array<int32_t, FRAME_SAMPLES> &late = taps[4];
    int32_t diffusion = words[gp::REVERB_PARAMETER_DIFFUSION];
    for (int index = 0; index < 4; index++) {
        for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
            int32_t delayed = diffusers[index].Read(time + sample - diffuserDelays[index]);
            Accumulator sum = Load(late[sample]);
            MultiplyAdd(sum, delayed, diffusion);
            int32_t input = Store(sum);
            diffusers[index].Write(input);
            Accumulator output = Load(delayed);
            MultiplySubtract(output, input, diffusion);
            late[sample] = Store(output);
        }
    }
    // The network.
    for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
        int32_t mixed[8];
        int32_t outputs[8];
        for (int line = 0; line < 8; line++) {
            outputs[line] = lines[line].Read(time + sample - lineDelays[line]);
            Accumulator filtered = Multiply(lineFilters[line], words[gp::REVERB_PARAMETER_LINE_POLES + line]);
            MultiplyAdd(filtered, outputs[line], words[gp::REVERB_PARAMETER_LINE_GAINS + line]);
            lineFilters[line] = Store(filtered);
            mixed[line] = lineFilters[line];
        }
        for (int pair = 0; pair < 8; pair += 2)
            Butterfly(mixed[pair], mixed[pair + 1]);
        Butterfly(mixed[0], mixed[2]);
        Butterfly(mixed[1], mixed[3]);
        Butterfly(mixed[4], mixed[6]);
        Butterfly(mixed[5], mixed[7]);
        for (int index = 0; index < 4; index++)
            Butterfly(mixed[index], mixed[index + 4]);
        int32_t half = Store(Multiply(late[sample], 0x400000));
        for (int line = 0; line < 8; line++) {
            Accumulator input = Multiply(mixed[line], 0x5A8279);
            input.value *= 4;
            if (line % 2 == 0)
                Add(input, half);
            else
                input.value -= static_cast<int64_t>(half) * (int64_t{1} << 24);
            lines[line].Write(Store(input));
        }
        int32_t lateGain = words[gp::REVERB_PARAMETER_LATE_GAIN];
        for (int side = 0; side < 2; side++) {
            Accumulator sum = Load(frame[side][sample]);
            MultiplyAdd(sum, mixed[1 + side], lateGain);
            MultiplyAdd(sum, mixed[1 + side], lateGain);
            frame[side][sample] = Store(sum);
        }
    }
    for (int sample = 0; sample < FRAME_SAMPLES; sample++)
        preDelay.Write(input[sample]);
    time += FRAME_SAMPLES;
}

// --- The other effects

namespace {

// A 24-bit word wrapped from an accumulator's a1 (move a1,...: no saturation).
int32_t Wrap(const Accumulator &accumulator)
{
    return SignExtend(static_cast<uint32_t>(accumulator.value >> 24) & 0xFFFFFF);
}

// abs a.
Accumulator Absolute(Accumulator accumulator)
{
    if (accumulator.value < 0)
        accumulator.value = -accumulator.value;
    return accumulator;
}

}  // namespace

Echo::Echo(const uint32_t *parameters, const uint32_t *state)
    : dry(SignExtend(parameters[gp::ECHO_PARAMETER_DRY])),
      wet(SignExtend(parameters[gp::ECHO_PARAMETER_WET])),
      feedbackSame(SignExtend(parameters[gp::ECHO_PARAMETER_FEEDBACK_SAME])),
      feedbackCross(SignExtend(parameters[gp::ECHO_PARAMETER_FEEDBACK_CROSS]))
{
    delays[0] = DelayOf(parameters[gp::ECHO_PARAMETER_DISTANCE_LEFT], state[gp::ECHO_STATE_LEFT_LINE + gp::LINE_SIZE]);
    delays[1] = DelayOf(parameters[gp::ECHO_PARAMETER_DISTANCE_RIGHT], state[gp::ECHO_STATE_RIGHT_LINE + gp::LINE_SIZE]);
}

void Echo::Process(StereoFrame &frame)
{
    for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
        int32_t delayed[2] = {lines[0].Read(time + sample - delays[0]), lines[1].Read(time + sample - delays[1])};
        for (int side = 0; side < 2; side++) {
            int32_t input = frame[side][sample];
            Accumulator line = Load(input);
            MultiplyAdd(line, feedbackSame, delayed[side]);
            MultiplyAdd(line, feedbackCross, delayed[1 - side]);
            lines[side].Write(Store(line));
            Accumulator output = Multiply(dry, input);
            MultiplyAdd(output, wet, delayed[side]);
            frame[side][sample] = Store(output);
        }
    }
    time += FRAME_SAMPLES;
}

ModulatedDelay::ModulatedDelay(const uint32_t *parameters, uint32_t ringWords)
{
    for (uint32_t word = 0; word < gp::MODULATION_PARAMETER_WORDS; word++)
        words.push_back(SignExtend(parameters[word]));
    rings[0].assign(ringWords, 0);
    rings[1].assign(ringWords, 0);
}

void ModulatedDelay::Process(StereoFrame &frame)
{
    const uint32_t mask = static_cast<uint32_t>(words[gp::MODULATION_PARAMETER_RING_MASK]) & 0xFFFFFF;
    for (int side = 0; side < 2; side++) {
        Accumulator start = Load(phase);
        if (side == 1)
            Add(start, words[gp::MODULATION_PARAMETER_RIGHT_PHASE]);
        int32_t current = Wrap(start);
        std::vector<int32_t> &ring = rings[side];
        uint32_t &position = positions[side];
        for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
            // The oscillator.
            int32_t magnitude = Store(Absolute(Load(current)));
            Accumulator triangle = Load(0x400000);
            triangle.value -= static_cast<int64_t>(magnitude) * (int64_t{1} << 24);
            triangle.value *= 2;
            int32_t triangleWord = Store(triangle);
            Accumulator half = Load(0x400000);
            MultiplySubtract(half, magnitude, 0x400000);
            Accumulator sine = Multiply(current, Store(half));
            sine.value *= 8;
            Accumulator mixed = Load(triangleWord);
            sine.value -= static_cast<int64_t>(triangleWord) * (int64_t{1} << 24);
            MultiplyAdd(mixed, Store(sine), words[gp::MODULATION_PARAMETER_SINE]);
            int32_t value = Store(mixed);
            // The delay in 1/256 samples: whole samples and a fraction of 8 bits.
            Accumulator delay = Load(words[gp::MODULATION_PARAMETER_CENTRE]);
            MultiplyAdd(delay, value, words[gp::MODULATION_PARAMETER_SWING]);
            int32_t delayWord = Store(delay);
            uint32_t whole = static_cast<uint32_t>(delayWord >> 8) & 0xFFFFFF;
            int32_t fraction = (delayWord & 0xFF) << 15;
            // The read between two samples.
            uint32_t read = (position - whole) & mask;
            int32_t first = ring[read];
            int32_t second = ring[(read - 1) & mask];
            Accumulator difference = Load(second);
            difference.value -= static_cast<int64_t>(first) * (int64_t{1} << 24);
            int32_t step = Store(difference);
            Accumulator interpolated = Load(first);
            MultiplyAdd(interpolated, step, fraction);
            int32_t delayed = Store(interpolated);
            // The ring and the output.
            int32_t input = frame[side][sample];
            Accumulator fed = Load(input);
            MultiplyAdd(fed, words[gp::MODULATION_PARAMETER_FEEDBACK], delayed);
            ring[position] = Store(fed);
            position = (position + 1) & mask;
            Accumulator output = Multiply(words[gp::MODULATION_PARAMETER_DRY], input);
            MultiplyAdd(output, words[gp::MODULATION_PARAMETER_WET], delayed);
            frame[side][sample] = Store(output);
            Accumulator next = Load(current);
            Add(next, words[gp::MODULATION_PARAMETER_STEP]);
            current = Wrap(next);
        }
    }
    Accumulator next = Load(phase);
    for (int sample = 0; sample < FRAME_SAMPLES; sample++)
        Add(next, words[gp::MODULATION_PARAMETER_STEP]);
    phase = Wrap(next);
}

Compressor::Compressor(const uint32_t *parameters, const uint32_t *state)
    : gain(SignExtend(state[gp::COMPRESSOR_STATE_GAIN]))
{
    for (uint32_t word = 0; word < gp::COMPRESSOR_PARAMETER_WORDS; word++)
        words.push_back(SignExtend(parameters[word]));
}

void Compressor::Process(StereoFrame &frame)
{
    // The peak and the envelope.
    Accumulator peak{};
    for (int side = 0; side < 2; side++) {
        for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
            Accumulator magnitude = Absolute(Load(frame[side][sample]));
            if (peak.value - magnitude.value < 0)
                peak = magnitude;
        }
    }
    peak.value -= static_cast<int64_t>(envelope) * (int64_t{1} << 24);
    int32_t coefficient = peak.value > 0 ? words[gp::COMPRESSOR_PARAMETER_ATTACK] : words[gp::COMPRESSOR_PARAMETER_RELEASE];
    Accumulator followed = Load(envelope);
    MultiplyAdd(followed, Store(peak), coefficient);
    envelope = Store(followed);
    // The level, log2 / 32.
    Accumulator level;
    if (envelope <= 0) {
        level = Load(-0x800000);
    } else {
        // move a,b: the 24-bit value, not the whole accumulator.
        Accumulator mantissa = Load(envelope);
        int32_t shifts = 0;
        for (int step = 0; step < 23; step++) {
            if (mantissa.value < (int64_t{0x400000} << 24)) {
                mantissa.value *= 2;
                shifts--;
            }
        }
        int32_t m = Store(mantissa);
        level = Multiply(m, SignExtend(gp::COMPRESSOR_LOG_C2));
        Add(level, SignExtend(gp::COMPRESSOR_LOG_C1));
        level = Multiply(m, Store(level));
        Add(level, SignExtend(gp::COMPRESSOR_LOG_C0));
        level.value += static_cast<int64_t>(shifts) * (int64_t{1} << 24) * (int64_t{1} << 18);
    }
    // The gain's log.
    level.value -= static_cast<int64_t>(words[gp::COMPRESSOR_PARAMETER_THRESHOLD]) * (int64_t{1} << 24);
    Accumulator logGain{};
    if (level.value > 0)
        logGain = Multiply(Store(level), words[gp::COMPRESSOR_PARAMETER_SLOPE]);
    Add(logGain, words[gp::COMPRESSOR_PARAMETER_MAKEUP]);
    if (logGain.value > 0)
        logGain.value = 0;
    // 2^(32 z).
    logGain.value = -logGain.value;
    Accumulator split = Multiply(Store(logGain), 0x000020);
    int32_t whole = static_cast<int32_t>((split.value >> 24) & 0xFFFFFF);
    int32_t fraction = static_cast<int32_t>((static_cast<uint32_t>(split.value) & 0xFFFFFF) >> 1);
    Accumulator power = Multiply(fraction, SignExtend(gp::COMPRESSOR_EXP_D2));
    Add(power, SignExtend(gp::COMPRESSOR_EXP_D1));
    power = Multiply(fraction, Store(power));
    Add(power, SignExtend(gp::COMPRESSOR_EXP_D0));
    power.value *= 2;
    for (int shift = 0; shift < whole; shift++)
        power.value >>= 1;
    // The ramp over the delayed frame (move b,a and move a,b carry the 24-bit value).
    Accumulator ramp = Load(gain);
    Accumulator difference = Load(Store(power));
    difference.value -= ramp.value;
    int32_t stepWord = Store(Multiply(Store(difference), 0x040000));
    for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
        Add(ramp, stepWord);
        int32_t current = Store(ramp);
        for (int side = 0; side < 2; side++) {
            Accumulator output = Multiply(delayed[side][sample], current);
            output.value *= 16;
            delayed[side][sample] = frame[side][sample];
            frame[side][sample] = Store(output);
        }
    }
    gain = Store(ramp);
}

void RunBiquad(std::array<int32_t, FRAME_SAMPLES> &side, BiquadState &state, const int32_t *coefficients)
{
    for (int32_t &sample : side) {
        int32_t input = sample;
        Accumulator sum = Multiply(input, coefficients[0]);
        MultiplyAdd(sum, state.x1, coefficients[1]);
        MultiplyAdd(sum, state.x2, coefficients[2]);
        MultiplySubtract(sum, state.y1, coefficients[3]);
        MultiplySubtract(sum, state.y2, coefficients[4]);
        sum.value *= 8;
        int32_t output = Store(sum);
        state.x2 = state.x1;
        state.x1 = input;
        state.y2 = state.y1;
        state.y1 = output;
        sample = output;
    }
}

Distortion::Distortion(const uint32_t *parameters)
{
    for (uint32_t word = 0; word < gp::DISTORTION_PARAMETER_WORDS; word++)
        words.push_back(SignExtend(parameters[word]));
}

void Distortion::Process(StereoFrame &frame)
{
    for (int side = 0; side < 2; side++) {
        Accumulator filter = Load(lowPass[side]);
        for (int32_t &sample : frame[side]) {
            Accumulator difference = Load(sample);
            difference.value -= filter.value;
            MultiplyAdd(filter, Store(difference), words[gp::DISTORTION_PARAMETER_LOWPASS]);
            Accumulator driven = Multiply(Store(filter), words[gp::DISTORTION_PARAMETER_DRIVE]);
            driven.value *= 32;
            int32_t clipped = Store(driven);
            int32_t square = Store(Multiply(clipped, clipped));
            Accumulator shape = Load(0x600000);
            MultiplySubtract(shape, square, 0x200000);
            Accumulator shaped = Multiply(clipped, Store(shape));
            shaped.value *= 2;
            sample = Store(shaped);
        }
        lowPass[side] = Store(filter);
    }
    for (int side = 0; side < 2; side++)
        RunBiquad(frame[side], bandPass[side], &words[gp::DISTORTION_PARAMETER_BANDPASS]);
    for (int side = 0; side < 2; side++) {
        for (int32_t &sample : frame[side])
            sample = Store(Multiply(sample, words[gp::DISTORTION_PARAMETER_GAIN]));
    }
}

Equalizer::Equalizer(const uint32_t *parameters)
{
    for (uint32_t word = 0; word < gp::EQUALIZER_PARAMETER_WORDS; word++)
        words.push_back(SignExtend(parameters[word]));
}

void Equalizer::Process(StereoFrame &frame)
{
    for (int side = 0; side < 2; side++)
        RunBiquad(frame[side], sides[side], &words[gp::EQUALIZER_PARAMETER_COEFFICIENTS]);
}

Gargle::Gargle(const uint32_t *parameters)
    : step(SignExtend(parameters[gp::GARGLE_PARAMETER_STEP])), square(SignExtend(parameters[gp::GARGLE_PARAMETER_SQUARE]))
{
}

void Gargle::Process(StereoFrame &frame)
{
    for (int sample = 0; sample < FRAME_SAMPLES; sample++) {
        int32_t magnitude = Store(Absolute(Load(phase)));
        Accumulator triangle = Load(0x400000);
        MultiplySubtract(triangle, magnitude, 0x400000);
        int32_t triangleHalf = Store(triangle);
        Accumulator squareHalf = phase < 0 ? Accumulator{} : Load(0x400000);
        squareHalf.value -= static_cast<int64_t>(triangleHalf) * (int64_t{1} << 24);
        Accumulator mixed = Load(triangleHalf);
        MultiplyAdd(mixed, Store(squareHalf), square);
        int32_t modulation = Store(mixed);
        for (int side = 0; side < 2; side++) {
            Accumulator output = Multiply(frame[side][sample], modulation);
            output.value *= 2;
            frame[side][sample] = Store(output);
        }
        Accumulator next = Load(phase);
        Add(next, step);
        phase = Wrap(next);
    }
}

}  // namespace tests::effect_models
