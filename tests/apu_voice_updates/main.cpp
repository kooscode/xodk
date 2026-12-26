// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What a title pays to drive many APU voices from its main loop, as a software mixer moved onto the APU would: 96 looped
// sounds on a voice pool (apu::CreateVoicePool), and each frame every voice's six channel gains and master gain set
// again (a listener moving through the scene), then each sound's gain and pan in one call (SetPoolSoundGainAndPan),
// pitches, and one-shot sounds started on a full pool (on its spare voices, without waiting for the oldest to stop).
// A sound's handle (PoolSound) must be refused once its voice plays another sound. Each cost is timed with the time
// stamp counter and printed as "apu_voice_updates: RESULT name microseconds", with PASS or FAIL lines for the calls'
// results and "apu_voice_updates: done, N passed, M failed" at the end.

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <thread>
#include <x86intrin.h>
#include <xodk.hpp>

#include "test_status.hpp"

namespace apu = xodk::audio::apu;
namespace status = tests::status;

namespace {

int passes = 0;
int failures = 0;

void Report(bool passed, const char *check, const char *detail)
{
    if (passed)
        passes++;
    else
        failures++;
    status::Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, "apu_voice_updates: %s %s (%s)\n", passed ? "PASS" : "FAIL", check,
                   detail);
}

// The processor's clock, for turning time stamp counts into microseconds.
constexpr double CYCLES_PER_MICROSECOND = 733.333;

void Result(const char *name, uint64_t cycles, uint32_t count)
{
    std::printf("apu_voice_updates: RESULT %s %.2f microseconds (%u calls)\n", name, static_cast<double>(cycles) / count / CYCLES_PER_MICROSECOND,
                count);
}

constexpr uint32_t SAMPLE_RATE = 22050;
constexpr uint32_t VOICES = 96;
constexpr uint32_t FRAMES = 300;

// Half a second of a quiet 220 Hz tone, kept while voices play it.
std::array<int16_t, SAMPLE_RATE / 2> tone;

// The six channel gains for a pan from -1 (left) to 1 (right), at gain (front left, front right, the rest silent).
void PanGains(float pan, float gain, float (&gains)[6])
{
    float angle = (pan + 1.0f) * std::numbers::pi_v<float> / 4.0f;
    gains[0] = gain * std::cos(angle);
    gains[1] = gain * std::sin(angle);
    gains[2] = gains[3] = gains[4] = gains[5] = 0.0f;
}

}  // namespace

int main()
{
    status::Start("apu_voice_updates", 1);
    status::Begin("APU voice update cost");
    for (size_t index = 0; index < tone.size(); index++)
        tone[index] = static_cast<int16_t>(800.0f * std::sin(2.0f * std::numbers::pi_v<float> * 220.0f * static_cast<float>(index) / SAMPLE_RATE));
    apu::Result started = apu::Initialize();
    Report(started == apu::Result::SUCCESS, "the APU starts", apu::DescribeResult(started));
    if (started != apu::Result::SUCCESS) {
        std::printf("apu_voice_updates: done, %d passed, %d failed\n", passes, failures);
        return 0;
    }
    apu::Result made = apu::Result::SUCCESS;
    apu::VoicePool *pool = apu::CreateVoicePool(VOICES, apu::WhenPoolFull::STOP_OLDEST, &made);
    Report(pool != nullptr, "a pool of 96 voices", apu::DescribeResult(made));
    if (pool == nullptr) {
        apu::Shutdown();
        std::printf("apu_voice_updates: done, %d passed, %d failed\n", passes, failures);
        return 0;
    }
    static const apu::Sound sound{{tone.data(), static_cast<uint32_t>(tone.size() * sizeof(int16_t))},
                                  {SAMPLE_RATE, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}};

    // 96 looped sounds, each started on its own voice, with their handles.
    std::array<apu::PoolSound, VOICES> handles{};
    uint64_t start = __rdtsc();
    int playFailures = 0;
    for (uint32_t voice = 0; voice < VOICES; voice++) {
        uint32_t number = apu::NO_POOL_VOICE;
        if (apu::PlaySound(pool, sound, {.gain = 0.2f, .looping = true}, &number) != apu::Result::SUCCESS)
            playFailures++;
        handles[voice] = apu::GetPoolSound(pool, number);
    }
    Result("start a looped sound on a stopped pool voice", __rdtsc() - start, VOICES);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%d failed, %u busy", playFailures, apu::CountBusyPoolVoices(pool));
    Report(playFailures == 0 && apu::CountBusyPoolVoices(pool) == VOICES, "96 looped sounds play", detail);

    // Every frame, every voice panned and scaled again, as a listener moves.
    uint64_t gainCycles = 0;
    uint64_t masterCycles = 0;
    int updateFailures = 0;
    for (uint32_t frame = 0; frame < FRAMES; frame++) {
        for (uint32_t number = 0; number < VOICES; number++) {
            apu::Voice *voice = apu::GetPoolVoice(pool, number);
            float pan = std::sin(static_cast<float>(frame + number) * 0.05f);
            float gains[6];
            PanGains(pan, 1.0f, gains);
            uint64_t before = __rdtsc();
            if (apu::SetChannelGains(*voice, gains[0], gains[1], gains[2], gains[3], gains[4], gains[5]) != apu::Result::SUCCESS)
                updateFailures++;
            uint64_t between = __rdtsc();
            if (apu::SetMasterGain(*voice, 0.1f + 0.1f * static_cast<float>((frame + number) % 8) / 8.0f) != apu::Result::SUCCESS)
                updateFailures++;
            uint64_t after = __rdtsc();
            gainCycles += between - before;
            masterCycles += after - between;
        }
    }
    Result("SetChannelGains on a playing voice", gainCycles, VOICES * FRAMES);
    Result("SetMasterGain on a playing voice", masterCycles, VOICES * FRAMES);
    Result("a frame of 96 voices panned and scaled", gainCycles + masterCycles, FRAMES);
    std::snprintf(detail, sizeof(detail), "%d failed", updateFailures);
    Report(updateFailures == 0, "every gain update succeeds", detail);

    // Each sound's gain and pan in one call, through its handle.
    uint64_t gainPanCycles = 0;
    int gainPanFailures = 0;
    for (uint32_t frame = 0; frame < FRAMES; frame++) {
        for (uint32_t sound = 0; sound < VOICES; sound++) {
            float pan = std::sin(static_cast<float>(frame + sound) * 0.05f);
            uint64_t before = __rdtsc();
            if (apu::SetPoolSoundGainAndPan(pool, handles[sound], 0.5f + 0.5f * static_cast<float>((frame + sound) % 8) / 8.0f, pan)
                != apu::Result::SUCCESS)
                gainPanFailures++;
            gainPanCycles += __rdtsc() - before;
        }
    }
    Result("SetPoolSoundGainAndPan on a playing sound", gainPanCycles, VOICES * FRAMES);
    Result("a frame of 96 sounds moved with SetPoolSoundGainAndPan", gainPanCycles, FRAMES);
    std::snprintf(detail, sizeof(detail), "%d failed", gainPanFailures);
    Report(gainPanFailures == 0, "every gain and pan through a handle succeeds", detail);

    // Pitches (Doppler on looped sounds).
    uint64_t pitchCycles = 0;
    for (uint32_t frame = 0; frame < FRAMES; frame++) {
        for (uint32_t number = 0; number < VOICES; number++) {
            apu::Voice *voice = apu::GetPoolVoice(pool, number);
            uint64_t before = __rdtsc();
            static_cast<void>(apu::SetPitch(*voice, 0.9f + 0.2f * static_cast<float>((frame + number) % 16) / 16.0f));
            pitchCycles += __rdtsc() - before;
        }
    }
    Result("SetPitch on a playing voice", pitchCycles, VOICES * FRAMES);

    // The APU traps on a playback rate of 4 x 48 kHz or more (192 kHz): a pitch reaching it is refused, nothing written.
    apu::Voice *first = apu::GetPoolVoice(pool, 0);
    // Just under the limit (sample rate x pitch rounds; the exact limit itself may come out a hair above it).
    apu::Result atLimit = apu::SetPitch(*first, 191000.0f / SAMPLE_RATE);
    apu::Result pastLimit = apu::SetPitch(*first, 192000.0f / SAMPLE_RATE);
    apu::Result belowLimit = apu::SetPitch(*first, 150.0f / SAMPLE_RATE);
    std::snprintf(detail, sizeof(detail), "at 191 kHz %s, at 192 kHz %s, at 150 Hz %s", apu::DescribeResult(atLimit), apu::DescribeResult(pastLimit), apu::DescribeResult(belowLimit));
    Report(atLimit == apu::Result::SUCCESS && pastLimit == apu::Result::INVALID_PARAMETER && belowLimit == apu::Result::INVALID_PARAMETER,
           "pitches outside the APU's playback rates are refused", detail);
    static_cast<void>(apu::SetPitch(*first, 1.0f));

    // One-shot sounds on the full pool, as a title starts them: four a frame (16 ms apart). Each stops the oldest sound and
    // plays on a spare; then the same back to back, where the spares run out and each start waits for a stop.
    constexpr uint32_t SHOTS = 200;
    uint64_t shotCycles = 0;
    int shotFailures = 0;
    for (uint32_t shot = 0; shot < SHOTS; shot++) {
        if (shot % 4 == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        uint64_t before = __rdtsc();
        if (apu::PlaySound(pool, sound, {.gain = 0.2f, .pan = -0.5f}) != apu::Result::SUCCESS)
            shotFailures++;
        shotCycles += __rdtsc() - before;
    }
    Result("start a one-shot sound on a full pool, four a frame", shotCycles, SHOTS);
    start = __rdtsc();
    for (uint32_t shot = 0; shot < SHOTS; shot++) {
        if (apu::PlaySound(pool, sound, {.gain = 0.2f, .pan = -0.5f}) != apu::Result::SUCCESS)
            shotFailures++;
    }
    Result("start a one-shot sound on a full pool, back to back", __rdtsc() - start, SHOTS);
    std::snprintf(detail, sizeof(detail), "%d failed", shotFailures);
    Report(shotFailures == 0, "one-shot sounds on a full pool", detail);

    // The first looped sounds' voices went to the one-shots: their handles are refused.
    apu::Result stale = apu::SetPoolSoundGainAndPan(pool, handles[0], 1.0f, 0.0f);
    std::snprintf(detail, sizeof(detail), "voice %s, gain and pan %s", apu::GetPoolSoundVoice(pool, handles[0]) == nullptr ? "refused" : "given",
                  apu::DescribeResult(stale));
    Report(apu::GetPoolSoundVoice(pool, handles[0]) == nullptr && stale == apu::Result::INVALID_STATE, "a sound's handle is refused once its voice is reused",
           detail);
    std::snprintf(detail, sizeof(detail), "%u voices, %u spares", apu::GetPoolVoiceCount(pool), apu::GetPoolVoiceCount(pool) - VOICES);
    Report(apu::GetPoolVoiceCount(pool) == VOICES + apu::POOL_SPARE_VOICES, "a STOP_OLDEST pool makes its spare voices", detail);

    start = __rdtsc();
    uint32_t busy = 0;
    for (uint32_t round = 0; round < 100; round++)
        busy += apu::CountBusyPoolVoices(pool);
    Result("CountBusyPoolVoices on 96 voices", __rdtsc() - start, 100);
    static_cast<void>(busy);

    apu::DestroyVoicePool(pool);
    apu::Shutdown();
    std::printf("apu_voice_updates: done, %d passed, %d failed\n", passes, failures);
    status::Finish();
    return 0;
}
