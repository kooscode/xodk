// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2025-2026 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// SDL's audio driver on the APU (xodk::audio::apu). SDL's mixed output goes to looping voices: one for mono and stereo,
// and for surround one voice per channel pair (or lone channel) routed to the speaker mixbins: front left and right,
// centre and LFE, rear left and right (SDL's channel orders, SDL_audio.h). 7.1 and 6.1 are opened as 5.1, which SDL
// mixes down to. The driver shares the APU with the title's own voices (apu::Acquire). It takes the name of SDL's dummy
// driver (DUMMYAUDIO_bootstrap), whose code is not built, so SDL's sources stay as they are. There is one playback
// device and no recording (no headset driver yet).
//
// Each voice loops over a ring of RING_CHUNKS chunks of one SDL buffer each, and the driver writes SDL's next buffer
// into the chunk the voice reaches next. When to write is decided from where the voice is playing (its playback
// offset, read again every POLL_INTERVAL_MS), never from counted completions, as the nxdk-sdl3 audio driver's fix does
// for the AC'97 queue (kooscode/nxdk-sdl3 11aeba8): completions that merge or get lost cannot stall or overrun the
// stream. Stream voices were not used: under xemu the first 32-sample frame of each buffer a stream switches to was
// played from that memory's previous contents (measured 2026-11-26: one click per buffer at any buffer size).
// When the voice reaches a chunk SDL has not written (an underrun), the ring is silenced, so it does not repeat stale
// sound, and writing goes on ahead of the voice; the debug output counts each underrun.

#include <array>
#include <atomic>
#include <cstring>
#include <xodk/audio/apu.hpp>
#include <xodk/profile/profile.hpp>
#include "runtime/kernel/kernel.h"

extern "C" {
#include "SDL_internal.h"
#include "audio/SDL_sysaudio.h"
}

namespace {

namespace apu = xodk::audio::apu;

// The chunks in each voice's ring: one plays while SDL's buffers wait in up to two others; the last is the one just
// played, which SDL's next buffer goes into.
constexpr int RING_CHUNKS = 4;
constexpr int MOST_CHUNKS_AHEAD = RING_CHUNKS - 2;

// The sample frames a chunk holds at 48 kHz when the title does not ask (SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES):
// 1024 (21.3 ms), so 43 to 64 ms are written ahead of the voice, room for an emulator's uneven timing.
constexpr int DEFAULT_SAMPLE_FRAMES = 1024;

// How often a waiting SDL thread looks at the voice again, and how long the voice may stand still before SDL goes on
// without it (an emulator that stalls; the buffer mixed then is dropped, and the debug output says so).
constexpr Uint32 POLL_INTERVAL_MS = 2;
constexpr Uint64 STALL_LIMIT_MS = 200;

// --- Channel layouts

// One voice of a layout: the channels it plays (one or two, from firstChannel on) and its six mixbin gains. A stereo
// voice's left channel goes to the even mixbins and its right channel to the odd ones; a mono voice's to all.
struct ChannelGroup {
    uint8_t firstChannel;
    uint8_t channels;
    std::array<float, 6> gains;  // front left, front right, centre, LFE, rear left, rear right
};

struct ChannelLayout {
    uint8_t groupCount;
    std::array<ChannelGroup, 3> groups;
};

constexpr std::array<float, 6> FRONT = {1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
constexpr std::array<float, 6> CENTRE_AND_LFE = {0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f};
constexpr std::array<float, 6> LFE_ONLY = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
constexpr std::array<float, 6> REAR = {0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f};

// The layouts for 1 to 6 channels, by channel count less one.
constexpr std::array<ChannelLayout, 6> LAYOUTS = {{
    {1, {{{0, 1, FRONT}}}},                                     // mono
    {1, {{{0, 2, FRONT}}}},                                     // FL FR
    {2, {{{0, 2, FRONT}, {2, 1, LFE_ONLY}}}},                   // FL FR LFE
    {2, {{{0, 2, FRONT}, {2, 2, REAR}}}},                       // FL FR BL BR
    {3, {{{0, 2, FRONT}, {2, 1, LFE_ONLY}, {3, 2, REAR}}}},     // FL FR LFE BL BR
    {3, {{{0, 2, FRONT}, {2, 2, CENTRE_AND_LFE}, {4, 2, REAR}}}},  // FL FR FC LFE BL BR
}};

constexpr int MAX_GROUPS = 3;
constexpr int MAX_CHANNELS = 6;

// --- The device

struct PrivateAudioData {
    const ChannelLayout *layout;
    apu::Voice voices[MAX_GROUPS];
    bool voiceCreated[MAX_GROUPS];
    // Each voice's ring (contiguous memory the APU reads), the APU's view of it, and the bytes of one chunk of it.
    void *ringMemory[MAX_GROUPS];
    apu::Buffer ringBuffers[MAX_GROUPS];
    uint32_t chunkBytes[MAX_GROUPS];
    int chunkFrames;
    int sampleRate;
    // Where SDL mixes; PlayDevice copies it into the rings.
    Uint8 *mixBuffer;
    int deviceBufferBytes;
    int bytesPerSample;
    // The chunk SDL's next buffer goes into, and whether that buffer is dropped (the voice stood still).
    int nextChunk;
    bool dropBuffer;
    // Underruns and dropped buffers so far, for the debug output.
    int underruns;
    int dropped;
    // Whether the profiler's "audio: SDL mix" span is open: from the buffer handed to SDL until it comes back.
    bool mixSpanOpen;
};

constexpr const char *MIX_SPAN = "audio: SDL mix";

PrivateAudioData &DataOf(SDL_AudioDevice *device)
{
    return *reinterpret_cast<PrivateAudioData *>(device->hidden);
}

// The bytes a sample takes for an SDL format; others are converted by SDL to signed 16-bit.
int BytesPerSampleOf(SDL_AudioSpec &spec)
{
    switch (spec.format) {
    case SDL_AUDIO_U8:
        return 1;
    case SDL_AUDIO_S32LE:
        return 4;
    case SDL_AUDIO_S16LE:
        return 2;
    default:
        spec.format = SDL_AUDIO_S16LE;
        return 2;
    }
}

// Copies the channels of group from SDL's interleaved frames into destination.
template <typename Sample>
void CopyGroup(const Uint8 *frames, int frameCount, int channels, const ChannelGroup &group, void *destination)
{
    const auto *source = reinterpret_cast<const Sample *>(frames) + group.firstChannel;
    auto *target = static_cast<Sample *>(destination);
    for (int frame = 0; frame < frameCount; frame++) {
        for (int channel = 0; channel < group.channels; channel++)
            *target++ = source[channel];
        source += channels;
    }
}

void CopyGroup(const PrivateAudioData &data, const Uint8 *frames, int frameCount, int channels, int group, void *destination)
{
    const ChannelGroup &channelGroup = data.layout->groups[group];
    switch (data.bytesPerSample) {
    case 1:
        CopyGroup<uint8_t>(frames, frameCount, channels, channelGroup, destination);
        break;
    case 4:
        CopyGroup<uint32_t>(frames, frameCount, channels, channelGroup, destination);
        break;
    default:
        CopyGroup<uint16_t>(frames, frameCount, channels, channelGroup, destination);
        break;
    }
}

// The chunk the voices are playing, from the first voice's offset (the others play in step with it).
int PlayingChunk(const PrivateAudioData &data)
{
    const int frame = static_cast<int>(apu::GetPlaybackOffset(data.voices[0]));
    return SDL_min(frame / data.chunkFrames, RING_CHUNKS - 1);
}

// The stream's buffered milliseconds, for the profiler's per-frame audio counts: the chunks written ahead of where
// the voices play, plus the rest of the chunk they are in.
void UpdateStreamBuffered(const PrivateAudioData &data)
{
    const int playing = PlayingChunk(data);
    const int ahead = (data.nextChunk - playing + RING_CHUNKS) % RING_CHUNKS;
    const int frameInChunk = data.chunkFrames > 0 ? static_cast<int>(apu::GetPlaybackOffset(data.voices[0])) % data.chunkFrames : 0;
    const uint64_t frames = static_cast<uint64_t>(ahead > 0 ? ahead - 1 : 0) * data.chunkFrames
                            + (ahead > 0 ? static_cast<uint64_t>(data.chunkFrames - frameInChunk) : 0);
    const int32_t milliseconds = data.sampleRate > 0 ? static_cast<int32_t>(frames * 1000 / static_cast<uint64_t>(data.sampleRate)) : 0;
    xodk::profile::SetAudioStreamBufferedMilliseconds(milliseconds);
}

// Silences every ring and starts writing again just ahead of the voices, after they reached a chunk SDL had not
// written.
void RecoverFromUnderrun(PrivateAudioData &data, int playingChunk)
{
    for (int group = 0; group < data.layout->groupCount; group++)
        memset(data.ringMemory[group], 0, data.chunkBytes[group] * RING_CHUNKS);
    data.nextChunk = (playingChunk + 1) % RING_CHUNKS;
    data.underruns++;
    xodk::profile::Mark("audio stream dry", data.underruns);
    DbgPrint("SDL audio: underrun %d\n", data.underruns);
}

void FreeDeviceData(PrivateAudioData *data)
{
    for (int group = 0; group < MAX_GROUPS; group++) {
        if (data->voiceCreated[group]) {
            static_cast<void>(apu::StopVoice(data->voices[group]));
            apu::DestroyVoice(data->voices[group]);
        }
        if (data->ringMemory[group] != nullptr)
            MmFreeContiguousMemory(data->ringMemory[group]);
    }
    SDL_free(data->mixBuffer);
    SDL_free(data);
}

// Sets up the device's voices and their silent rings; false (with SDL's error set) when the APU cannot.
bool CreateVoices(SDL_AudioDevice *device, PrivateAudioData &data)
{
    for (int group = 0; group < data.layout->groupCount; group++) {
        const ChannelGroup &channelGroup = data.layout->groups[group];
        apu::Format format{static_cast<uint32_t>(device->spec.freq), channelGroup.channels, static_cast<uint8_t>(data.bytesPerSample),
                           apu::Codec::PCM, apu::VoiceType::STATIC_2D};
        apu::Result result = apu::CreateVoice(data.voices[group], format);
        if (result != apu::Result::SUCCESS)
            return SDL_SetError("APU voice: %s", apu::DescribeResult(result));
        data.voiceCreated[group] = true;
        const std::array<float, 6> &gains = channelGroup.gains;
        static_cast<void>(apu::SetMasterGain(data.voices[group], 1.0f));
        static_cast<void>(apu::SetChannelGains(data.voices[group], gains[0], gains[1], gains[2], gains[3], gains[4], gains[5]));
        data.chunkBytes[group] = static_cast<uint32_t>(data.chunkFrames * channelGroup.channels * data.bytesPerSample);
        const uint32_t ringBytes = data.chunkBytes[group] * RING_CHUNKS;
        void *memory = MmAllocateContiguousMemoryEx(ringBytes, 0, 0xFFFFFFFF, 0, PAGE_READWRITE | PAGE_WRITECOMBINE);
        if (memory == nullptr)
            return SDL_SetError("Failed to allocate audio buffer");
        memset(memory, 0, ringBytes);
        data.ringMemory[group] = memory;
        data.ringBuffers[group] = apu::Buffer{memory, ringBytes};
        bool ready = apu::SubmitBuffer(data.voices[group], data.ringBuffers[group]) == apu::Result::SUCCESS
                     && apu::SetLooping(data.voices[group], true) == apu::Result::SUCCESS;
        if (!ready)
            return SDL_SetError("APU voice: the audio ring could not be set up");
    }
    return true;
}

bool OpenDevice(SDL_AudioDevice *device)
{
    // The APU mixes up to six speaker channels at any rate (48 kHz unless asked); SDL mixes 6.1 and 7.1 down to 5.1.
    if (device->spec.channels > MAX_CHANNELS)
        device->spec.channels = MAX_CHANNELS;
    if (device->spec.channels < 1)
        device->spec.channels = 2;
    if (device->spec.freq <= 0)
        device->spec.freq = 48000;
    if (SDL_GetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES) == nullptr)
        device->sample_frames = SDL_max(DEFAULT_SAMPLE_FRAMES * device->spec.freq / 48000, 128);
    int bytesPerSample = BytesPerSampleOf(device->spec);
    SDL_UpdatedAudioDeviceFormat(device);

    auto *data = static_cast<PrivateAudioData *>(SDL_calloc(1, sizeof(PrivateAudioData)));
    if (data == nullptr)
        return SDL_SetError("Failed to allocate audio private data");
    data->layout = &LAYOUTS[device->spec.channels - 1];
    data->bytesPerSample = bytesPerSample;
    data->chunkFrames = device->sample_frames;
    data->deviceBufferBytes = device->buffer_size;
    data->mixBuffer = static_cast<Uint8 *>(SDL_calloc(1, device->buffer_size));
    if (data->mixBuffer == nullptr) {
        SDL_free(data);
        return SDL_SetError("Failed to allocate audio mix buffer");
    }

    apu::Result result = apu::Acquire();
    if (result != apu::Result::SUCCESS) {
        FreeDeviceData(data);
        return SDL_SetError("APU: %s", apu::DescribeResult(result));
    }
    if (!CreateVoices(device, *data)) {
        FreeDeviceData(data);
        apu::Release();
        return false;
    }
    device->hidden = reinterpret_cast<SDL_PrivateAudioData *>(data);

    // The voices start together on their silent rings; SDL's first buffer goes into the chunk after the first.
    KIRQL previous = KeRaiseIrqlToDpcLevel();
    for (int group = 0; group < data->layout->groupCount; group++)
        static_cast<void>(apu::StartVoice(data->voices[group]));
    KfLowerIrql(previous);
    data->nextChunk = 1;
    data->sampleRate = device->spec.freq;
    xodk::profile::SetAudioStreamBufferedMilliseconds(0);
    DbgPrint("SDL audio: device opened at %lu ms\n", static_cast<unsigned long>(SDL_GetTicks()));
    return true;
}

void CloseDevice(SDL_AudioDevice *device)
{
    if (device->hidden == nullptr)
        return;
    PrivateAudioData *data = &DataOf(device);
    if (data->underruns > 0 || data->dropped > 0)
        DbgPrint("SDL audio: closed after %d underruns, %d dropped buffers\n", data->underruns, data->dropped);
    FreeDeviceData(data);
    device->hidden = nullptr;
    xodk::profile::SetAudioStreamBufferedMilliseconds(-1);
    apu::Release();
}

// Waits until the chunk SDL's next buffer goes into is free: the voices are no more than MOST_CHUNKS_AHEAD chunks
// behind it, and have not reached it.
bool WaitDevice(SDL_AudioDevice *device)
{
    PrivateAudioData &data = DataOf(device);
    data.dropBuffer = false;
    int lastChunk = -1;
    Uint64 stillSince = SDL_GetTicks();
    for (;;) {
        const int playing = PlayingChunk(data);
        const int ahead = (data.nextChunk - playing + RING_CHUNKS) % RING_CHUNKS;
        if (ahead == 0) {
            RecoverFromUnderrun(data, playing);
            UpdateStreamBuffered(data);
            return true;
        }
        if (ahead <= MOST_CHUNKS_AHEAD) {
            UpdateStreamBuffered(data);
            return true;
        }
        if (playing != lastChunk) {
            lastChunk = playing;
            stillSince = SDL_GetTicks();
        } else if (SDL_GetTicks() - stillSince > STALL_LIMIT_MS) {
            data.dropBuffer = true;
            data.dropped++;
            DbgPrint("SDL audio: the voice stands still, buffer %d dropped\n", data.dropped);
            return true;
        }
        SDL_Delay(POLL_INTERVAL_MS);
    }
}

Uint8 *GetDeviceBuffer(SDL_AudioDevice *device, int *bytes)
{
    PrivateAudioData &data = DataOf(device);
    *bytes = data.deviceBufferBytes;
    // SDL mixes its streams (and SDL_mixer its music and sounds) into the buffer between this call and PlayDevice.
    if (xodk::profile::IsRecording() && !data.mixSpanOpen) {
        xodk::profile::BeginScope(MIX_SPAN);
        data.mixSpanOpen = true;
    }
    return data.mixBuffer;
}

bool PlayDevice(SDL_AudioDevice *device, const Uint8 *buffer, int bytes)
{
    PrivateAudioData &data = DataOf(device);
    if (data.mixSpanOpen) {
        xodk::profile::EndScope(MIX_SPAN);
        data.mixSpanOpen = false;
    }
    if (data.dropBuffer)
        return true;
    const int frameCount = SDL_min(bytes / SDL_AUDIO_FRAMESIZE(device->spec), data.chunkFrames);
    for (int group = 0; group < data.layout->groupCount; group++) {
        auto *chunk = static_cast<Uint8 *>(data.ringMemory[group]) + data.chunkBytes[group] * data.nextChunk;
        const int groupFrameBytes = data.layout->groups[group].channels * data.bytesPerSample;
        if (data.layout->groupCount > 1)
            CopyGroup(data, buffer, frameCount, device->spec.channels, group, chunk);
        else
            memcpy(chunk, buffer, static_cast<size_t>(frameCount * groupFrameBytes));
        // A short buffer leaves the rest of its chunk silent.
        memset(chunk + frameCount * groupFrameBytes, 0, data.chunkBytes[group] - static_cast<uint32_t>(frameCount * groupFrameBytes));
    }
    // The writes to the write-combined rings reach memory before the voices get to them.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    data.nextChunk = (data.nextChunk + 1) % RING_CHUNKS;
    UpdateStreamBuffered(data);
    return true;
}

bool InitializeDriver(SDL_AudioDriverImpl *driver)
{
    driver->OpenDevice = OpenDevice;
    driver->CloseDevice = CloseDevice;
    driver->WaitDevice = WaitDevice;
    driver->GetDeviceBuf = GetDeviceBuffer;
    driver->PlayDevice = PlayDevice;
    driver->OnlyHasDefaultPlaybackDevice = true;
    driver->HasRecordingSupport = false;
    return true;
}

}  // namespace

extern "C" AudioBootStrap DUMMYAUDIO_bootstrap = {
    .name = "xodk_audio",
    .desc = "SDL XODK audio driver",
    .init = InitializeDriver,
    .demand_only = false,
    .is_preferred = true,
};
