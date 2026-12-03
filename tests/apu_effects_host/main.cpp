// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The GP program's tests on the build machine: the program (src/audio/dsp/effects.out) runs frame by frame on
// tools/dsp_frame_runner, configured with the words the driver's design code makes (src/audio/apu/effect_design.cpp),
// and its output is compared word for word with the reference models (tests/common/effect_models.cpp); the effects'
// designs are checked against their parameters' meanings; and each part's cost in DSP cycles a frame is printed (the
// numbers effect_design.cpp's layouts carry). Each check prints "apu_effects_host: PASS ..." or "... FAIL ..."; the run
// fails when one fails.
//
// usage: apu_effects_host RUNNER PROGRAM PASSTHROUGH WORK_DIRECTORY

#include "audio/apu/effect_design.hpp"

#include <algorithm>
#include "audio/dsp/effects_symbols.h"
#include "effect_models.hpp"

#include <cinttypes>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <numbers>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace gp = xodk::audio::apu::gp;
namespace design = xodk::audio::apu::design;
namespace models = tests::effect_models;

namespace {

int failures = 0;
std::string runner;
std::string program;
std::string passthrough;
std::string work;

void Report(bool passed, const char *check, const char *format, ...) __attribute__((format(printf, 3, 4)));

void Report(bool passed, const char *check, const char *format, ...)
{
    if (!passed)
        failures++;
    char detail[400];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(detail, sizeof(detail), format, arguments);
    va_end(arguments);
    std::printf("apu_effects_host: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail);
}

// --- Running the program

// The cycles of the frames a scenario ran.
struct CycleSummary {
    uint32_t smallest = 0;
    uint32_t mean = 0;
    uint32_t largest = 0;
};

// A scenario for the frame runner: its commands, written to a file and run.
class Scenario {
public:
    explicit Scenario(const std::string &name)
        : name(name)
    {
        Line("program " + program);
        Line("boot");
    }

    void Line(const std::string &line)
    {
        text << line << "\n";
    }

    void WriteX(uint32_t address, uint32_t value)
    {
        char line[64];
        std::snprintf(line, sizeof(line), "write X %u %u", address, value & 0xFFFFFF);
        Line(line);
    }

    void WriteY(uint32_t address, uint32_t value)
    {
        char line[64];
        std::snprintf(line, sizeof(line), "write Y %u %u", address, value & 0xFFFFFF);
        Line(line);
    }

    // A staging word at its LIVE address (the driver's shadow addresses).
    void WriteConfiguration(uint32_t liveAddress, uint32_t value)
    {
        WriteX(liveAddress - gp::LIVE + gp::STAGING, value);
    }

    std::string Path(const std::string &suffix) const
    {
        return work + "/" + name + suffix;
    }

    // Runs it; false when the runner failed. The cycles of the frames it ran go to cycles.
    bool Run(CycleSummary *cycles = nullptr)
    {
        std::string scenario = Path(".txt");
        std::ofstream(scenario) << text.str();
        std::string output = Path(".log");
        std::string command = runner + " " + scenario + " > " + output + " 2>&1";
        int status = std::system(command.c_str());
        std::ifstream log(output);
        std::string line;
        while (std::getline(log, line)) {
            unsigned frames = 0;
            unsigned smallest = 0;
            unsigned mean = 0;
            unsigned largest = 0;
            if (cycles != nullptr && std::sscanf(line.c_str(), "frames %u cycles min %u mean %u max %u", &frames, &smallest, &mean, &largest) == 4)
                *cycles = CycleSummary{smallest, mean, largest};
            if (status != 0)
                std::printf("    %s\n", line.c_str());
        }
        return status == 0;
    }

private:
    std::string name;
    std::ostringstream text;
};

// Random MIXBUF frames: every mixbin noise at up to half scale (as the voice processor's -6 dB headroom leaves it).
std::vector<models::Mixbuf> RandomFrames(int count, uint32_t seed, int32_t amplitude = 0x400000)
{
    std::mt19937 random(seed);
    std::uniform_int_distribution<int32_t> sample(-amplitude, amplitude - 1);
    std::vector<models::Mixbuf> frames(count);
    for (models::Mixbuf &frame : frames) {
        for (auto &mixbin : frame) {
            for (int32_t &value : mixbin)
                value = sample(random);
        }
    }
    return frames;
}

void WriteFrames(const std::string &path, const std::vector<models::Mixbuf> &frames)
{
    std::ofstream file(path, std::ios::binary);
    for (const models::Mixbuf &frame : frames) {
        for (const auto &mixbin : frame) {
            for (int32_t value : mixbin) {
                uint32_t word = static_cast<uint32_t>(value) & 0xFFFFFF;
                file.write(reinterpret_cast<const char *>(&word), sizeof(word));
            }
        }
    }
}

// A recorded run: each frame's cycles and OUTPUT.
struct Recording {
    std::vector<uint32_t> cycles;
    std::vector<models::StereoFrame> output;
};

Recording ReadRecording(const std::string &path)
{
    Recording recording;
    std::ifstream file(path, std::ios::binary);
    while (true) {
        uint32_t cycles = 0;
        int32_t words[2 * models::FRAME_SAMPLES];
        if (!file.read(reinterpret_cast<char *>(&cycles), sizeof(cycles)) || !file.read(reinterpret_cast<char *>(words), sizeof(words)))
            break;
        models::StereoFrame frame;
        for (int index = 0; index < 2 * models::FRAME_SAMPLES; index++)
            frame[index / models::FRAME_SAMPLES][index % models::FRAME_SAMPLES] = words[index];
        recording.cycles.push_back(cycles);
        recording.output.push_back(frame);
    }
    return recording;
}

// Counts the words two runs of frames differ in (from first on), and the largest difference.
struct Difference {
    int words = 0;
    int32_t largest = 0;
    size_t firstFrame = 0;
    int firstSide = 0;
    int firstSample = 0;
    int32_t firstProgram = 0;
    int32_t firstModel = 0;
};

Difference Compare(const std::vector<models::StereoFrame> &program, const std::vector<models::StereoFrame> &model, size_t first = 0)
{
    Difference difference;
    for (size_t frame = first; frame < program.size() && frame < model.size(); frame++) {
        for (int side = 0; side < 2; side++) {
            for (int sample = 0; sample < models::FRAME_SAMPLES; sample++) {
                int32_t delta = std::abs(program[frame][side][sample] - model[frame][side][sample]);
                if (delta == 0)
                    continue;
                if (difference.words == 0) {
                    difference.firstFrame = frame;
                    difference.firstSide = side;
                    difference.firstSample = sample;
                    difference.firstProgram = program[frame][side][sample];
                    difference.firstModel = model[frame][side][sample];
                }
                difference.words++;
                difference.largest = std::max(difference.largest, delta);
            }
        }
    }
    return difference;
}

// --- The framework

// The program and Ryzee119's passthrough give the same output from the same mixbins (stereo, no effects).
void TestPassthroughParity()
{
    std::vector<models::Mixbuf> frames = RandomFrames(100, 1);
    std::string input = work + "/parity_input.bin";
    WriteFrames(input, frames);
    std::string outputs[2];
    const std::string *programs[2] = {&passthrough, &program};
    for (int which = 0; which < 2; which++) {
        Scenario scenario(which == 0 ? "parity_passthrough" : "parity_program");
        scenario.Line("program " + *programs[which]);
        scenario.Line("boot");
        scenario.Line("input " + input);
        scenario.Line("run 100");
        outputs[which] = scenario.Path(".fifo");
        scenario.Line("fifo " + outputs[which]);
        if (!scenario.Run()) {
            Report(false, "passthrough parity", "the runner failed");
            return;
        }
    }
    std::ifstream first(outputs[0], std::ios::binary);
    std::ifstream second(outputs[1], std::ios::binary);
    std::string firstBytes((std::istreambuf_iterator<char>(first)), std::istreambuf_iterator<char>());
    std::string secondBytes((std::istreambuf_iterator<char>(second)), std::istreambuf_iterator<char>());
    Report(firstBytes == secondBytes && firstBytes.size() == 100 * 128, "passthrough parity", "%zu and %zu bytes of FIFO output, %s",
           firstBytes.size(), secondBytes.size(), firstBytes == secondBytes ? "identical" : "different");
}

// Runs frames through the program in a speaker mode and compares OUTPUT with the fold's model.
void TestFold(models::OutputMode mode, const char *name)
{
    std::vector<models::Mixbuf> frames = RandomFrames(50, 2 + static_cast<uint32_t>(mode));
    std::string input = work + "/fold_input.bin";
    WriteFrames(input, frames);
    Scenario scenario(std::string("fold_") + name);
    scenario.WriteConfiguration(gp::LIVE + gp::CONFIGURATION_OUTPUT_MODE, static_cast<uint32_t>(mode));
    scenario.Line("commit");
    scenario.Line("input " + input);
    scenario.Line("record " + scenario.Path(".record"));
    scenario.Line("run 50");
    CycleSummary cycles;
    if (!scenario.Run(&cycles)) {
        Report(false, "fold", "%s: the runner failed", name);
        return;
    }
    Recording recording = ReadRecording(scenario.Path(".record"));
    std::vector<models::StereoFrame> model;
    for (const models::Mixbuf &frame : frames)
        model.push_back(models::FoldMainMix(frame, mode, gp::DEFAULT_CENTRE_GAIN, gp::DEFAULT_LOW_FREQUENCY_GAIN, gp::DEFAULT_REAR_GAIN));
    Difference difference = Compare(recording.output, model);
    Report(recording.output.size() == 50 && difference.words == 0, "fold", "%s: %zu frames, %d words differ (largest %" PRId32 "), %u cycles a frame",
           name, recording.output.size(), difference.words, difference.largest, cycles.mean);
}

// The output gain at +6 and +12 dB on loud frames: each OUTPUT word is the fold's times the gain, saturated.
void TestOutputGain()
{
    std::vector<models::Mixbuf> frames = RandomFrames(30, 10, 0x100000);
    std::string input = work + "/output_gain_input.bin";
    WriteFrames(input, frames);
    for (float decibels : {6.0f, 12.0f}) {
        uint32_t gainWord = design::OutputGainWord(decibels);
        Scenario scenario("output_gain_" + std::to_string(static_cast<int>(decibels)));
        scenario.WriteConfiguration(gp::LIVE + gp::CONFIGURATION_OUTPUT_GAIN, gainWord);
        scenario.Line("commit");
        scenario.Line("input " + input);
        scenario.Line("record " + scenario.Path(".record"));
        scenario.Line("run 30");
        CycleSummary cycles;
        if (!scenario.Run(&cycles)) {
            Report(false, "output gain", "%+.0f dB: the runner failed", decibels);
            return;
        }
        Recording recording = ReadRecording(scenario.Path(".record"));
        std::vector<models::StereoFrame> model;
        for (const models::Mixbuf &frame : frames) {
            models::StereoFrame main = models::FoldMainMix(frame, models::OutputMode::STEREO, gp::DEFAULT_CENTRE_GAIN, gp::DEFAULT_LOW_FREQUENCY_GAIN,
                                                           gp::DEFAULT_REAR_GAIN);
            models::ApplyOutputGain(main, static_cast<int32_t>(gainWord));
            model.push_back(main);
        }
        Difference difference = Compare(recording.output, model);
        Report(recording.output.size() == 30 && difference.words == 0, "output gain",
               "%+.0f dB (word %06X): %d words differ (largest %" PRId32 "), %u cycles a frame", decibels, gainWord, difference.words, difference.largest,
               cycles.mean);
    }
}

// Writes a chain entry into the staging block: count slots of routine with no parameters, its input mixbins, output
// gain and reverb send.
void WriteChain(Scenario &scenario, uint32_t chain, uint32_t count, uint32_t routine, uint32_t inputLeft, uint32_t inputRight, uint32_t mode,
                uint32_t outputGain, uint32_t send)
{
    uint32_t entry = gp::LIVE + gp::CONFIGURATION_CHAINS + chain * gp::CHAIN_WORDS;
    scenario.WriteConfiguration(entry + gp::CHAIN_SLOT_COUNT, count);
    scenario.WriteConfiguration(entry + gp::CHAIN_INPUT_LEFT, inputLeft);
    scenario.WriteConfiguration(entry + gp::CHAIN_INPUT_RIGHT, inputRight);
    scenario.WriteConfiguration(entry + gp::CHAIN_MODE, mode);
    scenario.WriteConfiguration(entry + gp::CHAIN_OUTPUT_GAIN, outputGain);
    scenario.WriteConfiguration(entry + gp::CHAIN_SEND_GAIN, send);
    for (uint32_t slot = 0; slot < count; slot++)
        scenario.WriteConfiguration(entry + gp::CHAIN_SLOTS + slot * gp::CHAIN_SLOT_WORDS, routine);
}

uint32_t MixbinAddress(uint32_t mixbin)
{
    return gp::MIXBUF + mixbin * gp::MIXBIN_WORDS;
}

// Four submix chains with empty effects: the main mix gets each submix at its gain; and the cost of a chain.
void TestSubmixChains()
{
    std::vector<models::Mixbuf> frames = RandomFrames(40, 10, 0x100000);
    std::string input = work + "/chains_input.bin";
    WriteFrames(input, frames);
    const uint32_t gains[4] = {design::GainWord(1.0f), design::GainWord(0.5f), design::GainWord(1.5f), design::GainWord(0.25f)};
    CycleSummary cycles[5];
    Recording recording;
    for (uint32_t chains = 0; chains <= 4; chains++) {
        Scenario scenario("chains_" + std::to_string(chains));
        for (uint32_t chain = 0; chain < chains; chain++) {
            WriteChain(scenario, chain, 1, gp::ROUTINE_EFFECT_NONE, MixbinAddress(12 + 2 * chain), MixbinAddress(13 + 2 * chain), gp::CHAIN_MODE_MIX,
                       gains[chain], 0);
        }
        scenario.Line("commit");
        scenario.Line("input " + input);
        scenario.Line("record " + scenario.Path(".record"));
        scenario.Line("run 40");
        if (!scenario.Run(&cycles[chains])) {
            Report(false, "submix chains", "the runner failed with %u chains", chains);
            return;
        }
        if (chains == 4)
            recording = ReadRecording(scenario.Path(".record"));
    }
    std::vector<models::StereoFrame> model;
    for (const models::Mixbuf &frame : frames) {
        models::StereoFrame main = models::FoldMainMix(frame, models::OutputMode::STEREO, gp::DEFAULT_CENTRE_GAIN, gp::DEFAULT_LOW_FREQUENCY_GAIN,
                                                       gp::DEFAULT_REAR_GAIN);
        for (uint32_t chain = 0; chain < 4; chain++) {
            models::StereoFrame submix{frame[12 + 2 * chain], frame[13 + 2 * chain]};
            models::MixChain(main, submix, static_cast<int32_t>(gains[chain]));
        }
        model.push_back(main);
    }
    Difference difference = Compare(recording.output, model);
    Report(difference.words == 0, "submix chains", "4 chains at gains 1, 0.5, 1.5, 0.25: %d words differ (largest %" PRId32 ")", difference.words,
           difference.largest);
    std::printf("apu_effects_host: cycles a frame: no chain %u, 1 chain %u, 2 %u, 3 %u, 4 %u (a chain with an empty effect: %u)\n", cycles[0].mean,
                cycles[1].mean, cycles[2].mean, cycles[3].mean, cycles[4].mean, (cycles[4].mean - cycles[0].mean) / 4);
}

// --- Effects as the driver places them

// Where the tests put an effect's memory: its parameters first in the configuration's blocks, its state at the start
// of the X pool, its rings at the start of Y, its scratch lines after the program's two pages.
constexpr design::Placement PLACEMENT{gp::LIVE + gp::CONFIGURATION_BLOCKS, gp::X_POOL, gp::Y_POOL, 0x2000};

// An effect ready for a scenario: its routine, its parameter and state words.
struct PlacedEffect {
    uint32_t routine = 0;
    std::vector<uint32_t> parameters;
    std::vector<uint32_t> state;
    uint32_t cycles = 0;
};

PlacedEffect PlaceReverb(const xodk::audio::apu::I3DL2Reverb &reverb)
{
    design::Layout layout{};
    (void)design::LayoutOfReverb(&layout);
    PlacedEffect effect;
    effect.routine = layout.routine;
    effect.cycles = layout.cycles;
    effect.parameters.assign(layout.parameterWords, 0);
    effect.state.assign(layout.stateWords, 0);
    design::EncodeReverbParameters(reverb, PLACEMENT, effect.parameters.data());
    design::EncodeReverbState(PLACEMENT, effect.state.data());
    return effect;
}

// Writes the effect's state into X (as the driver does before the commit that adds it) and its parameters into the
// staging block, and puts it alone on chain, reading inputs, its output into the main mix at unity.
void Install(Scenario &scenario, const PlacedEffect &effect, uint32_t chain, uint32_t inputLeft, uint32_t inputRight)
{
    for (size_t word = 0; word < effect.state.size(); word++)
        scenario.WriteX(PLACEMENT.state + static_cast<uint32_t>(word), effect.state[word]);
    for (size_t word = 0; word < effect.parameters.size(); word++)
        scenario.WriteConfiguration(PLACEMENT.parameters + static_cast<uint32_t>(word), effect.parameters[word]);
    WriteChain(scenario, chain, 1, effect.routine, inputLeft, inputRight, gp::CHAIN_MODE_MIX, design::GainWord(1.0f), 0);
    uint32_t slot = gp::LIVE + gp::CONFIGURATION_CHAINS + chain * gp::CHAIN_WORDS + gp::CHAIN_SLOTS;
    scenario.WriteConfiguration(slot + 1, PLACEMENT.parameters);
    scenario.WriteConfiguration(slot + 2, PLACEMENT.state);
}

// Frames whose only signal is in two mixbins: stereo[side][time] for side 0 in left, 1 in right.
std::vector<models::Mixbuf> FramesOf(const std::vector<int32_t> &left, const std::vector<int32_t> &right, uint32_t leftMixbin, uint32_t rightMixbin)
{
    size_t frames = (std::max(left.size(), right.size()) + models::FRAME_SAMPLES - 1) / models::FRAME_SAMPLES;
    std::vector<models::Mixbuf> result(frames);
    for (size_t frame = 0; frame < frames; frame++) {
        for (int sample = 0; sample < models::FRAME_SAMPLES; sample++) {
            size_t time = frame * models::FRAME_SAMPLES + sample;
            result[frame][leftMixbin][sample] = time < left.size() ? left[time] : 0;
            result[frame][rightMixbin][sample] = time < right.size() ? right[time] : 0;
        }
    }
    return result;
}

// The decay time to -60 dB of an impulse response (left and right), from the Schroeder integral's slope between -5 and
// -35 dB.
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
    size_t end = 0;
    for (size_t index = 0; index < energy.size(); index++) {
        double level = 10.0 * std::log10(remaining[index] / remaining[0] + 1e-30);
        if (start == 0 && level < -5.0)
            start = index;
        if (end == 0 && level < -35.0) {
            end = index;
            break;
        }
    }
    if (end <= start)
        return 0.0f;
    return static_cast<float>(2.0 * static_cast<double>(end - start) / design::SAMPLE_RATE);
}

// Runs the reverb on frames (in the reverb bus, mixbins 10 and 11) and on its model; returns the program's output and
// the model's, and the program's cycles a frame.
bool RunReverb(const char *name, const xodk::audio::apu::I3DL2Reverb &reverb, const std::vector<models::Mixbuf> &frames,
               std::vector<models::StereoFrame> *programOutput, std::vector<models::StereoFrame> *modelOutput, CycleSummary *cycles)
{
    PlacedEffect effect = PlaceReverb(reverb);
    std::string input = work + "/" + name + "_input.bin";
    WriteFrames(input, frames);
    Scenario scenario(name);
    Install(scenario, effect, gp::CHAIN_REVERB, gp::REVERB_BUS_LEFT, gp::REVERB_BUS_RIGHT);
    scenario.WriteConfiguration(gp::LIVE + gp::CONFIGURATION_REVERB_BUS, 1);
    scenario.Line("commit");
    scenario.Line("input " + input);
    scenario.Line("record " + scenario.Path(".record"));
    scenario.Line("run " + std::to_string(frames.size()));
    if (!scenario.Run(cycles))
        return false;
    *programOutput = ReadRecording(scenario.Path(".record")).output;
    models::Reverb model(effect.parameters.data(), effect.state.data());
    modelOutput->clear();
    for (const models::Mixbuf &frame : frames) {
        models::StereoFrame bus{frame[10], frame[11]};
        model.Process(bus);
        modelOutput->push_back(bus);
    }
    return true;
}

// The reverb against its model (an impulse, then noise), its decay times, and its cost.
void TestReverb()
{
    using xodk::audio::apu::I3DL2Reverb;
    using xodk::audio::apu::ReverbPreset;
    // An impulse, two seconds of response, for decay times of 1 and 2.5 s with no high-frequency loss.
    for (float decayTime : {1.0f, 2.5f}) {
        I3DL2Reverb reverb = xodk::audio::apu::GetReverbPreset(ReverbPreset::GENERIC);
        reverb.decayTime = decayTime;
        reverb.decayHfRatio = 1.0f;
        reverb.roomHf = 0;
        std::vector<int32_t> impulse(1, 0x200000);
        int frames = static_cast<int>(decayTime * 1.4f * 1500.0f);
        std::vector<int32_t> silence(static_cast<size_t>(frames) * models::FRAME_SAMPLES, 0);
        std::vector<int32_t> left = impulse;
        left.resize(silence.size(), 0);
        std::vector<models::StereoFrame> program;
        std::vector<models::StereoFrame> model;
        CycleSummary cycles;
        char name[40];
        std::snprintf(name, sizeof(name), "reverb_impulse_%.1f", decayTime);
        if (!RunReverb(name, reverb, FramesOf(left, left, 10, 11), &program, &model, &cycles)) {
            Report(false, "reverb impulse", "%.1f s: the runner failed", decayTime);
            continue;
        }
        Difference difference = Compare(program, model);
        Report(difference.words == 0 && program.size() == model.size(), "reverb impulse",
               "decay %.1f s: %zu frames, %d words differ from the model (largest %" PRId32 ")",
               decayTime, program.size(), difference.words, difference.largest);
        float measured = DecayTime(program);
        Report(std::fabs(measured - decayTime) < 0.2f * decayTime, "reverb decay time", "asked %.2f s, measured %.2f s (Schroeder, -5 to -35 dB)", decayTime,
               measured);
        if (decayTime == 1.0f)
            std::printf("apu_effects_host: cycles a frame: reverb %u (the program with it %u)\n", cycles.mean - 1260, cycles.mean);
    }
    // Noise through every preset's parameters for a few frames: the diffusion, the filters, the levels.
    std::vector<models::Mixbuf> noise;
    for (const models::Mixbuf &frame : RandomFrames(120, 30, 0x200000)) {
        models::Mixbuf bus{};
        bus[10] = frame[10];
        bus[11] = frame[11];
        noise.push_back(bus);
    }
    for (uint32_t preset = 0; preset < xodk::audio::apu::REVERB_PRESET_COUNT; preset += 7) {
        I3DL2Reverb reverb = xodk::audio::apu::GetReverbPreset(static_cast<ReverbPreset>(preset));
        std::vector<models::StereoFrame> program;
        std::vector<models::StereoFrame> model;
        CycleSummary cycles;
        std::string name = "reverb_noise_" + std::to_string(preset);
        if (!RunReverb(name.c_str(), reverb, noise, &program, &model, &cycles)) {
            Report(false, "reverb noise", "%s: the runner failed", xodk::audio::apu::DescribeReverbPreset(static_cast<ReverbPreset>(preset)));
            continue;
        }
        Difference difference = Compare(program, model);
        Report(difference.words == 0, "reverb noise", "%s: %d words differ from the model (largest %" PRId32 "), %u cycles a frame",
               xodk::audio::apu::DescribeReverbPreset(static_cast<ReverbPreset>(preset)), difference.words, difference.largest, cycles.mean);
    }
}

// --- The other effects

namespace apu = xodk::audio::apu;

PlacedEffect PlaceEffect(const apu::EffectParameters &parameters, design::Layout *layout)
{
    (void)design::LayoutOf(parameters, layout);
    PlacedEffect effect;
    effect.routine = layout->routine;
    effect.cycles = layout->cycles;
    effect.parameters.assign(layout->parameterWords, 0);
    effect.state.assign(layout->stateWords, 0);
    design::EncodeParameters(parameters, *layout, PLACEMENT, effect.parameters.data());
    design::EncodeState(parameters, *layout, PLACEMENT, effect.state.data());
    return effect;
}

std::unique_ptr<models::Effect> ModelOf(const apu::EffectParameters &parameters, const design::Layout &layout, const PlacedEffect &effect)
{
    switch (parameters.type) {
    case apu::EffectType::ECHO:
        return std::make_unique<models::Echo>(effect.parameters.data(), effect.state.data());
    case apu::EffectType::CHORUS:
    case apu::EffectType::FLANGER:
        return std::make_unique<models::ModulatedDelay>(effect.parameters.data(), layout.ringWords);
    case apu::EffectType::COMPRESSOR:
        return std::make_unique<models::Compressor>(effect.parameters.data(), effect.state.data());
    case apu::EffectType::DISTORTION:
        return std::make_unique<models::Distortion>(effect.parameters.data());
    case apu::EffectType::PARAMETRIC_EQUALIZER:
        return std::make_unique<models::Equalizer>(effect.parameters.data());
    case apu::EffectType::GARGLE:
        return std::make_unique<models::Gargle>(effect.parameters.data());
    }
    return nullptr;
}

// Runs an effect alone on submix chain 1 (mixbins 12 and 13) over frames, and its model; returns the program's
// output, the model's, and the effect's own cycles a frame (the program's less its frame with one empty chain).
bool RunEffect(const std::string &name, const apu::EffectParameters &parameters, const std::vector<models::Mixbuf> &frames,
               std::vector<models::StereoFrame> *programOutput, std::vector<models::StereoFrame> *modelOutput, uint32_t *cycles)
{
    design::Layout layout{};
    PlacedEffect effect = PlaceEffect(parameters, &layout);
    std::string input = work + "/" + name + "_input.bin";
    WriteFrames(input, frames);
    Scenario scenario(name);
    Install(scenario, effect, 0, MixbinAddress(12), MixbinAddress(13));
    scenario.Line("commit");
    scenario.Line("input " + input);
    scenario.Line("record " + scenario.Path(".record"));
    scenario.Line("run " + std::to_string(frames.size()));
    CycleSummary summary;
    if (!scenario.Run(&summary))
        return false;
    *programOutput = ReadRecording(scenario.Path(".record")).output;
    *cycles = summary.mean > 1784 ? summary.mean - 1784 : 0;
    std::unique_ptr<models::Effect> model = ModelOf(parameters, layout, effect);
    // The commit's frame: the effect already ran on it (silence).
    models::StereoFrame silence{};
    model->Process(silence);
    modelOutput->clear();
    for (const models::Mixbuf &frame : frames) {
        models::StereoFrame submix{frame[12], frame[13]};
        model->Process(submix);
        modelOutput->push_back(submix);
    }
    return true;
}

// Noise on the submix's two mixbins only.
std::vector<models::Mixbuf> SubmixNoise(int count, uint32_t seed, int32_t amplitude)
{
    std::vector<models::Mixbuf> frames;
    for (const models::Mixbuf &frame : RandomFrames(count, seed, amplitude)) {
        models::Mixbuf submix{};
        submix[12] = frame[12];
        submix[13] = frame[13];
        frames.push_back(submix);
    }
    return frames;
}

// A sine of amplitude at frequency on both of the submix's mixbins.
std::vector<models::Mixbuf> SubmixSine(int count, float frequency, float amplitude)
{
    std::vector<int32_t> samples(static_cast<size_t>(count) * models::FRAME_SAMPLES);
    for (size_t time = 0; time < samples.size(); time++) {
        float value = amplitude * std::sin(2.0f * std::numbers::pi_v<float> * frequency * static_cast<float>(time) / design::SAMPLE_RATE);
        samples[time] = static_cast<int32_t>(value * 8388607.0f);
    }
    return FramesOf(samples, samples, 12, 13);
}

// The peak of the left side over the last frames of a run.
float Peak(const std::vector<models::StereoFrame> &output, size_t lastFrames)
{
    int32_t peak = 0;
    for (size_t frame = output.size() > lastFrames ? output.size() - lastFrames : 0; frame < output.size(); frame++) {
        for (int32_t sample : output[frame][0])
            peak = std::max(peak, std::abs(sample));
    }
    return static_cast<float>(peak) / 8388608.0f;
}

void TestEffects()
{
    // Each effect at its defaults and at a second setting: noise, against the model.
    struct Case {
        const char *name;
        apu::EffectParameters parameters;
    };
    std::vector<Case> cases;
    for (uint32_t type = 0; type < apu::EFFECT_TYPE_COUNT; type++) {
        apu::EffectParameters parameters = apu::DefaultEffectParameters(static_cast<apu::EffectType>(type));
        cases.push_back({apu::DescribeEffectType(parameters.type), parameters});
    }
    apu::EffectParameters echo = apu::DefaultEffectParameters(apu::EffectType::ECHO);
    echo.echo = apu::EchoParameters{40.0f, 60.0f, 3.0f, 7.0f, true};
    cases.push_back({"Echo ping-pong", echo});
    apu::EffectParameters chorus = apu::DefaultEffectParameters(apu::EffectType::CHORUS);
    chorus.chorus = apu::ChorusParameters{70.0f, 80.0f, -40.0f, 7.0f, apu::Waveform::TRIANGLE, 9.0f, -90};
    cases.push_back({"Chorus triangle", chorus});
    apu::EffectParameters flanger = apu::DefaultEffectParameters(apu::EffectType::FLANGER);
    flanger.flanger = apu::FlangerParameters{50.0f, 100.0f, 90.0f, 9.0f, apu::Waveform::SINE, 4.0f, 180};
    cases.push_back({"Flanger fast", flanger});
    apu::EffectParameters compressor = apu::DefaultEffectParameters(apu::EffectType::COMPRESSOR);
    compressor.compressor = apu::CompressorParameters{12.0f, 0.01f, 50.0f, -40.0f, 20.0f};
    cases.push_back({"Compressor hard", compressor});
    apu::EffectParameters distortion = apu::DefaultEffectParameters(apu::EffectType::DISTORTION);
    distortion.distortion = apu::DistortionParameters{-6.0f, 100.0f, 800.0f, 3000.0f, 3000.0f};
    cases.push_back({"Distortion hard", distortion});
    apu::EffectParameters equalizer = apu::DefaultEffectParameters(apu::EffectType::PARAMETRIC_EQUALIZER);
    equalizer.equalizer = apu::ParametricEqualizerParameters{120.0f, 36.0f, 15.0f};
    cases.push_back({"Equalizer low wide boost", equalizer});
    apu::EffectParameters gargle = apu::DefaultEffectParameters(apu::EffectType::GARGLE);
    gargle.gargle = apu::GargleParameters{700.0f, apu::Waveform::SQUARE};
    cases.push_back({"Gargle square", gargle});
    std::vector<models::Mixbuf> noise = SubmixNoise(200, 40, 0x300000);
    for (const Case &test : cases) {
        std::vector<models::StereoFrame> program;
        std::vector<models::StereoFrame> model;
        uint32_t cycles = 0;
        std::string name = test.name;
        std::replace(name.begin(), name.end(), ' ', '_');
        if (!RunEffect(name, test.parameters, noise, &program, &model, &cycles)) {
            Report(false, "effect", "%s: the runner failed", test.name);
            continue;
        }
        Difference difference = Compare(program, model);
        Report(difference.words == 0 && program.size() == noise.size(), "effect", "%s: %d words differ from the model (largest %" PRId32 "), %u cycles a frame",
               test.name, difference.words, difference.largest, cycles);
        if (difference.words > 0) {
            std::printf("    first at frame %zu side %d sample %d: program %06" PRIX32 " model %06" PRIX32 "\n", difference.firstFrame, difference.firstSide,
                        difference.firstSample, static_cast<uint32_t>(difference.firstProgram) & 0xFFFFFF,
                        static_cast<uint32_t>(difference.firstModel) & 0xFFFFFF);
        }
    }

    // The echo: the first echo of an impulse after the delay.
    {
        apu::EffectParameters parameters = apu::DefaultEffectParameters(apu::EffectType::ECHO);
        parameters.echo = apu::EchoParameters{50.0f, 0.0f, 250.0f, 100.0f, false};
        std::vector<int32_t> impulse(400 * models::FRAME_SAMPLES, 0);
        impulse[0] = 0x400000;
        std::vector<models::StereoFrame> program;
        std::vector<models::StereoFrame> model;
        uint32_t cycles = 0;
        if (RunEffect("echo_impulse", parameters, FramesOf(impulse, impulse, 12, 13), &program, &model, &cycles)) {
            int found[2] = {-1, -1};
            for (int side = 0; side < 2; side++) {
                for (size_t time = 1; time < program.size() * models::FRAME_SAMPLES && found[side] < 0; time++) {
                    if (program[time / models::FRAME_SAMPLES][side][time % models::FRAME_SAMPLES] != 0)
                        found[side] = static_cast<int>(time);
                }
            }
            Report(found[0] == 12000 && found[1] == 4800, "echo delay", "250 ms and 100 ms: first echoes at samples %d and %d (12000 and 4800)", found[0],
                   found[1]);
        }
    }
    // The equalizer: +12 dB at its centre, about 0 dB three octaves away.
    {
        apu::EffectParameters parameters = apu::DefaultEffectParameters(apu::EffectType::PARAMETRIC_EQUALIZER);
        parameters.equalizer = apu::ParametricEqualizerParameters{1000.0f, 12.0f, 12.0f};
        float gains[2];
        const float frequencies[2] = {1000.0f, 125.0f};
        for (int index = 0; index < 2; index++) {
            std::vector<models::StereoFrame> program;
            std::vector<models::StereoFrame> model;
            uint32_t cycles = 0;
            (void)RunEffect("equalizer_sine_" + std::to_string(index), parameters, SubmixSine(300, frequencies[index], 0.1f), &program, &model, &cycles);
            gains[index] = 20.0f * std::log10(std::max(Peak(program, 100), 1e-6f) / 0.1f);
        }
        Report(std::fabs(gains[0] - 12.0f) < 0.5f && std::fabs(gains[1]) < 1.0f, "equalizer response", "+12 dB at 1 kHz: %.2f dB there, %.2f dB at 125 Hz",
               gains[0], gains[1]);
    }
    // The compressor: a -6 dB sine, threshold -20 dB, ratio 4: about -20 + 14 / 4 = -16.5 dB out.
    {
        apu::EffectParameters parameters = apu::DefaultEffectParameters(apu::EffectType::COMPRESSOR);
        parameters.compressor = apu::CompressorParameters{0.0f, 1.0f, 100.0f, -20.0f, 4.0f};
        std::vector<models::StereoFrame> program;
        std::vector<models::StereoFrame> model;
        uint32_t cycles = 0;
        (void)RunEffect("compressor_sine", parameters, SubmixSine(1500, 440.0f, 0.5f), &program, &model, &cycles);
        float level = 20.0f * std::log10(std::max(Peak(program, 200), 1e-6f));
        Report(std::fabs(level + 16.5f) < 1.0f, "compressor curve", "-6 dB in, threshold -20 dB, ratio 4: %.2f dB out (-16.5 expected)", level);
    }
}

// The reverb on its chain, an echo on the master chain and a chorus on submix 1 at once, each in its own memory as the
// driver places them; the program against the models chained the same way.
void TestCombination()
{
    apu::I3DL2Reverb reverbParameters = apu::GetReverbPreset(apu::ReverbPreset::HANGAR);
    apu::EffectParameters echo = apu::DefaultEffectParameters(apu::EffectType::ECHO);
    echo.echo = apu::EchoParameters{40.0f, 40.0f, 300.0f, 450.0f, true};
    apu::EffectParameters chorus = apu::DefaultEffectParameters(apu::EffectType::CHORUS);
    // The memory: one after the other.
    design::Layout reverbLayout{};
    (void)design::LayoutOfReverb(&reverbLayout);
    design::Layout echoLayout{};
    (void)design::LayoutOf(echo, &echoLayout);
    design::Layout chorusLayout{};
    (void)design::LayoutOf(chorus, &chorusLayout);
    design::Placement reverbPlace{gp::LIVE + gp::CONFIGURATION_BLOCKS, gp::X_POOL, 0, 0x2000};
    design::Placement echoPlace{reverbPlace.parameters + reverbLayout.parameterWords, reverbPlace.state + reverbLayout.stateWords, 0,
                                (reverbPlace.scratch + reverbLayout.scratchBytes + 4095) / 4096 * 4096};
    design::Placement chorusPlace{echoPlace.parameters + echoLayout.parameterWords, echoPlace.state + echoLayout.stateWords, 0, 0};
    struct Placed {
        uint32_t chain;
        uint32_t routine;
        design::Placement place;
        std::vector<uint32_t> parameters;
        std::vector<uint32_t> state;
    };
    Placed placed[3];
    placed[0] = {gp::CHAIN_REVERB, reverbLayout.routine, reverbPlace, std::vector<uint32_t>(reverbLayout.parameterWords),
                 std::vector<uint32_t>(reverbLayout.stateWords)};
    design::EncodeReverbParameters(reverbParameters, reverbPlace, placed[0].parameters.data());
    design::EncodeReverbState(reverbPlace, placed[0].state.data());
    placed[1] = {gp::CHAIN_MASTER, echoLayout.routine, echoPlace, std::vector<uint32_t>(echoLayout.parameterWords),
                 std::vector<uint32_t>(echoLayout.stateWords)};
    design::EncodeParameters(echo, echoLayout, echoPlace, placed[1].parameters.data());
    design::EncodeState(echo, echoLayout, echoPlace, placed[1].state.data());
    placed[2] = {0, chorusLayout.routine, chorusPlace, std::vector<uint32_t>(chorusLayout.parameterWords), std::vector<uint32_t>(chorusLayout.stateWords)};
    design::EncodeParameters(chorus, chorusLayout, chorusPlace, placed[2].parameters.data());
    design::EncodeState(chorus, chorusLayout, chorusPlace, placed[2].state.data());

    std::vector<models::Mixbuf> frames;
    for (const models::Mixbuf &frame : RandomFrames(300, 77, 0x100000)) {
        models::Mixbuf used{};
        used[0] = frame[0];
        used[1] = frame[1];
        used[10] = frame[10];
        used[11] = frame[11];
        used[12] = frame[12];
        used[13] = frame[13];
        frames.push_back(used);
    }
    std::string input = work + "/combination_input.bin";
    WriteFrames(input, frames);
    Scenario scenario("combination");
    for (const Placed &effect : placed) {
        for (size_t word = 0; word < effect.state.size(); word++)
            scenario.WriteX(effect.place.state + static_cast<uint32_t>(word), effect.state[word]);
        for (size_t word = 0; word < effect.parameters.size(); word++)
            scenario.WriteConfiguration(effect.place.parameters + static_cast<uint32_t>(word), effect.parameters[word]);
    }
    WriteChain(scenario, gp::CHAIN_REVERB, 1, placed[0].routine, gp::REVERB_BUS_LEFT, gp::REVERB_BUS_RIGHT, gp::CHAIN_MODE_MIX, design::GainWord(1.0f), 0);
    WriteChain(scenario, gp::CHAIN_MASTER, 1, placed[1].routine, gp::OUTPUT_LEFT, gp::OUTPUT_RIGHT, gp::CHAIN_MODE_REPLACE, design::GainWord(1.0f), 0);
    WriteChain(scenario, 0, 1, placed[2].routine, MixbinAddress(12), MixbinAddress(13), gp::CHAIN_MODE_MIX, design::GainWord(1.0f), design::GainWord(0.5f));
    for (const Placed &effect : placed) {
        uint32_t slot = gp::LIVE + gp::CONFIGURATION_CHAINS + effect.chain * gp::CHAIN_WORDS + gp::CHAIN_SLOTS;
        scenario.WriteConfiguration(slot + 1, effect.place.parameters);
        scenario.WriteConfiguration(slot + 2, effect.place.state);
    }
    scenario.WriteConfiguration(gp::LIVE + gp::CONFIGURATION_REVERB_BUS, 1);
    scenario.Line("commit");
    scenario.Line("input " + input);
    scenario.Line("record " + scenario.Path(".record"));
    scenario.Line("run " + std::to_string(frames.size()));
    CycleSummary cycles;
    if (!scenario.Run(&cycles)) {
        Report(false, "combination", "the runner failed");
        return;
    }
    std::vector<models::StereoFrame> program = ReadRecording(scenario.Path(".record")).output;
    // The models, in the program's order: the fold, the submix chain (into the mix and the reverb bus), the reverb,
    // the master chain; the commit's frame first (silence).
    models::Reverb reverb(placed[0].parameters.data(), placed[0].state.data());
    models::Echo echoModel(placed[1].parameters.data(), placed[1].state.data());
    models::ModulatedDelay chorusModel(placed[2].parameters.data(), chorusLayout.ringWords);
    std::vector<models::StereoFrame> model;
    for (size_t index = 0; index <= frames.size(); index++) {
        models::Mixbuf frame = index == 0 ? models::Mixbuf{} : frames[index - 1];
        models::StereoFrame main = models::FoldMainMix(frame, models::OutputMode::STEREO, gp::DEFAULT_CENTRE_GAIN, gp::DEFAULT_LOW_FREQUENCY_GAIN,
                                                       gp::DEFAULT_REAR_GAIN);
        models::StereoFrame bus{frame[10], frame[11]};
        models::StereoFrame submix{frame[12], frame[13]};
        chorusModel.Process(submix);
        models::MixChain(main, submix, static_cast<int32_t>(design::GainWord(1.0f)));
        models::MixChain(bus, submix, static_cast<int32_t>(design::GainWord(0.5f)));
        reverb.Process(bus);
        models::MixChain(main, bus, static_cast<int32_t>(design::GainWord(1.0f)));
        echoModel.Process(main);
        if (index > 0)
            model.push_back(main);
    }
    Difference difference = Compare(program, model);
    Report(difference.words == 0 && program.size() == frames.size(), "combination",
           "reverb, echo on the master, chorus on a submix sent to the reverb: %d words differ (largest %" PRId32 "), %u cycles a frame", difference.words,
           difference.largest, cycles.mean);
}

}  // namespace

int main(int argumentCount, char **arguments)
{
    if (argumentCount != 5) {
        std::fprintf(stderr, "usage: apu_effects_host RUNNER PROGRAM PASSTHROUGH WORK_DIRECTORY\n");
        return 2;
    }
    runner = arguments[1];
    program = arguments[2];
    passthrough = arguments[3];
    work = arguments[4];

    TestPassthroughParity();
    TestFold(models::OutputMode::STEREO, "stereo");
    TestFold(models::OutputMode::MONO, "mono");
    TestFold(models::OutputMode::SURROUND, "surround");
    TestOutputGain();
    TestSubmixChains();
    TestReverb();
    TestEffects();
    TestCombination();

    std::printf("apu_effects_host: %s (%d failures)\n", failures == 0 ? "ALL PASS" : "DONE", failures);
    return failures == 0 ? 0 : 1;
}
