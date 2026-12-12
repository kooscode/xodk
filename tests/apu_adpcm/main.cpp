// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Xbox ADPCM voices play their whole buffer: the voice processor counts a buffer's offsets in samples for ADPCM as for
// PCM (an ADPCM block of 36 bytes a channel is 64 samples), so a static buffer of one second played once stops after one
// second, mono and stereo, as the same second of PCM does; a looped one goes through all its samples; and a stream's
// buffer of more than 65535 samples (several segments) plays to its end (its callback runs after its whole length). Each
// check prints "apu_adpcm: PASS ..." or "apu_adpcm: FAIL ..." to the debug output; INFO lines show what
// SetPlaybackOffset does.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <xodk.hpp>

#include "test_status.hpp"

namespace apu = xodk::audio::apu;
namespace memory = xodk::runtime::memory;
namespace status = tests::status;

namespace {

int failures = 0;

constexpr uint32_t SAMPLE_RATE = 48000;
constexpr uint32_t ADPCM_BLOCK_BYTES = 36;  // a channel's
constexpr uint32_t ADPCM_SAMPLES_PER_BLOCK = 64;
// One second of ADPCM.
constexpr uint32_t SECOND_BLOCKS = SAMPLE_RATE / ADPCM_SAMPLES_PER_BLOCK;
// A stream buffer of 2000 blocks: 128000 samples, more than one segment's 65535.
constexpr uint32_t STREAM_BLOCKS = 2000;

void Report(bool passed, const char *check, const char *detail)
{
    if (!passed)
        failures++;
    status::Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, "apu_adpcm: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail);
}

double MillisecondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// Zeroed Xbox ADPCM blocks (predictor 0, step index 0, codes 0: silence) in contiguous memory, or null.
void *SilentAdpcm(uint32_t blocks, uint32_t channels)
{
    uint32_t bytes = blocks * ADPCM_BLOCK_BYTES * channels;
    void *data = memory::AllocateContiguous(bytes);
    if (data != nullptr)
        std::memset(data, 0, bytes);
    return data;
}

// Starts the voice and waits (up to timeoutMilliseconds) for it to stop; the milliseconds it played, or -1 when it was
// still playing at the timeout or did not start.
double PlayUntilStopped(apu::Voice &voice, double timeoutMilliseconds)
{
    auto start = std::chrono::steady_clock::now();
    if (apu::StartVoice(voice) != apu::Result::SUCCESS)
        return -1.0;
    while (apu::GetVoiceState(voice) != apu::VoiceState::STOPPED) {
        if (MillisecondsSince(start) > timeoutMilliseconds) {
            (void)apu::StopVoice(voice);
            return -1.0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return MillisecondsSince(start);
}

// A static voice playing buffer once: how long it played against the expected milliseconds (within 5 %).
void CheckOneShot(const char *check, const apu::Format &format, const apu::Buffer &buffer, double expectedMilliseconds)
{
    apu::Voice voice;
    char detail[160];
    if (apu::CreateVoice(voice, format) != apu::Result::SUCCESS || apu::SubmitBuffer(voice, buffer) != apu::Result::SUCCESS) {
        Report(false, check, "CreateVoice or SubmitBuffer failed");
        return;
    }
    double played = PlayUntilStopped(voice, expectedMilliseconds * 2.0 + 500.0);
    apu::DestroyVoice(voice);
    std::snprintf(detail, sizeof(detail), "(played %.0f ms, expected %.0f ms)", played, expectedMilliseconds);
    Report(played > expectedMilliseconds * 0.95 && played < expectedMilliseconds * 1.05, check, detail);
}

void TestOneShots()
{
    // PCM first, as the reference the ADPCM voices must match.
    void *pcm = memory::AllocateContiguous(SAMPLE_RATE * 2);
    void *mono = SilentAdpcm(SECOND_BLOCKS, 1);
    void *stereo = SilentAdpcm(SECOND_BLOCKS, 2);
    if (pcm == nullptr || mono == nullptr || stereo == nullptr) {
        Report(false, "one-shot buffers", "AllocateContiguous failed");
        return;
    }
    std::memset(pcm, 0, SAMPLE_RATE * 2);
    CheckOneShot("PCM one second played once", {SAMPLE_RATE, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}, {pcm, SAMPLE_RATE * 2}, 1000.0);
    CheckOneShot("ADPCM mono one second played once", {SAMPLE_RATE, 1, 0, apu::Codec::ADPCM, apu::VoiceType::STATIC_2D},
                 {mono, SECOND_BLOCKS * ADPCM_BLOCK_BYTES}, 1000.0);
    CheckOneShot("ADPCM stereo one second played once", {SAMPLE_RATE, 2, 0, apu::Codec::ADPCM, apu::VoiceType::STATIC_2D},
                 {stereo, SECOND_BLOCKS * ADPCM_BLOCK_BYTES * 2}, 1000.0);
    // SetPlaybackOffset, set while the voice plays (block 375 of 750, half a second) and while it is stopped: on a 1.6 the
    // voice plays on from the start either way, PCM as ADPCM, so these are INFO lines, not checks.
    apu::Voice voice;
    if (apu::CreateVoice(voice, {SAMPLE_RATE, 1, 0, apu::Codec::ADPCM, apu::VoiceType::STATIC_2D}) == apu::Result::SUCCESS
        && apu::SubmitBuffer(voice, {mono, SECOND_BLOCKS * ADPCM_BLOCK_BYTES}) == apu::Result::SUCCESS && apu::StartVoice(voice) == apu::Result::SUCCESS) {
        auto start = std::chrono::steady_clock::now();
        apu::Result set = apu::SetPlaybackOffset(voice, SECOND_BLOCKS / 2 * ADPCM_BLOCK_BYTES);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        uint32_t position = apu::GetPlaybackOffset(voice);
        while (apu::GetVoiceState(voice) != apu::VoiceState::STOPPED && MillisecondsSince(start) < 1500.0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        double played = MillisecondsSince(start);
        apu::DestroyVoice(voice);
        status::Report(status::Verdict::INFO, "apu_adpcm: INFO ADPCM offset of half a second set while playing: %s, position %lu 20 ms later, played %.0f ms\n",
                       apu::DescribeResult(set), static_cast<unsigned long>(position), played);
    }
    apu::Voice stopped;
    if (apu::CreateVoice(stopped, {SAMPLE_RATE, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}) == apu::Result::SUCCESS
        && apu::SubmitBuffer(stopped, {pcm, SAMPLE_RATE * 2}) == apu::Result::SUCCESS) {
        apu::Result set = apu::SetPlaybackOffset(stopped, SAMPLE_RATE);
        double played = PlayUntilStopped(stopped, 2500.0);
        apu::DestroyVoice(stopped);
        status::Report(status::Verdict::INFO, "apu_adpcm: INFO PCM offset of half a second set while stopped: %s, then played %.0f ms\n",
                       apu::DescribeResult(set), played);
    }
    apu::Voice playing;
    if (apu::CreateVoice(playing, {SAMPLE_RATE, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}) == apu::Result::SUCCESS
        && apu::SubmitBuffer(playing, {pcm, SAMPLE_RATE * 2}) == apu::Result::SUCCESS && apu::StartVoice(playing) == apu::Result::SUCCESS) {
        auto start = std::chrono::steady_clock::now();
        apu::Result set = apu::SetPlaybackOffset(playing, SAMPLE_RATE);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        uint32_t position = apu::GetPlaybackOffset(playing);
        while (apu::GetVoiceState(playing) != apu::VoiceState::STOPPED && MillisecondsSince(start) < 1500.0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        double played = MillisecondsSince(start);
        apu::DestroyVoice(playing);
        status::Report(status::Verdict::INFO, "apu_adpcm: INFO PCM offset of half a second set while playing: %s, position %lu 20 ms later, played %.0f ms\n",
                       apu::DescribeResult(set), static_cast<unsigned long>(position), played);
    }
    memory::FreeContiguous(pcm);
    memory::FreeContiguous(mono);
    memory::FreeContiguous(stereo);
}

void TestLoop()
{
    void *mono = SilentAdpcm(SECOND_BLOCKS, 1);
    apu::Voice voice;
    char detail[160];
    if (mono == nullptr || apu::CreateVoice(voice, {SAMPLE_RATE, 1, 0, apu::Codec::ADPCM, apu::VoiceType::STATIC_2D}) != apu::Result::SUCCESS
        || apu::SubmitBuffer(voice, {mono, SECOND_BLOCKS * ADPCM_BLOCK_BYTES}) != apu::Result::SUCCESS
        || apu::SetLooping(voice, true) != apu::Result::SUCCESS || apu::StartVoice(voice) != apu::Result::SUCCESS) {
        Report(false, "ADPCM loop", "the voice did not start");
        memory::FreeContiguous(mono);
        return;
    }
    // 1.5 s: the position goes up to the last sample, wraps to the start and keeps playing.
    // The first read waits for the voice processor to have taken the voice (before, it shows the last voice's position).
    auto start = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    uint32_t previous = apu::GetPlaybackOffset(voice);
    uint32_t highest = previous;
    uint32_t wraps = 0;
    while (MillisecondsSince(start) < 1500.0) {
        uint32_t position = apu::GetPlaybackOffset(voice);
        if (position > highest)
            highest = position;
        if (position < previous)
            wraps++;
        previous = position;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    bool playing = apu::GetVoiceState(voice) == apu::VoiceState::PLAYING;
    apu::DestroyVoice(voice);
    memory::FreeContiguous(mono);
    uint32_t lastSample = SECOND_BLOCKS * ADPCM_SAMPLES_PER_BLOCK - 1;
    std::snprintf(detail, sizeof(detail), "(highest position %lu of %lu, %lu wraps in 1.5 s, %s)", static_cast<unsigned long>(highest),
                  static_cast<unsigned long>(lastSample), static_cast<unsigned long>(wraps), playing ? "playing" : "stopped");
    Report(highest > lastSample - SAMPLE_RATE / 20 && highest <= lastSample && wraps == 1 && playing, "ADPCM loop", detail);
}

std::atomic<int> streamBuffersPlayed = 0;

void CountPlayedBuffer(apu::Voice *, void *)
{
    streamBuffersPlayed++;
}

void TestStream()
{
    void *stream = SilentAdpcm(STREAM_BLOCKS, 1);
    apu::Voice voice;
    char detail[160];
    static apu::Buffer buffer{};
    buffer = {stream, STREAM_BLOCKS * ADPCM_BLOCK_BYTES};
    if (stream == nullptr || apu::CreateVoice(voice, {SAMPLE_RATE, 1, 0, apu::Codec::ADPCM, apu::VoiceType::STREAM_2D}) != apu::Result::SUCCESS) {
        Report(false, "ADPCM stream buffer of 128000 samples", "CreateVoice failed");
        memory::FreeContiguous(stream);
        return;
    }
    // A stream keeps playing (silence) after its last buffer: the buffer has played when its callback runs.
    apu::SetBufferCallback(voice, CountPlayedBuffer, nullptr);
    double played = -1.0;
    if (apu::QueueBuffer(voice, buffer) == apu::Result::SUCCESS && apu::StartVoice(voice) == apu::Result::SUCCESS) {
        auto start = std::chrono::steady_clock::now();
        while (streamBuffersPlayed == 0 && MillisecondsSince(start) < 6000.0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (streamBuffersPlayed > 0)
            played = MillisecondsSince(start);
    }
    apu::DestroyVoice(voice);
    memory::FreeContiguous(stream);
    double expected = STREAM_BLOCKS * ADPCM_SAMPLES_PER_BLOCK * 1000.0 / SAMPLE_RATE;
    std::snprintf(detail, sizeof(detail), "(played %.0f ms, expected %.0f ms; %d buffer callbacks)", played, expected, streamBuffersPlayed.load());
    Report(played > expected * 0.95 && played < expected * 1.05 && streamBuffersPlayed == 1, "ADPCM stream buffer of 128000 samples", detail);
}

}  // namespace

int main()
{
    status::Start("apu_adpcm", 3);
    if (apu::Initialize() != apu::Result::SUCCESS) {
        Report(false, "Initialize", "the APU did not start");
    } else {
        status::Begin("one-shots");
        TestOneShots();
        status::Begin("loop");
        TestLoop();
        status::Begin("stream");
        TestStream();
        apu::Shutdown();
    }
    std::printf("apu_adpcm: done, %d passed, %d failed\n", 5 - failures, failures);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
