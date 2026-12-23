// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The GP DSP's effects on the console: the program runs at the frame rate; its fold of the speaker and HRTF mixbins in
// stereo, mono and surround, the reverb (several presets, and its decay time) and every effect (its defaults and a
// second setting) give, from mixbins the test injects (RunEffectTestFrames), word for word what the reference models
// (tests/common/effect_models.cpp) compute on the CPU from the same parameter words; a parameter change takes effect;
// the APU starts and stops with effects on; the frame's headroom (SetEffectLoadTest) and the HRTF outputs' levels
// (which output carries which ear is still open) are measured. Each check prints "apu_effects: PASS ...",
// "... FAIL ...", or an INFO line with a measurement; the status screen (tests/common/test_status.hpp) shows the
// progress.

#include "audio/apu/effect_design.hpp"
#include "audio/dsp/effects_symbols.h"
#include "effect_models.hpp"
#include "test_status.hpp"

#include <algorithm>
#include <cstdarg>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <random>
#include <thread>
#include <vector>
#include <xodk.hpp>

namespace apu = xodk::audio::apu;
namespace gp = xodk::audio::apu::gp;
namespace design = xodk::audio::apu::design;
namespace models = tests::effect_models;
namespace status = tests::status;

namespace {

int failures = 0;

void Report(bool passed, const char *check, const char *format, ...) __attribute__((format(printf, 3, 4)));

void Report(bool passed, const char *check, const char *format, ...)
{
    if (!passed)
        failures++;
    char detail[300];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(detail, sizeof(detail), format, arguments);
    va_end(arguments);
    status::Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, "apu_effects: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail);
}

void Information(const char *format, ...) __attribute__((format(printf, 1, 2)));

void Information(const char *format, ...)
{
    char detail[300];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(detail, sizeof(detail), format, arguments);
    va_end(arguments);
    status::Report(status::Verdict::INFO, "apu_effects: INFO %s\n", detail);
}

// --- Frames through the DSP

// MIXBUF input for frames frames: mixbins mixbins of 32 samples each.
struct Input {
    uint32_t mixbins;
    std::vector<models::Mixbuf> frames;
};

// Noise at up to amplitude in the listed mixbins, silence in the others.
Input Noise(uint32_t mixbins, int frames, uint32_t seed, int32_t amplitude, std::initializer_list<int> noisy)
{
    std::mt19937 random(seed);
    std::uniform_int_distribution<int32_t> sample(-amplitude, amplitude - 1);
    Input input{mixbins, std::vector<models::Mixbuf>(static_cast<size_t>(frames))};
    for (models::Mixbuf &frame : input.frames) {
        for (int mixbin : noisy) {
            for (int32_t &value : frame[static_cast<size_t>(mixbin)])
                value = sample(random);
        }
    }
    return input;
}

// Runs input through the DSP; empty when RunEffectTestFrames failed.
std::vector<models::StereoFrame> Run(const Input &input, apu::Result *result)
{
    size_t frames = input.frames.size();
    std::vector<int32_t> words(frames * input.mixbins * models::FRAME_SAMPLES);
    for (size_t frame = 0; frame < frames; frame++) {
        for (uint32_t mixbin = 0; mixbin < input.mixbins; mixbin++) {
            for (int sample = 0; sample < models::FRAME_SAMPLES; sample++)
                words[(frame * input.mixbins + mixbin) * models::FRAME_SAMPLES + sample] = input.frames[frame][mixbin][sample];
        }
    }
    std::vector<int32_t> output(frames * 2 * models::FRAME_SAMPLES);
    *result = apu::RunEffectTestFrames(words.data(), input.mixbins, static_cast<uint32_t>(frames), output.data());
    std::vector<models::StereoFrame> stereo;
    if (*result != apu::Result::SUCCESS)
        return stereo;
    for (size_t frame = 0; frame < frames; frame++) {
        models::StereoFrame value;
        for (int side = 0; side < 2; side++) {
            for (int sample = 0; sample < models::FRAME_SAMPLES; sample++)
                value[side][sample] = output[(frame * 2 + side) * models::FRAME_SAMPLES + sample];
        }
        stereo.push_back(value);
    }
    return stereo;
}

// The words two runs differ in, the largest difference, and where the first is.
struct Difference {
    int words = 0;
    int32_t largest = 0;
    int firstFrame = -1;
    int firstSample = 0;
};

Difference Compare(const std::vector<models::StereoFrame> &program, const std::vector<models::StereoFrame> &model)
{
    Difference difference;
    for (size_t frame = 0; frame < program.size() && frame < model.size(); frame++) {
        for (int side = 0; side < 2; side++) {
            for (int sample = 0; sample < models::FRAME_SAMPLES; sample++) {
                int32_t delta = std::abs(program[frame][side][sample] - model[frame][side][sample]);
                if (delta == 0)
                    continue;
                if (difference.firstFrame < 0) {
                    difference.firstFrame = static_cast<int>(frame);
                    difference.firstSample = side * models::FRAME_SAMPLES + sample;
                }
                difference.words++;
                difference.largest = std::max(difference.largest, delta);
            }
        }
    }
    if (program.size() != model.size())
        difference.words += 1;
    return difference;
}

// --- Effects and their models

// The parameter and first state words the driver writes for an effect (the placement does not change what the models
// need: the rings' sizes).
struct Encoded {
    design::Layout layout{};
    std::vector<uint32_t> parameters;
    std::vector<uint32_t> state;
};

constexpr design::Placement ANY_PLACEMENT{gp::LIVE + gp::CONFIGURATION_BLOCKS, gp::X_POOL, gp::Y_POOL, 0x2000};

Encoded Encode(const apu::EffectParameters &parameters)
{
    Encoded encoded;
    static_cast<void>(design::LayoutOf(parameters, &encoded.layout));
    encoded.parameters.assign(encoded.layout.parameterWords, 0);
    encoded.state.assign(encoded.layout.stateWords, 0);
    design::EncodeParameters(parameters, encoded.layout, ANY_PLACEMENT, encoded.parameters.data());
    design::EncodeState(parameters, encoded.layout, ANY_PLACEMENT, encoded.state.data());
    return encoded;
}

template <typename Model>
std::vector<models::StereoFrame> RunModel(Model model, const Input &input, int leftMixbin, int rightMixbin)
{
    std::vector<models::StereoFrame> output;
    for (const models::Mixbuf &frame : input.frames) {
        models::StereoFrame value{frame[static_cast<size_t>(leftMixbin)], frame[static_cast<size_t>(rightMixbin)]};
        model.Process(value);
        output.push_back(value);
    }
    return output;
}

// The effect ran on silence from its commit until the test frames: a model that has run k silent frames first. Finds
// the k (up to maximum) whose first frames match (enough of them for a delayed sound to come out: a chorus's first
// frame does not show its oscillator), then compares the whole run with it.
template <typename Model>
Difference CompareAfterSilence(Model model, const Input &input, const std::vector<models::StereoFrame> &program, int maximum, int *silentFrames)
{
    constexpr size_t CHECKED_FRAMES = 40;
    Input start{input.mixbins, std::vector<models::Mixbuf>(input.frames.begin(), input.frames.begin() + std::min(CHECKED_FRAMES, input.frames.size()))};
    std::vector<models::StereoFrame> programStart(program.begin(), program.begin() + std::min(CHECKED_FRAMES, program.size()));
    for (int silent = 0; silent <= maximum && !program.empty(); silent++) {
        if (Compare(programStart, RunModel(model, start, 12, 13)).words == 0) {
            *silentFrames = silent;
            return Compare(program, RunModel(model, input, 12, 13));
        }
        models::StereoFrame silence{};
        model.Process(silence);
    }
    *silentFrames = -1;
    Difference none;
    none.words = -1;
    return none;
}

// An effect alone on submix 1, noise through it, against its model; returns whether it matched.
template <typename Model>
bool CheckEffect(const char *name, const apu::EffectParameters &parameters, Model model)
{
    apu::Effect effect{};
    apu::Result added = apu::AddEffect(apu::EffectChain::SUBMIX_1, parameters, &effect);
    if (added != apu::Result::SUCCESS) {
        Report(false, "effect", "%s: AddEffect: %s", name, apu::DescribeResult(added));
        return false;
    }
    Input input = Noise(14, 150, 40, 0x300000, {12, 13});
    apu::Result result;
    std::vector<models::StereoFrame> program = Run(input, &result);
    int silentFrames = 0;
    Difference difference = CompareAfterSilence(model, input, program, 400, &silentFrames);
    Report(result == apu::Result::SUCCESS && difference.words == 0, "effect",
           "%s: %s, %d words differ from the model (largest %ld, first at frame %d word %d; %d silent frames before)", name, apu::DescribeResult(result),
           difference.words, static_cast<long>(difference.largest), difference.firstFrame, difference.firstSample, silentFrames);
    static_cast<void>(apu::RemoveEffect(effect));
    return difference.words == 0;
}

// --- The checks

void TestRunning()
{
    status::Begin("the program runs");
    apu::EffectStatistics before{};
    static_cast<void>(apu::GetEffectStatistics(&before));
    auto start = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::seconds(2));
    apu::EffectStatistics after{};
    static_cast<void>(apu::GetEffectStatistics(&after));
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    double rate = static_cast<double>(after.framesProcessed - before.framesProcessed) / seconds;
    Report(after.running && std::fabs(rate - 1500.0) < 30.0, "frame rate", "running %d, %.1f frames a second (1500)", after.running ? 1 : 0, rate);
    Information("frames skipped %lu, idle before the last frame %lu cycles, delay-line transfers late %lu",
                static_cast<unsigned long>(after.framesSkipped), static_cast<unsigned long>(after.idleCycles),
                static_cast<unsigned long>(after.delayLineFramesLate));
}

// Each kind of DMA transfer the program uses, with known words (CheckEffectTransfers), and the console's speaker
// setting: what the other checks rely on.
void TestTransfers()
{
    status::Begin("DMA transfers");
    Information("speaker mode %s (the console's setting %s)", apu::DescribeSpeakerMode(apu::GetSpeakerMode()),
                apu::DescribeSpeakerMode(apu::GetConsoleSpeakerMode()));
    apu::EffectTransferCheck check{};
    apu::Result result = apu::CheckEffectTransfers(&check);
    if (result != apu::Result::SUCCESS) {
        Report(false, "transfers", "CheckEffectTransfers: %s", apu::DescribeResult(result));
        return;
    }
    for (uint32_t transfer = 0; transfer < apu::EFFECT_TRANSFER_COUNT; transfer++) {
        const apu::EffectTransferResult &found = check.results[transfer];
        char detail[200];
        std::snprintf(detail, sizeof(detail), "%s: %s, %lu of %lu words as written (first other: word %lu, expected %06lx, found %06lx)",
                      apu::DescribeEffectTransfer(static_cast<apu::EffectTransfer>(transfer)), found.ended ? "ended" : "did not end",
                      static_cast<unsigned long>(found.matched), static_cast<unsigned long>(found.total), static_cast<unsigned long>(found.firstIndex),
                      static_cast<unsigned long>(found.firstExpected), static_cast<unsigned long>(found.firstFound));
        // What a DMA writes into MIXBUF does not last on a console (the voice processor owns it; the test frames do not
        // use it): reported, not checked.
        if (static_cast<apu::EffectTransfer>(transfer) == apu::EffectTransfer::SCRATCH_TO_MIXBUF)
            Information("transfer %s", detail);
        else
            Report(found.ended && found.matched == found.total, "transfer", "%s", detail);
    }
}

void TestFolds()
{
    status::Begin("speaker folds");
    const apu::SpeakerMode modes[3] = {apu::SpeakerMode::STEREO, apu::SpeakerMode::MONO, apu::SpeakerMode::SURROUND};
    const models::OutputMode modelModes[3] = {models::OutputMode::STEREO, models::OutputMode::MONO, models::OutputMode::SURROUND};
    apu::SpeakerMode console = apu::GetSpeakerMode();
    for (int index = 0; index < 3; index++) {
        apu::Result set = apu::SetSpeakerMode(modes[index]);
        Input input = Noise(10, 100, 2 + static_cast<uint32_t>(index), 0x200000, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
        apu::Result result;
        std::vector<models::StereoFrame> program = Run(input, &result);
        std::vector<models::StereoFrame> model;
        for (const models::Mixbuf &frame : input.frames)
            model.push_back(models::FoldMainMix(frame, modelModes[index], gp::DEFAULT_CENTRE_GAIN, gp::DEFAULT_LOW_FREQUENCY_GAIN, gp::DEFAULT_REAR_GAIN));
        Difference difference = Compare(program, model);
        Report(set == apu::Result::SUCCESS && result == apu::Result::SUCCESS && difference.words == 0, "fold", "%s: %d words differ (largest %ld)",
               apu::DescribeSpeakerMode(modes[index]), difference.words, static_cast<long>(difference.largest));
    }
    static_cast<void>(apu::SetSpeakerMode(console));
}

// The output gain: 0 dB by default; at +6 dB the stereo fold comes out doubled (saturated). The checks after it compare
// with the models at 0 dB.
void TestOutputGain()
{
    status::Begin("output gain");
    float initial = apu::GetOutputGain();
    Report(initial == apu::DEFAULT_OUTPUT_GAIN_DECIBELS && initial == 0.0f, "default", "%.1f dB (%.1f)", initial, apu::DEFAULT_OUTPUT_GAIN_DECIBELS);
    constexpr float RAISED_DECIBELS = 6.0f;
    apu::Result raised = apu::SetOutputGain(RAISED_DECIBELS);
    Report(raised == apu::Result::SUCCESS && apu::GetOutputGain() == RAISED_DECIBELS, "set +6 dB", "result %d", static_cast<int>(raised));
    static_cast<void>(apu::SetSpeakerMode(apu::SpeakerMode::STEREO));
    Input input = Noise(10, 60, 21, 0x100000, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    apu::Result result;
    std::vector<models::StereoFrame> program = Run(input, &result);
    std::vector<models::StereoFrame> model;
    for (const models::Mixbuf &frame : input.frames) {
        models::StereoFrame main = models::FoldMainMix(frame, models::OutputMode::STEREO, gp::DEFAULT_CENTRE_GAIN, gp::DEFAULT_LOW_FREQUENCY_GAIN,
                                                       gp::DEFAULT_REAR_GAIN);
        models::ApplyOutputGain(main, static_cast<int32_t>(design::OutputGainWord(RAISED_DECIBELS)));
        model.push_back(main);
    }
    Difference difference = Compare(program, model);
    Report(result == apu::Result::SUCCESS && difference.words == 0, "+6 dB", "%d words differ (largest %ld)", difference.words,
           static_cast<long>(difference.largest));
    apu::Result set = apu::SetOutputGain(0.0f);
    Report(set == apu::Result::SUCCESS && apu::GetOutputGain() == 0.0f, "set 0 dB", "result %d", static_cast<int>(set));
}

// The decay time to -60 dB (Schroeder, -5 to -35 dB) of an impulse response.
float DecayTime(const std::vector<models::StereoFrame> &output)
{
    std::vector<double> energy;
    for (const models::StereoFrame &frame : output) {
        for (int sample = 0; sample < models::FRAME_SAMPLES; sample++) {
            double left = frame[0][sample];
            double right = frame[1][sample];
            energy.push_back(left * left + right * right);
        }
    }
    std::vector<double> remaining(energy.size() + 1, 0.0);
    for (size_t index = energy.size(); index-- > 0;)
        remaining[index] = remaining[index + 1] + energy[index];
    if (remaining[0] <= 0.0)
        return 0.0f;
    size_t start = 0;
    for (size_t index = 0; index < energy.size(); index++) {
        double level = 10.0 * std::log10(remaining[index] / remaining[0] + 1e-30);
        if (start == 0 && level < -5.0)
            start = index;
        if (level < -35.0)
            return static_cast<float>(2.0 * static_cast<double>(index - start) / 48000.0);
    }
    return 0.0f;
}

void TestReverb()
{
    status::Begin("reverb");
    const apu::ReverbPreset presets[] = {apu::ReverbPreset::GENERIC, apu::ReverbPreset::CAVE, apu::ReverbPreset::UNDERWATER, apu::ReverbPreset::PLATE};
    for (apu::ReverbPreset preset : presets) {
        apu::Result set = apu::SetReverbPreset(preset);
        Input input = Noise(12, 200, 30, 0x200000, {10, 11});
        apu::Result result;
        std::vector<models::StereoFrame> program = Run(input, &result);
        design::Layout layout{};
        static_cast<void>(design::LayoutOfReverb(&layout));
        std::vector<uint32_t> parameters(layout.parameterWords);
        std::vector<uint32_t> state(layout.stateWords);
        design::EncodeReverbParameters(apu::GetReverbPreset(preset), ANY_PLACEMENT, parameters.data());
        design::EncodeReverbState(ANY_PLACEMENT, state.data());
        // The reverb's state is new when a preset is first set, and a change keeps it: after the first preset the model
        // starts from the program's output only (its delay lines hold the earlier presets' noise), so only the first is
        // compared word for word.
        if (preset == presets[0]) {
            models::Reverb model(parameters.data(), state.data());
            std::vector<models::StereoFrame> modelled;
            for (const models::Mixbuf &frame : input.frames) {
                models::StereoFrame bus{frame[10], frame[11]};
                model.Process(bus);
                modelled.push_back(bus);
            }
            Difference difference = Compare(program, modelled);
            Report(set == apu::Result::SUCCESS && result == apu::Result::SUCCESS && difference.words == 0, "reverb",
                   "%s: %s, %d words differ (largest %ld, first at frame %d word %d)", apu::DescribeReverbPreset(preset), apu::DescribeResult(result),
                   difference.words, static_cast<long>(difference.largest), difference.firstFrame, difference.firstSample);
        } else {
            Report(set == apu::Result::SUCCESS && result == apu::Result::SUCCESS && !program.empty(), "reverb", "%s: set and running",
                   apu::DescribeReverbPreset(preset));
        }
        apu::EffectStatistics statistics{};
        static_cast<void>(apu::GetEffectStatistics(&statistics));
        Information("reverb %s: estimated %lu cycles a frame", apu::DescribeReverbPreset(preset), static_cast<unsigned long>(statistics.estimatedCycles));
    }
    // A fresh reverb, an impulse, its decay.
    static_cast<void>(apu::DisableReverb());
    apu::I3DL2Reverb reverb = apu::GetReverbPreset(apu::ReverbPreset::GENERIC);
    reverb.decayTime = 1.0f;
    reverb.decayHfRatio = 1.0f;
    reverb.roomHf = 0;
    apu::Result set = apu::SetReverb(reverb);
    Input impulse = Noise(12, 2000, 0, 0, {});
    impulse.frames[0][10][0] = 0x200000;
    impulse.frames[0][11][0] = 0x200000;
    apu::Result result;
    std::vector<models::StereoFrame> program = Run(impulse, &result);
    float decay = DecayTime(program);
    Report(set == apu::Result::SUCCESS && result == apu::Result::SUCCESS && std::fabs(decay - 1.0f) < 0.2f, "reverb decay time",
           "asked 1.00 s, measured %.2f s (%s, %s)", decay, apu::DescribeResult(set), apu::DescribeResult(result));
    static_cast<void>(apu::DisableReverb());
}

void TestEffects()
{
    status::Begin("effects");
    for (uint32_t type = 0; type < apu::EFFECT_TYPE_COUNT; type++) {
        for (int variant = 0; variant < 2; variant++) {
            apu::EffectParameters parameters = apu::DefaultEffectParameters(static_cast<apu::EffectType>(type));
            if (variant == 1) {
                switch (parameters.type) {
                case apu::EffectType::CHORUS:
                    parameters.chorus = apu::ChorusParameters{70.0f, 80.0f, -40.0f, 7.0f, apu::Waveform::TRIANGLE, 9.0f, -90};
                    break;
                case apu::EffectType::COMPRESSOR:
                    parameters.compressor = apu::CompressorParameters{12.0f, 0.01f, 50.0f, -40.0f, 20.0f};
                    break;
                case apu::EffectType::DISTORTION:
                    parameters.distortion = apu::DistortionParameters{-6.0f, 100.0f, 800.0f, 3000.0f, 3000.0f};
                    break;
                case apu::EffectType::ECHO:
                    parameters.echo = apu::EchoParameters{40.0f, 60.0f, 3.0f, 7.0f, true};
                    break;
                case apu::EffectType::FLANGER:
                    parameters.flanger = apu::FlangerParameters{50.0f, 100.0f, 90.0f, 9.0f, apu::Waveform::SINE, 4.0f, 180};
                    break;
                case apu::EffectType::GARGLE:
                    parameters.gargle = apu::GargleParameters{700.0f, apu::Waveform::SQUARE};
                    break;
                case apu::EffectType::PARAMETRIC_EQUALIZER:
                    parameters.equalizer = apu::ParametricEqualizerParameters{120.0f, 36.0f, 15.0f};
                    break;
                }
            }
            Encoded encoded = Encode(parameters);
            char name[64];
            std::snprintf(name, sizeof(name), "%s %s", apu::DescribeEffectType(parameters.type), variant == 0 ? "(defaults)" : "(second setting)");
            status::SetDetail("%s", name);
            switch (parameters.type) {
            case apu::EffectType::ECHO:
                static_cast<void>(CheckEffect(name, parameters, models::Echo(encoded.parameters.data(), encoded.state.data())));
                break;
            case apu::EffectType::CHORUS:
            case apu::EffectType::FLANGER:
                static_cast<void>(CheckEffect(name, parameters, models::ModulatedDelay(encoded.parameters.data(), encoded.layout.ringWords)));
                break;
            case apu::EffectType::COMPRESSOR:
                static_cast<void>(CheckEffect(name, parameters, models::Compressor(encoded.parameters.data(), encoded.state.data())));
                break;
            case apu::EffectType::DISTORTION:
                static_cast<void>(CheckEffect(name, parameters, models::Distortion(encoded.parameters.data())));
                break;
            case apu::EffectType::PARAMETRIC_EQUALIZER:
                static_cast<void>(CheckEffect(name, parameters, models::Equalizer(encoded.parameters.data())));
                break;
            case apu::EffectType::GARGLE:
                static_cast<void>(CheckEffect(name, parameters, models::Gargle(encoded.parameters.data())));
                break;
            }
        }
    }
}

// A change of parameters takes effect: a gargle changed from a 20 Hz triangle to a 300 Hz square gates the noise on
// and off every 80 samples (its phase carries over, so the count of silent runs is what is checked); and a hundred
// changes in a row are each taken in time.
void TestParameterChanges()
{
    status::Begin("parameter changes");
    apu::EffectParameters parameters = apu::DefaultEffectParameters(apu::EffectType::GARGLE);
    apu::Effect effect{};
    static_cast<void>(apu::AddEffect(apu::EffectChain::SUBMIX_1, parameters, &effect));
    auto start = std::chrono::steady_clock::now();
    int taken = 0;
    for (int change = 0; change < 100; change++) {
        parameters.gargle.rate = 20.0f + static_cast<float>(change);
        if (apu::SetEffectParameters(effect, parameters) == apu::Result::SUCCESS)
            taken++;
    }
    double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    Report(taken == 100, "parameter changes", "%d of 100 taken, %.2f ms each", taken, milliseconds / 100.0);
    parameters.gargle = apu::GargleParameters{300.0f, apu::Waveform::SQUARE};
    apu::Result set = apu::SetEffectParameters(effect, parameters);
    Input input = Noise(14, 100, 41, 0x300000, {12, 13});
    apu::Result result;
    std::vector<models::StereoFrame> program = Run(input, &result);
    // Silent runs: 8 or more zero samples in a row (noise is never zero that long).
    int runs = 0;
    int zeros = 0;
    for (const models::StereoFrame &frame : program) {
        for (int32_t sample : frame[0]) {
            zeros = sample == 0 ? zeros + 1 : 0;
            if (zeros == 8)
                runs++;
        }
    }
    // 3200 samples at 300 Hz: 20 periods, so 20 silent half periods (one more or less at the ends).
    Report(set == apu::Result::SUCCESS && result == apu::Result::SUCCESS && runs >= 19 && runs <= 21, "parameter change",
           "gargle 300 Hz square after the change: %d silent runs in 3200 samples (20 expected)", runs);
    static_cast<void>(apu::RemoveEffect(effect));
}

// Stops and starts the APU with the reverb and an echo on, five times: the program runs each time.
void TestStartAndStop()
{
    status::Begin("start and stop with effects");
    int good = 0;
    for (int round = 0; round < 5; round++) {
        static_cast<void>(apu::SetReverbPreset(apu::ReverbPreset::HALLWAY));
        apu::Effect echo{};
        static_cast<void>(apu::AddEffect(apu::EffectChain::MASTER, apu::DefaultEffectParameters(apu::EffectType::ECHO), &echo));
        apu::Shutdown();
        if (apu::Initialize() != apu::Result::SUCCESS)
            continue;
        apu::EffectStatistics statistics{};
        static_cast<void>(apu::GetEffectStatistics(&statistics));
        Input input = Noise(10, 20, 5, 0x100000, {0, 1});
        apu::Result result;
        std::vector<models::StereoFrame> program = Run(input, &result);
        if (statistics.running && result == apu::Result::SUCCESS)
            good++;
    }
    Report(good == 5, "start and stop", "%d of 5 restarts ran the program and its test frames", good);
}

// The frame's headroom: the most extra cycles a frame with no frame skipped, with a reverb, an echo, a chorus and a
// compressor on (xemu runs the DSP with no cycle budget: there it never skips).
// The most extra cycles a frame with no frame skipped (to 500), searched with SetEffectLoadTest.
uint32_t MeasureHeadroom()
{
    uint32_t low = 0;
    uint32_t high = 120000;
    while (high - low > 500) {
        uint32_t middle = (low + high) / 2;
        static_cast<void>(apu::SetEffectLoadTest(middle));
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        apu::EffectStatistics before{};
        static_cast<void>(apu::GetEffectStatistics(&before));
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        apu::EffectStatistics after{};
        static_cast<void>(apu::GetEffectStatistics(&after));
        if (after.framesSkipped > before.framesSkipped)
            high = middle;
        else
            low = middle;
    }
    static_cast<void>(apu::SetEffectLoadTest(0));
    return low;
}

// The cost of each part on the console: the headroom with nothing on, then with one part on (the difference is its
// cost), beside the estimate the driver uses.
void TestCosts()
{
    status::Begin("costs");
    uint32_t bare = MeasureHeadroom();
    apu::EffectStatistics statistics{};
    static_cast<void>(apu::GetEffectStatistics(&statistics));
    Information("cost: the program alone %lu cycles a frame (budget - headroom %lu; estimated %lu)",
                static_cast<unsigned long>(statistics.cycleBudget > bare ? statistics.cycleBudget - bare : 0), static_cast<unsigned long>(bare),
                static_cast<unsigned long>(statistics.estimatedCycles));
    static_cast<void>(apu::SetReverbPreset(apu::ReverbPreset::CONCERT_HALL));
    uint32_t headroom = MeasureHeadroom();
    static_cast<void>(apu::GetEffectStatistics(&statistics));
    Information("cost: reverb %ld cycles a frame (estimated with the program %lu)", static_cast<long>(bare) - static_cast<long>(headroom),
                static_cast<unsigned long>(statistics.estimatedCycles));
    static_cast<void>(apu::DisableReverb());
    const apu::EffectType types[] = {apu::EffectType::CHORUS, apu::EffectType::ECHO, apu::EffectType::COMPRESSOR, apu::EffectType::DISTORTION,
                                     apu::EffectType::PARAMETRIC_EQUALIZER, apu::EffectType::GARGLE};
    for (apu::EffectType type : types) {
        apu::Effect effect{};
        static_cast<void>(apu::AddEffect(apu::EffectChain::MASTER, apu::DefaultEffectParameters(type), &effect));
        headroom = MeasureHeadroom();
        static_cast<void>(apu::GetEffectStatistics(&statistics));
        Information("cost: %s on the master chain %ld cycles a frame (estimated with the program %lu)", apu::DescribeEffectType(type),
                    static_cast<long>(bare) - static_cast<long>(headroom), static_cast<unsigned long>(statistics.estimatedCycles));
        static_cast<void>(apu::RemoveEffect(effect));
    }
}

void TestHeadroom()
{
    status::Begin("cycle budget");
    static_cast<void>(apu::SetReverbPreset(apu::ReverbPreset::CONCERT_HALL));
    apu::Effect effects[3]{};
    static_cast<void>(apu::AddEffect(apu::EffectChain::MASTER, apu::DefaultEffectParameters(apu::EffectType::ECHO), &effects[0]));
    static_cast<void>(apu::AddEffect(apu::EffectChain::SUBMIX_1, apu::DefaultEffectParameters(apu::EffectType::CHORUS), &effects[1]));
    static_cast<void>(apu::AddEffect(apu::EffectChain::MASTER, apu::DefaultEffectParameters(apu::EffectType::COMPRESSOR), &effects[2]));
    apu::EffectStatistics statistics{};
    static_cast<void>(apu::GetEffectStatistics(&statistics));
    uint32_t low = 0;
    uint32_t high = 120000;
    while (high - low > 500) {
        uint32_t middle = (low + high) / 2;
        static_cast<void>(apu::SetEffectLoadTest(middle));
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        apu::EffectStatistics before{};
        static_cast<void>(apu::GetEffectStatistics(&before));
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        apu::EffectStatistics after{};
        static_cast<void>(apu::GetEffectStatistics(&after));
        if (after.framesSkipped > before.framesSkipped)
            high = middle;
        else
            low = middle;
    }
    static_cast<void>(apu::SetEffectLoadTest(0));
    Information("headroom with reverb, echo, chorus and compressor: %lu extra cycles a frame without skipping (estimated work %lu of %lu; work = budget - "
                "headroom on a console)",
                static_cast<unsigned long>(low), static_cast<unsigned long>(statistics.estimatedCycles), static_cast<unsigned long>(statistics.cycleBudget));
    if (low >= 119000)
        status::Report(status::Verdict::DEVIATION, "apu_effects: DEVIATION headroom never ran out (xemu: no cycle budget)\n");
    else
        Report(low + statistics.estimatedCycles > 70000 && low + statistics.estimatedCycles < 100000, "cycle budget",
               "headroom %lu + estimated work %lu = %lu (about 88 800 expected)", static_cast<unsigned long>(low),
               static_cast<unsigned long>(statistics.estimatedCycles), static_cast<unsigned long>(low + statistics.estimatedCycles));
    for (apu::Effect &effect : effects)
        static_cast<void>(apu::RemoveEffect(effect));
    static_cast<void>(apu::DisableReverb());
}

// The HRTF outputs with a left-only filter: which of mixbins 6-9 carry the left ear (still an open question).
void TestHrtfEars()
{
    status::Begin("HRTF ears");
    static std::vector<int16_t> noise(48000);
    std::mt19937 random(9);
    for (int16_t &sample : noise)
        sample = static_cast<int16_t>(static_cast<int32_t>(random() % 16000) - 8000);
    apu::Voice voice;
    if (apu::CreateVoice(voice, {48000, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_3D}) != apu::Result::SUCCESS) {
        Report(false, "HRTF ears", "no 3D voice");
        return;
    }
    static const apu::Buffer buffer{noise.data(), static_cast<uint32_t>(noise.size() * sizeof(int16_t))};
    apu::HrtfFilter filter{};
    filter.left[0] = 100;
    static_cast<void>(apu::SetHrtfFilter(0, filter));
    bool playing = apu::SubmitBuffer(voice, buffer) == apu::Result::SUCCESS && apu::SetLooping(voice, true) == apu::Result::SUCCESS
                   && apu::SetHrtfTarget(voice, 0) == apu::Result::SUCCESS && apu::StartVoice(voice) == apu::Result::SUCCESS;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    // MIXBUF through the GP's window (X:$1400 + 32 n), read while the DSP runs.
    double energy[4] = {};
    for (int read = 0; read < 300; read++) {
        for (int bin = 0; bin < 4; bin++) {
            for (int sample = 0; sample < 32; sample++) {
                auto word = *reinterpret_cast<volatile uint32_t *>(0xFE830000 + 4 * (0x1400 + 32 * (6 + bin) + sample));
                double value = static_cast<double>(models::SignExtend(word & 0xFFFFFF));
                energy[bin] += value * value;
            }
        }
        std::this_thread::sleep_for(std::chrono::microseconds(700));
    }
    static_cast<void>(apu::StopVoice(voice));
    apu::DestroyVoice(voice);
    double rms[4];
    for (int bin = 0; bin < 4; bin++)
        rms[bin] = std::sqrt(energy[bin] / (300.0 * 32.0)) / 8388608.0;
    Information("HRTF left-only filter, mixbin RMS: 6 %.5f, 7 %.5f, 8 %.5f, 9 %.5f (the left ear's outputs carry it)", rms[0], rms[1], rms[2], rms[3]);
    Report(playing, "HRTF ears", "a 3D voice with a left-only filter played (see the INFO line)");
}

}  // namespace

int main()
{
    status::Start("apu_effects", 11);
    if (apu::Initialize() != apu::Result::SUCCESS) {
        Report(false, "start", "Initialize failed");
        status::Finish();
        return 1;
    }
    TestRunning();
    TestTransfers();
    TestOutputGain();
    TestFolds();
    TestReverb();
    TestEffects();
    TestParameterChanges();
    TestStartAndStop();
    TestHeadroom();
    TestCosts();
    TestHrtfEars();
    apu::Shutdown();
    std::printf("apu_effects: %s (%d failures)\n", failures == 0 ? "ALL PASS" : "DONE", failures);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
