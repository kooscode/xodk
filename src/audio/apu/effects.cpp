// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The effects API (<xodk/audio/effects.hpp>) over the GP program (src/audio/dsp/effects.a56): the configuration's
// shadow, the commit, the memory the effects take, the chains, the speaker mode and the statistics.
//
// The configuration lives in the DSP twice: STAGING, which the host writes, and LIVE, which the program reads; at the
// start of a frame the program copies STAGING to LIVE when the commit request word differs from the commit done word
// (the host's writes are seen at once, with no lock, so a change is made whole and then announced). The driver keeps
// a shadow of the configuration and writes the words that changed, then the new request, and waits (bounded) until
// the program has taken it before it frees memory a removed effect used or writes the staging block again.

#include "audio/apu/driver.h"
#include "audio/apu/effect_design.hpp"
#include "audio/dsp/effects_symbols.h"

#include <array>
#include <bitset>
#include <chrono>
#include <cmath>
#include <mutex>
#include <algorithm>
#include <optional>
#include <thread>
#include <xodk/console/settings.hpp>
#include <xodk/debug/output.hpp>

namespace xodk::audio::apu {

namespace {

namespace gp = xodk::audio::apu::gp;

// How long the driver waits for the program: to start, and to take a commit.
constexpr auto START_TIMEOUT = std::chrono::milliseconds(300);
constexpr auto COMMIT_TIMEOUT = std::chrono::milliseconds(100);
constexpr uint32_t CYCLES_PER_POLL = 5;
// The GP's instruction cycles in a frame (133.2 M a second, 1500 frames a second).
constexpr uint32_t CYCLE_BUDGET = 88800;
constexpr uint32_t MAX_EFFECTS = 24;
constexpr auto SKIP_INTERVAL = std::chrono::milliseconds(250);
constexpr uint32_t FRAMES_PER_SECOND = 1500;
// The submixes' mixbins: submix n (0-3) reads mixbins 12 + 2n (left) and 13 + 2n (right); the reverb bus 10 and 11.
constexpr uint32_t FIRST_SUBMIX_MIXBIN = 12;
constexpr uint32_t REVERB_MIXBIN = 10;
// The test frames' mixbins: at least the speakers', the HRTF and the reverb bus's (0-11).
constexpr uint32_t TEST_MIXBINS_MINIMUM = 12;

// A pool of DSP words, placed first fit with an alignment.
template <uint32_t Words>
class WordPool {
public:
    explicit WordPool(uint32_t base)
        : base(base)
    {
    }

    [[nodiscard]] std::optional<uint32_t> Allocate(uint32_t count, uint32_t alignment)
    {
        if (count == 0)
            return base;
        for (uint32_t first = AlignUp(base, alignment) - base; first + count <= Words; first = AlignUp(base + first + 1, alignment) - base) {
            uint32_t run = 0;
            while (run < count && !used.test(first + run))
                run++;
            if (run < count)
                continue;
            for (uint32_t word = first; word < first + count; word++)
                used.set(word);
            return base + first;
        }
        return std::nullopt;
    }

    void Free(uint32_t address, uint32_t count)
    {
        for (uint32_t word = address - base; word < address - base + count && word < Words; word++)
            used.reset(word);
    }

    void Clear()
    {
        used.reset();
    }

private:
    static uint32_t AlignUp(uint32_t value, uint32_t alignment)
    {
        return (value + alignment - 1) / alignment * alignment;
    }

    uint32_t base;
    std::bitset<Words> used;
};

// An effect the driver placed: its handle's identifier, what it is, and where its memory is.
struct EffectRecord {
    uint32_t identifier;  // 0: free
    EffectParameters parameters;
    design::Layout layout;
    design::Placement placement;
};

struct ChainState {
    uint32_t effects[MAX_EFFECTS_PER_CHAIN];  // record indices
    uint32_t count;
    float outputGain;
    float reverbSend;
    bool fed;  // a voice sends to this submix: the chain runs even with no effects
};

// The driver's view of the program, under the lock.
struct EffectsState {
    bool running = false;
    std::array<uint32_t, gp::CONFIGURATION_WORDS> shadow{};
    std::array<uint32_t, gp::CONFIGURATION_WORDS> written{};
    uint32_t commitRequest = 0;
    WordPool<gp::CONFIGURATION_WORDS - gp::CONFIGURATION_BLOCKS> parameterPool{gp::LIVE + gp::CONFIGURATION_BLOCKS};
    WordPool<gp::X_POOL_END - gp::X_POOL> statePool{gp::X_POOL};
    WordPool<gp::Y_POOL_END - gp::Y_POOL> ringPool{gp::Y_POOL};
    EffectRecord records[MAX_EFFECTS];
    uint32_t nextIdentifier = 1;
    ChainState chains[EFFECT_CHAIN_COUNT];
    bool reverbOn = false;
    EffectRecord reverb;
    SpeakerMode consoleMode = SpeakerMode::STEREO;
    SpeakerMode mode = SpeakerMode::STEREO;
    float outputGainDecibels = DEFAULT_OUTPUT_GAIN_DECIBELS;
    // The program's frame counter when last read and the frames since the start; the frames it was short of the
    // frame rate in the CPU's clock, counted over intervals of at least SKIP_INTERVAL (0x200C is a sample counter on
    // a console but not in xemu).
    uint32_t lastFrames = 0;
    uint32_t framesProcessed = 0;
    uint32_t intervalFrames = 0;
    std::chrono::steady_clock::time_point intervalStart;
    uint32_t framesSkipped = 0;
};

std::mutex lock;
EffectsState state;

// --- The configuration and the commit

uint32_t &ShadowWord(uint32_t liveAddress)
{
    return state.shadow[liveAddress - gp::LIVE];
}

// Waits until the program has taken the last commit; false when it has not in COMMIT_TIMEOUT.
bool WaitForCommit()
{
    auto start = std::chrono::steady_clock::now();
    while (ReadGpX(gp::HOST_COMMIT_DONE) != state.commitRequest) {
        if (std::chrono::steady_clock::now() - start > COMMIT_TIMEOUT)
            return false;
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    return true;
}

// Writes the shadow's changed words to STAGING and asks the program to take them; waits until it has.
Result Commit()
{
    if (!WaitForCommit())
        return Result::TIMED_OUT;
    for (uint32_t word = 0; word < gp::CONFIGURATION_WORDS; word++) {
        if (state.shadow[word] == state.written[word])
            continue;
        WriteGpX(gp::STAGING + word, state.shadow[word]);
        state.written[word] = state.shadow[word];
    }
    state.commitRequest = (state.commitRequest + 1) & 0xFFFFFF;
    WriteGpX(gp::HOST_COMMIT_REQUEST, state.commitRequest);
    return WaitForCommit() ? Result::SUCCESS : Result::TIMED_OUT;
}

uint32_t MixbinAddress(uint32_t mixbin)
{
    return gp::MIXBUF + mixbin * gp::MIXBIN_WORDS;
}

uint32_t ChainAddress(uint32_t chain)
{
    return gp::LIVE + gp::CONFIGURATION_CHAINS + chain * gp::CHAIN_WORDS;
}

// The chain's entry in the shadow, from its effects and settings.
void BuildChain(uint32_t chain)
{
    const ChainState &chainState = state.chains[chain];
    uint32_t *entry = &ShadowWord(ChainAddress(chain));
    uint32_t slots[MAX_EFFECTS_PER_CHAIN][3] = {};
    uint32_t count = 0;
    if (chain == static_cast<uint32_t>(EffectChain::REVERB) && state.reverbOn) {
        slots[count][0] = state.reverb.layout.routine;
        slots[count][1] = state.reverb.placement.parameters;
        slots[count][2] = state.reverb.placement.state;
        count++;
    }
    for (uint32_t index = 0; index < chainState.count && count < MAX_EFFECTS_PER_CHAIN; index++) {
        const EffectRecord &record = state.records[chainState.effects[index]];
        slots[count][0] = record.layout.routine;
        slots[count][1] = record.placement.parameters;
        slots[count][2] = record.placement.state;
        count++;
    }
    bool runs = count > 0;
    if (chain < static_cast<uint32_t>(EffectChain::REVERB) && chainState.fed && count == 0) {
        // A submix with no effects still reaches the mix.
        slots[0][0] = gp::ROUTINE_EFFECT_NONE;
        count = 1;
        runs = true;
    }
    if (chain == static_cast<uint32_t>(EffectChain::REVERB) && !state.reverbOn)
        runs = false;
    entry[gp::CHAIN_SLOT_COUNT] = runs ? count : 0;
    if (chain == static_cast<uint32_t>(EffectChain::REVERB)) {
        entry[gp::CHAIN_INPUT_LEFT] = gp::REVERB_BUS_LEFT;
        entry[gp::CHAIN_INPUT_RIGHT] = gp::REVERB_BUS_RIGHT;
        entry[gp::CHAIN_MODE] = gp::CHAIN_MODE_MIX;
    } else if (chain == static_cast<uint32_t>(EffectChain::MASTER)) {
        entry[gp::CHAIN_INPUT_LEFT] = gp::OUTPUT_LEFT;
        entry[gp::CHAIN_INPUT_RIGHT] = gp::OUTPUT_RIGHT;
        entry[gp::CHAIN_MODE] = gp::CHAIN_MODE_REPLACE;
    } else {
        entry[gp::CHAIN_INPUT_LEFT] = MixbinAddress(FIRST_SUBMIX_MIXBIN + 2 * chain);
        entry[gp::CHAIN_INPUT_RIGHT] = MixbinAddress(FIRST_SUBMIX_MIXBIN + 2 * chain + 1);
        entry[gp::CHAIN_MODE] = gp::CHAIN_MODE_MIX;
    }
    entry[gp::CHAIN_OUTPUT_GAIN] = design::GainWord(chainState.outputGain);
    entry[gp::CHAIN_SEND_GAIN] = chain < static_cast<uint32_t>(EffectChain::REVERB) ? design::GainWord(chainState.reverbSend) : 0;
    for (uint32_t slot = 0; slot < MAX_EFFECTS_PER_CHAIN; slot++) {
        for (uint32_t word = 0; word < gp::CHAIN_SLOT_WORDS; word++)
            entry[gp::CHAIN_SLOTS + slot * gp::CHAIN_SLOT_WORDS + word] = slots[slot][word];
    }
    // The reverb bus fills from its mixbins while the reverb runs.
    ShadowWord(gp::LIVE + gp::CONFIGURATION_REVERB_BUS) = state.reverbOn ? 1 : 0;
}

uint32_t OutputModeWord(SpeakerMode mode)
{
    switch (mode) {
    case SpeakerMode::MONO:
        return gp::OUTPUT_MODE_MONO;
    case SpeakerMode::SURROUND:
        return gp::OUTPUT_MODE_SURROUND;
    case SpeakerMode::STEREO:
        break;
    }
    return gp::OUTPUT_MODE_STEREO;
}

// --- Effects' memory

// Places a record's memory (the reverb's when reverb) and writes its first state into the DSP; false when one of the
// pools has no room.
bool PlaceEffect(EffectRecord &record, bool reverb)
{
    const design::Layout &layout = record.layout;
    std::optional<uint32_t> parameters = state.parameterPool.Allocate(layout.parameterWords, 1);
    std::optional<uint32_t> stateWords = state.statePool.Allocate(layout.stateWords, 1);
    uint32_t ringWords = layout.ringWords * layout.ringCount;
    std::optional<uint32_t> rings = state.ringPool.Allocate(ringWords, layout.ringWords > 0 ? layout.ringWords : 1);
    uint32_t scratch = layout.scratchBytes > 0 ? AllocateScratch(layout.scratchBytes) : 0;
    if (!parameters || !stateWords || !rings || (layout.scratchBytes > 0 && scratch == 0)) {
        if (parameters)
            state.parameterPool.Free(*parameters, layout.parameterWords);
        if (stateWords)
            state.statePool.Free(*stateWords, layout.stateWords);
        if (rings)
            state.ringPool.Free(*rings, ringWords);
        if (scratch != 0)
            FreeScratch(scratch, layout.scratchBytes);
        return false;
    }
    record.placement = design::Placement{*parameters, *stateWords, *rings, scratch};
    // The state is not in use until the commit that adds the effect: written here directly.
    static uint32_t words[gp::X_POOL_END - gp::X_POOL];
    for (uint32_t word = 0; word < layout.stateWords; word++)
        words[word] = 0;
    if (reverb)
        design::EncodeReverbState(record.placement, words);
    else
        design::EncodeState(record.parameters, layout, record.placement, words);
    for (uint32_t word = 0; word < layout.stateWords; word++)
        WriteGpX(record.placement.state + word, words[word]);
    for (uint32_t word = 0; word < ringWords; word++)
        WriteGpY(record.placement.rings + word, 0);
    return true;
}

void FreeEffect(EffectRecord &record)
{
    const design::Layout &layout = record.layout;
    state.parameterPool.Free(record.placement.parameters, layout.parameterWords);
    state.statePool.Free(record.placement.state, layout.stateWords);
    state.ringPool.Free(record.placement.rings, layout.ringWords * layout.ringCount);
    if (layout.scratchBytes > 0)
        FreeScratch(record.placement.scratch, layout.scratchBytes);
    record.identifier = 0;
}

// Writes an effect's parameter words into the shadow.
void WriteEffectParameters(const EffectRecord &record)
{
    static uint32_t words[gp::CONFIGURATION_WORDS];
    design::EncodeParameters(record.parameters, record.layout, record.placement, words);
    for (uint32_t word = 0; word < record.layout.parameterWords; word++)
        ShadowWord(record.placement.parameters + word) = words[word];
}

// The record of an effect handle, or nullptr.
EffectRecord *RecordOf(const Effect &effect, uint32_t *position)
{
    if (effect.identifier == 0 || static_cast<uint32_t>(effect.chain) >= EFFECT_CHAIN_COUNT)
        return nullptr;
    ChainState &chain = state.chains[static_cast<uint32_t>(effect.chain)];
    for (uint32_t index = 0; index < chain.count; index++) {
        EffectRecord &record = state.records[chain.effects[index]];
        if (record.identifier == effect.identifier) {
            *position = index;
            return &record;
        }
    }
    return nullptr;
}

// --- The reverb

Result ApplyReverb(const I3DL2Reverb &reverb)
{
    if (!state.reverbOn) {
        if (!design::LayoutOfReverb(&state.reverb.layout))
            return Result::UNSUPPORTED;
        if (!PlaceEffect(state.reverb, true))
            return Result::OUT_OF_MEMORY;
    }
    static uint32_t words[gp::CONFIGURATION_WORDS];
    design::EncodeReverbParameters(reverb, state.reverb.placement, words);
    for (uint32_t word = 0; word < state.reverb.layout.parameterWords; word++)
        ShadowWord(state.reverb.placement.parameters + word) = words[word];
    state.reverbOn = true;
    BuildChain(static_cast<uint32_t>(EffectChain::REVERB));
    return Commit();
}

}  // namespace

// --- Start and stop

bool StartEffects()
{
    std::lock_guard guard(lock);
    state.running = false;
    state.parameterPool.Clear();
    state.statePool.Clear();
    state.ringPool.Clear();
    for (EffectRecord &record : state.records)
        record.identifier = 0;
    for (ChainState &chain : state.chains)
        chain = ChainState{{}, 0, 1.0f, 0.0f, false};
    state.reverbOn = false;
    // The program clears its memory first; one that ran before (another title's) left its id behind. It runs when its
    // id is there and its frame counter moves.
    auto start = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    uint32_t frames = 0;
    bool counting = false;
    while (std::chrono::steady_clock::now() - start < START_TIMEOUT) {
        if (ReadGpX(gp::HOST_PROGRAM_ID) == gp::PROGRAM_ID) {
            uint32_t now = ReadGpX(gp::HOST_FRAMES);
            if (counting && now != frames) {
                state.running = true;
                break;
            }
            frames = now;
            counting = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!state.running)
        return false;
    // The program wrote the default configuration into both blocks; the shadow starts as that.
    for (uint32_t word = 0; word < gp::CONFIGURATION_WORDS; word++) {
        state.shadow[word] = ReadGpX(gp::LIVE + word);
        state.written[word] = ReadGpX(gp::STAGING + word);
    }
    state.commitRequest = ReadGpX(gp::HOST_COMMIT_DONE);
    console::settings::AudioSettings settings = console::settings::GetAudioSettings();
    state.consoleMode = static_cast<SpeakerMode>(settings.speakers);
    state.mode = state.consoleMode;
    ShadowWord(gp::LIVE + gp::CONFIGURATION_OUTPUT_MODE) = OutputModeWord(state.mode);
    ShadowWord(gp::LIVE + gp::CONFIGURATION_OUTPUT_GAIN) = design::OutputGainWord(state.outputGainDecibels);
    for (uint32_t chain = 0; chain < EFFECT_CHAIN_COUNT; chain++)
        BuildChain(chain);
    state.lastFrames = ReadGpX(gp::HOST_FRAMES);
    state.framesProcessed = 0;
    state.intervalFrames = 0;
    state.intervalStart = std::chrono::steady_clock::now();
    state.framesSkipped = 0;
    if (Commit() != Result::SUCCESS) {
        state.running = false;
        return false;
    }
    return true;
}

void StopEffects()
{
    std::lock_guard guard(lock);
    state.running = false;
}

// --- The reverb

Result SetReverb(const I3DL2Reverb &reverb)
{
    std::lock_guard guard(lock);
    if (!state.running)
        return Result::UNSUPPORTED;
    return ApplyReverb(reverb);
}

Result SetReverbPreset(ReverbPreset preset)
{
    if (static_cast<uint32_t>(preset) >= REVERB_PRESET_COUNT)
        return Result::INVALID_PARAMETER;
    return SetReverb(GetReverbPreset(preset));
}

Result DisableReverb()
{
    std::lock_guard guard(lock);
    if (!state.running)
        return Result::UNSUPPORTED;
    if (!state.reverbOn)
        return Result::SUCCESS;
    state.reverbOn = false;
    BuildChain(static_cast<uint32_t>(EffectChain::REVERB));
    Result result = Commit();
    if (result != Result::SUCCESS)
        return result;
    FreeEffect(state.reverb);
    return Result::SUCCESS;
}

// --- Effects

Result AddEffect(EffectChain chain, const EffectParameters &parameters, Effect *effect)
{
    std::lock_guard guard(lock);
    if (!state.running)
        return Result::UNSUPPORTED;
    uint32_t chainIndex = static_cast<uint32_t>(chain);
    if (chainIndex >= EFFECT_CHAIN_COUNT || effect == nullptr)
        return Result::INVALID_PARAMETER;
    ChainState &chainState = state.chains[chainIndex];
    uint32_t capacity = chain == EffectChain::REVERB ? MAX_EFFECTS_PER_CHAIN - 1 : MAX_EFFECTS_PER_CHAIN;
    if (chainState.count >= capacity)
        return Result::CHAIN_FULL;
    uint32_t free = 0;
    while (free < MAX_EFFECTS && state.records[free].identifier != 0)
        free++;
    if (free == MAX_EFFECTS)
        return Result::CHAIN_FULL;
    EffectRecord &record = state.records[free];
    record.parameters = parameters;
    if (!design::LayoutOf(parameters, &record.layout))
        return Result::UNSUPPORTED;
    record.identifier = state.nextIdentifier;
    if (!PlaceEffect(record, false)) {
        record.identifier = 0;
        return Result::OUT_OF_MEMORY;
    }
    state.nextIdentifier = state.nextIdentifier == UINT32_MAX - 1 ? 1 : state.nextIdentifier + 1;
    WriteEffectParameters(record);
    chainState.effects[chainState.count++] = free;
    BuildChain(chainIndex);
    Result result = Commit();
    *effect = Effect{chain, record.identifier};
    return result;
}

Result SetEffectParameters(const Effect &effect, const EffectParameters &parameters)
{
    std::lock_guard guard(lock);
    if (!state.running)
        return Result::UNSUPPORTED;
    uint32_t position = 0;
    EffectRecord *record = RecordOf(effect, &position);
    if (record == nullptr || parameters.type != record->parameters.type)
        return Result::INVALID_PARAMETER;
    if (!design::Fits(parameters, record->layout)) {
        // A bigger delay line: the effect starts again in new memory (its old echoes go).
        EffectRecord replacement = *record;
        replacement.parameters = parameters;
        if (!design::LayoutOf(parameters, &replacement.layout) || !PlaceEffect(replacement, false))
            return Result::OUT_OF_MEMORY;
        WriteEffectParameters(replacement);
        EffectRecord old = *record;
        *record = replacement;
        BuildChain(static_cast<uint32_t>(effect.chain));
        Result result = Commit();
        if (result == Result::SUCCESS)
            FreeEffect(old);
        return result;
    }
    record->parameters = parameters;
    WriteEffectParameters(*record);
    return Commit();
}

Result RemoveEffect(Effect &effect)
{
    std::lock_guard guard(lock);
    if (!state.running)
        return Result::UNSUPPORTED;
    uint32_t position = 0;
    EffectRecord *record = RecordOf(effect, &position);
    if (record == nullptr)
        return Result::INVALID_PARAMETER;
    ChainState &chain = state.chains[static_cast<uint32_t>(effect.chain)];
    for (uint32_t index = position; index + 1 < chain.count; index++)
        chain.effects[index] = chain.effects[index + 1];
    chain.count--;
    BuildChain(static_cast<uint32_t>(effect.chain));
    Result result = Commit();
    // Freed only once the program no longer runs it.
    if (result == Result::SUCCESS)
        FreeEffect(*record);
    effect.identifier = 0;
    return result;
}

Result SetEffectChainOutput(EffectChain chain, float outputGain, float reverbSend)
{
    std::lock_guard guard(lock);
    if (!state.running)
        return Result::UNSUPPORTED;
    uint32_t index = static_cast<uint32_t>(chain);
    if (index >= static_cast<uint32_t>(EffectChain::REVERB) || outputGain < 0.0f || outputGain > 2.0f || reverbSend < 0.0f || reverbSend > 2.0f)
        return Result::INVALID_PARAMETER;
    state.chains[index].outputGain = outputGain;
    state.chains[index].reverbSend = reverbSend;
    BuildChain(index);
    return Commit();
}

// --- Voice sends (the bins and volumes are voices.cpp's)

Result FeedSubmix(uint32_t submix)
{
    std::lock_guard guard(lock);
    if (!state.running)
        return Result::UNSUPPORTED;
    if (submix >= static_cast<uint32_t>(EffectChain::REVERB) || state.chains[submix].fed)
        return Result::SUCCESS;
    state.chains[submix].fed = true;
    BuildChain(submix);
    return Commit();
}

uint32_t SendMixbin(uint32_t send)
{
    return send == 0 ? REVERB_MIXBIN : FIRST_SUBMIX_MIXBIN + 2 * (send - 1);
}

// --- The output

SpeakerMode GetConsoleSpeakerMode()
{
    std::lock_guard guard(lock);
    return state.consoleMode;
}

SpeakerMode GetSpeakerMode()
{
    std::lock_guard guard(lock);
    return state.mode;
}

Result SetSpeakerMode(SpeakerMode mode)
{
    std::lock_guard guard(lock);
    if (!state.running)
        return Result::UNSUPPORTED;
    if (static_cast<uint32_t>(mode) > static_cast<uint32_t>(SpeakerMode::SURROUND))
        return Result::INVALID_PARAMETER;
    state.mode = mode;
    ShadowWord(gp::LIVE + gp::CONFIGURATION_OUTPUT_MODE) = OutputModeWord(mode);
    return Commit();
}

float GetOutputGain()
{
    std::lock_guard guard(lock);
    return state.outputGainDecibels;
}

Result SetOutputGain(float decibels)
{
    if (std::isnan(decibels))
        return Result::INVALID_PARAMETER;
    std::lock_guard guard(lock);
    // Kept for the next start when the program is not running.
    state.outputGainDecibels = std::min(decibels, 24.0f);
    if (!state.running)
        return Result::UNSUPPORTED;
    ShadowWord(gp::LIVE + gp::CONFIGURATION_OUTPUT_GAIN) = design::OutputGainWord(state.outputGainDecibels);
    return Commit();
}

// --- The DSP's load

Result GetEffectStatistics(EffectStatistics *statistics)
{
    if (statistics == nullptr)
        return Result::INVALID_PARAMETER;
    std::lock_guard guard(lock);
    *statistics = EffectStatistics{};
    statistics->cycleBudget = CYCLE_BUDGET;
    statistics->running = state.running;
    if (!state.running)
        return Result::SUCCESS;
    // The program's counter has 24 bits.
    uint32_t frames = ReadGpX(gp::HOST_FRAMES);
    uint32_t newFrames = (frames - state.lastFrames) & 0xFFFFFF;
    state.lastFrames = frames;
    state.framesProcessed += newFrames;
    state.intervalFrames += newFrames;
    auto now = std::chrono::steady_clock::now();
    auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(now - state.intervalStart);
    if (elapsed >= SKIP_INTERVAL) {
        auto expected = static_cast<uint32_t>(elapsed.count() * FRAMES_PER_SECOND / 1000000);
        // Two frames of slack for the reads' timing.
        if (expected > state.intervalFrames + 2)
            state.framesSkipped += expected - state.intervalFrames;
        state.intervalFrames = 0;
        state.intervalStart = now;
    }
    statistics->framesProcessed = state.framesProcessed;
    statistics->framesSkipped = state.framesSkipped;
    statistics->idleCycles = ReadGpX(gp::HOST_IDLE_LAST) * CYCLES_PER_POLL;
    statistics->delayLineFramesLate = ReadGpX(gp::HOST_DMA_LATE);
    uint32_t submixChains = 0;
    uint32_t cycles = 0;
    for (uint32_t chain = 0; chain < EFFECT_CHAIN_COUNT; chain++) {
        const ChainState &chainState = state.chains[chain];
        if (chain < static_cast<uint32_t>(EffectChain::REVERB) && (chainState.count > 0 || chainState.fed))
            submixChains++;
        for (uint32_t index = 0; index < chainState.count; index++)
            cycles += state.records[chainState.effects[index]].layout.cycles;
    }
    if (state.reverbOn)
        cycles += state.reverb.layout.cycles;
    cycles += design::FrameworkCycles(submixChains, state.reverbOn, state.chains[static_cast<uint32_t>(EffectChain::MASTER)].count > 0);
    statistics->estimatedCycles = cycles;
    return Result::SUCCESS;
}

// --- Testing the DSP

Result RunEffectTestFrames(const int32_t *input, uint32_t mixbins, uint32_t frames, int32_t *output)
{
    if (input == nullptr || output == nullptr || mixbins == 0 || mixbins > 32 || frames == 0 || frames > 0xFFFFFF)
        return Result::INVALID_PARAMETER;
    std::lock_guard guard(lock);
    if (!state.running)
        return Result::UNSUPPORTED;
    // The program reads the test frames' mixbins from X words of its own (the voice processor owns MIXBUF), at least
    // the twelve the folds and the reverb bus read, the ones past the input silent.
    uint32_t injected = std::max(mixbins, TEST_MIXBINS_MINIMUM);
    uint32_t injectedWords = injected * design::FRAME_SAMPLES;
    std::optional<uint32_t> testMixbins = state.statePool.Allocate(injectedWords, 1);
    if (!testMixbins)
        return Result::OUT_OF_MEMORY;
    uint32_t inputBytes = frames * injectedWords * 4;
    uint32_t outputBytes = frames * 2 * design::FRAME_SAMPLES * 4;
    uint32_t inputScratch = AllocateScratch(inputBytes);
    uint32_t outputScratch = inputScratch != 0 ? AllocateScratch(outputBytes) : 0;
    if (outputScratch == 0) {
        if (inputScratch != 0)
            FreeScratch(inputScratch, inputBytes);
        state.statePool.Free(*testMixbins, injectedWords);
        return Result::OUT_OF_MEMORY;
    }
    // The samples as the DMA's format 6 takes them: 24 bits in the low three bytes of four.
    for (uint32_t frame = 0; frame < frames; frame++) {
        for (uint32_t word = 0; word < injectedWords; word++) {
            uint32_t sample = 0;
            if (word < mixbins * design::FRAME_SAMPLES)
                sample = static_cast<uint32_t>(input[frame * mixbins * design::FRAME_SAMPLES + word]) & 0xFFFFFF;
            WriteScratch(inputScratch + (frame * injectedWords + word) * 4, &sample, 4);
        }
    }
    // The blocks, circular scratch as the delay lines use (format 6, address step 1), each ring the whole buffer, its
    // offset counted from 0 by the program: scratch to the test mixbins, OUTPUT to scratch.
    const uint32_t inputBlock[7] = {0, gp::LINE_READ_CONTROL, injectedWords, *testMixbins, 0, inputScratch, inputBytes - 1};
    const uint32_t outputBlock[7] = {0, gp::LINE_WRITE_CONTROL, 2 * design::FRAME_SAMPLES, gp::OUTPUT_LEFT, 0, outputScratch, outputBytes - 1};
    for (uint32_t word = 0; word < 7; word++) {
        WriteGpX(gp::HOST_TEST_INPUT_BLOCK + word, inputBlock[word]);
        WriteGpX(gp::HOST_TEST_OUTPUT_BLOCK + word, outputBlock[word]);
    }
    WriteGpX(gp::HOST_TEST_INPUT_OFFSET, 0);
    WriteGpX(gp::HOST_TEST_OUTPUT_OFFSET, 0);
    WriteGpX(gp::HOST_TEST_MIXBINS, *testMixbins);
    WriteGpX(gp::HOST_TEST_INPUT_WORDS, injectedWords);
    // Last: the program starts at its next frame.
    WriteGpX(gp::HOST_TEST_FRAMES, frames);
    auto timeout = std::chrono::milliseconds(500 + frames * 1000 / FRAMES_PER_SECOND * 4);
    auto start = std::chrono::steady_clock::now();
    bool done = false;
    while (std::chrono::steady_clock::now() - start < timeout) {
        if (ReadGpX(gp::HOST_TEST_FRAMES) == 0) {
            done = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (done) {
        // The last frame's capture runs in the DMA list after it: one frame more.
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        for (uint32_t word = 0; word < outputBytes / 4; word++) {
            uint32_t sample = 0;
            ReadScratch(outputScratch + word * 4, &sample, 4);
            output[word] = static_cast<int32_t>(sample << 8) >> 8;
        }
    } else {
        // Stopped, so the program no longer reads or writes the buffers about to be freed.
        WriteGpX(gp::HOST_TEST_FRAMES, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    FreeScratch(inputScratch, inputBytes);
    FreeScratch(outputScratch, outputBytes);
    state.statePool.Free(*testMixbins, injectedWords);
    return done ? Result::SUCCESS : Result::TIMED_OUT;
}

namespace {

// One diagnostic transfer: the block, run by the program at a frame's start (with copy, mixbin 12 copied after the
// chains); false when the program did not answer in time or the block did not end.
bool RunDiagnosticBlock(const uint32_t (&block)[7], bool copy)
{
    for (uint32_t word = 0; word < 7; word++)
        WriteGpX(gp::HOST_DIAGNOSTIC_BLOCK + word, block[word]);
    WriteGpX(gp::HOST_DIAGNOSTIC, gp::DIAGNOSTIC_RUN | (copy ? gp::DIAGNOSTIC_COPY_MIXBIN : 0));
    auto start = std::chrono::steady_clock::now();
    while ((ReadGpX(gp::HOST_DIAGNOSTIC) & gp::DIAGNOSTIC_DONE) == 0) {
        if (std::chrono::steady_clock::now() - start > COMMIT_TIMEOUT)
            return false;
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    bool ended = (ReadGpX(gp::HOST_DIAGNOSTIC) & gp::DIAGNOSTIC_TIMED_OUT) == 0;
    WriteGpX(gp::HOST_DIAGNOSTIC, 0);
    // The answer is written at the frame's end; the next frame must not see the old bits.
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return ended;
}

// The test pattern's word index of path (24-bit, distinct per path and word).
uint32_t PatternWord(uint32_t path, uint32_t index)
{
    return (0x100000 + path * 0x010000 + index * 0x0101) & 0xFFFFFF;
}

}  // namespace

const char *DescribeEffectTransfer(EffectTransfer transfer)
{
    switch (transfer) {
    case EffectTransfer::X_TO_SCRATCH_LINEAR:
        return "X to scratch, linear";
    case EffectTransfer::X_TO_SCRATCH_CIRCULAR:
        return "X to scratch, circular";
    case EffectTransfer::SCRATCH_TO_X_LINEAR:
        return "scratch to X, linear";
    case EffectTransfer::SCRATCH_TO_X_CIRCULAR:
        return "scratch to X, circular";
    case EffectTransfer::X_TO_SCRATCH_CIRCULAR_WRAP:
        return "X to scratch, circular across the ring's end";
    case EffectTransfer::SCRATCH_TO_MIXBUF:
        return "scratch to MIXBUF (14 mixbins), mixbin 12 after the chains (gone on a console: the voice processor owns MIXBUF)";
    }
    return "unknown";
}

Result CheckEffectTransfers(EffectTransferCheck *check)
{
    if (check == nullptr)
        return Result::INVALID_PARAMETER;
    std::lock_guard guard(lock);
    if (!state.running)
        return Result::UNSUPPORTED;
    *check = EffectTransferCheck{};
    constexpr uint32_t BYTES = 0x3000;
    uint32_t scratch = AllocateScratch(BYTES);
    if (scratch == 0)
        return Result::OUT_OF_MEMORY;
    constexpr uint32_t WORDS = design::FRAME_SAMPLES;
    constexpr uint32_t MIXBUF_WORDS = 14 * design::FRAME_SAMPLES;
    auto zeroScratch = [scratch] {
        static const uint32_t zeros[BYTES / 4] = {};
        WriteScratch(scratch, zeros, BYTES);
    };
    auto fillScratch = [scratch](uint32_t offset, uint32_t path, uint32_t words) {
        for (uint32_t index = 0; index < words; index++) {
            uint32_t value = PatternWord(path, index);
            WriteScratch(scratch + offset + index * 4, &value, 4);
        }
    };
    auto fillBuffer = [](uint32_t path) {
        for (uint32_t index = 0; index < WORDS; index++)
            WriteGpX(gp::DIAGNOSTIC_BUFFER + index, path == UINT32_MAX ? 0 : PatternWord(path, index));
    };
    // Counts the words found as expected; the first one that is not.
    auto record = [check](EffectTransfer transfer, bool ended, uint32_t total, auto found) {
        EffectTransferResult &result = check->results[static_cast<uint32_t>(transfer)];
        result.ended = ended;
        result.total = total;
        bool mismatched = false;
        for (uint32_t index = 0; index < total; index++) {
            uint32_t expected = 0;
            uint32_t value = found(index, &expected);
            if (value == expected) {
                result.matched++;
            } else if (!mismatched) {
                mismatched = true;
                result.firstIndex = index;
                result.firstExpected = expected;
                result.firstFound = value;
            }
        }
    };
    auto readScratchWord = [scratch](uint32_t offset) {
        uint32_t value = 0;
        ReadScratch(scratch + offset, &value, 4);
        return value & 0xFFFFFF;
    };
    const uint32_t write = gp::LINE_WRITE_CONTROL;
    const uint32_t read = gp::LINE_READ_CONTROL;
    const uint32_t linear = 0x20;

    // X to scratch, linear: the base 0, the offset the scratch address.
    zeroScratch();
    fillBuffer(0);
    bool ended = RunDiagnosticBlock({0, write | linear, WORDS, gp::DIAGNOSTIC_BUFFER, scratch, 0, 0}, false);
    record(EffectTransfer::X_TO_SCRATCH_LINEAR, ended, WORDS, [&](uint32_t index, uint32_t *expected) {
        *expected = PatternWord(0, index);
        return readScratchWord(index * 4);
    });
    // X to scratch, circular: a ring at +0x400 of 0x400 bytes, offset 0.
    fillBuffer(1);
    ended = RunDiagnosticBlock({0, write, WORDS, gp::DIAGNOSTIC_BUFFER, 0, scratch + 0x400, 0x400 - 1}, false);
    record(EffectTransfer::X_TO_SCRATCH_CIRCULAR, ended, WORDS, [&](uint32_t index, uint32_t *expected) {
        *expected = PatternWord(1, index);
        return readScratchWord(0x400 + index * 4);
    });
    // Scratch to X, linear.
    fillScratch(0x800, 2, WORDS);
    fillBuffer(UINT32_MAX);
    ended = RunDiagnosticBlock({0, read | linear, WORDS, gp::DIAGNOSTIC_BUFFER, scratch + 0x800, 0, 0}, false);
    record(EffectTransfer::SCRATCH_TO_X_LINEAR, ended, WORDS, [&](uint32_t index, uint32_t *expected) {
        *expected = PatternWord(2, index);
        return ReadGpX(gp::DIAGNOSTIC_BUFFER + index);
    });
    // Scratch to X, circular: a ring at +0xC00, offset 0.
    fillScratch(0xC00, 3, WORDS);
    fillBuffer(UINT32_MAX);
    ended = RunDiagnosticBlock({0, read, WORDS, gp::DIAGNOSTIC_BUFFER, 0, scratch + 0xC00, 0x400 - 1}, false);
    record(EffectTransfer::SCRATCH_TO_X_CIRCULAR, ended, WORDS, [&](uint32_t index, uint32_t *expected) {
        *expected = PatternWord(3, index);
        return ReadGpX(gp::DIAGNOSTIC_BUFFER + index);
    });
    // X to scratch, circular across the end: a ring of 0x100 bytes at +0x1000, offset 0xC0: 16 words to its end, 16
    // from its start.
    fillBuffer(4);
    ended = RunDiagnosticBlock({0, write, WORDS, gp::DIAGNOSTIC_BUFFER, 0xC0, scratch + 0x1000, 0x100 - 1}, false);
    record(EffectTransfer::X_TO_SCRATCH_CIRCULAR_WRAP, ended, WORDS, [&](uint32_t index, uint32_t *expected) {
        *expected = PatternWord(4, index);
        return readScratchWord(0x1000 + (0xC0 + index * 4) % 0x100);
    });
    // Scratch to MIXBUF (14 mixbins, as the test frames inject), mixbin 12 copied after the chains.
    fillScratch(0x1400, 5, MIXBUF_WORDS);
    ended = RunDiagnosticBlock({0, read, MIXBUF_WORDS, gp::MIXBUF, 0, scratch + 0x1400, MIXBUF_WORDS * 4 - 1}, true);
    record(EffectTransfer::SCRATCH_TO_MIXBUF, ended, WORDS, [&](uint32_t index, uint32_t *expected) {
        *expected = PatternWord(5, 12 * WORDS + index);
        return ReadGpX(gp::DIAGNOSTIC_COPY + index);
    });
    FreeScratch(scratch, BYTES);
    return Result::SUCCESS;
}

Result SetEffectLoadTest(uint32_t extraCycles)
{
    std::lock_guard guard(lock);
    if (!state.running)
        return Result::UNSUPPORTED;
    WriteGpX(gp::HOST_BURN_CYCLES, std::min(extraCycles, 0xFFFFFFu));
    return Result::SUCCESS;
}

}  // namespace xodk::audio::apu
