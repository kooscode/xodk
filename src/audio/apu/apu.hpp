// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 Ryzee119
// SPDX-FileCopyrightText: 2026 XODK contributors

// Hardware audio on the MCPX audio processing unit: up to 256 voices mixed by the voice processor (64 of them 3D, with
// HRTF) into six speaker mixbins (front left and right, centre, LFE, rear left and right; the analogue output gets them
// mixed down to stereo), each playing PCM (8, 16, 24 in 32 or 32 bits) or Xbox ADPCM, mono or stereo, at any sample rate, from one
// buffer (played once or looped) or a stream of two queued buffers, with amplitude and filter envelopes and filters.
// The C API is <xodk/audio/apu.h>.
//
//     apu::Initialize();
//     apu::Voice voice;
//     apu::CreateVoice(voice, {44100, 2, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D});
//     apu::SubmitBuffer(voice, {samples, bytes});
//     apu::StartVoice(voice);
//
// The voice processor reads buffers from memory while they play: a buffer stays untouched until it has played (a
// stream's callback runs) or its voice is destroyed.

#pragma once

#include <atomic>
#include <cstdint>

namespace xodk::audio::apu {

enum class Result : uint8_t {
    SUCCESS,
    OUT_OF_MEMORY,
    OUT_OF_VOICES,
    INVALID_PARAMETER,
    INVALID_STATE,  // not allowed in the voice's current state
    UNSUPPORTED,
    QUEUE_FULL,     // a stream already has two buffers queued
    CHAIN_FULL,     // an effect chain already has its four effects
    TIMED_OUT,      // the DSP or the voice processor did not take a change in time
};

[[nodiscard]] const char *DescribeResult(Result result);

enum class VoiceState : uint32_t {
    PLAYING,
    PAUSED,
    STOPPING,  // released or stopped, still sounding
    STOPPED,
};

// 2D voices go to the speakers through per-channel gains; 3D voices through an HRTF filter (headphones).
enum class VoiceType : uint32_t {
    STATIC_2D,
    STREAM_2D,
    STATIC_3D,
    STREAM_3D,
};

enum class Codec : uint32_t {
    PCM,
    ADPCM,
};

struct Format {
    uint32_t sampleRate;
    uint8_t channels;        // 1 or 2
    uint8_t bytesPerSample;  // 1, 2, 3 (in a 4-byte container) or 4; ignored for ADPCM
    Codec codec;
    VoiceType type;
};

// The voice filter's modes; what modes 1-3 do depends on the voice: mono, stereo or 3D (https://xboxdevwiki.net/APU).
enum class FilterMode : uint32_t {
    BYPASS = 0,
    MONO_LOW_PASS = 1,
    MONO_PARAMETRIC_EQ = 2,
    MONO_LOW_PASS_PARAMETRIC_EQ = 3,
    STEREO_LOW_PASS = 1,
    STEREO_PARAMETRIC_EQ = 2,
    THREE_D_LOW_PASS_REVERB = 1,
    THREE_D_PARAMETRIC_EQ_REVERB = 2,
    THREE_D_REVERB = 3,
};

// One of the 128 global HRTF entries: a 31-tap filter for each ear, and the interaural delay in samples (positive
// delays the left ear).
struct HrtfFilter {
    int8_t left[31];
    int8_t right[31];
    int16_t interauralDelay;
};

inline constexpr uint32_t HRTF_ENTRIES = 128;
// The HRTF entry that turns HRTF off (the default).
inline constexpr uint16_t NO_HRTF = 0xFFFF;

// A buffer of samples the caller owns.
struct Buffer {
    const void *data;
    uint32_t bytes;
};

// An ADSR envelope, its times in 512-sample units (about 10.7 ms; 0 to 4095, 12-bit fields):
//
//     delay, attack (0 to full), hold (full), decay (full to sustain), sustain (until released), release (to 0)
struct Envelope {
    uint32_t delay;
    uint32_t attack;
    uint32_t hold;
    uint32_t decay;
    uint32_t sustainLevel;  // 0 to 255 (full)
    uint32_t release;
};

struct Voice;

// Runs at DISPATCH_LEVEL (in the APU's DPC) when a stream's buffer has played. It may queue a buffer
// (QueueBuffer); it must not stop or destroy the voice. It may use float and SSE code: the float state of the thread
// the DPC interrupted is saved around it, and it starts with a new thread's (rounding to nearest, exceptions masked).
using BufferCallback = void (*)(Voice *voice, void *context);

// A voice, which the caller allocates and keeps alive until DestroyVoice. Its members are the driver's: they mirror the
// voice's hardware configuration, so a change is a few register writes.
struct Voice {
    std::atomic<VoiceState> state;
    Format format;
    const Buffer *queuedBuffers[2];
    BufferCallback callback;
    void *callbackContext;
    float masterGain;
    float channelGains[6];  // front left, front right, centre, LFE, rear left, rear right
    float hrtfFrontGain;
    float hrtfRearGain;
    float reverbSendGain;  // SetVoiceSend (<xodk/audio/effects.hpp>)
    float submixSendGain;
    uint32_t sendSubmix;   // 1-4, 0: none
    float pitch;
    bool looping;
    bool streaming;
    bool amplitudeEnvelopeEnabled;
    bool filterEnvelopeEnabled;
    Envelope amplitudeEnvelope;
    Envelope filterEnvelope;
    uint32_t firstBufferEntry;
    uint32_t bufferEntryCount;
    uint32_t index;
    uint32_t bins;
    uint32_t formatWord;
    uint32_t envelope0;
    uint32_t amplitudeEnvelopeWord;
    uint32_t envelope1;
    uint32_t filterEnvelopeWord;
    uint32_t miscellaneous;
    uint32_t hrtfTarget;
    uint32_t volumeA;
    uint32_t volumeB;
    uint32_t volumeC;
    uint32_t lfoEnvelope;
    uint32_t filterA;
    uint32_t filterB;
    uint32_t pitchWord;
    uint32_t voiceOnFlags;
};

// --- The APU

// Starts the APU and the AC97 output (the GP DSP mixing to the speakers) for the first caller, and counts the callers
// after it. Several clients may share the APU (SDL's audio, a title's own voices): each calls Acquire and Release, and
// the APU stops when the last one has released it. Initialize and Shutdown are the same pair under the names a title
// that owns the APU alone uses, and they count with Acquire and Release. A title need not release it before it exits or
// launches another: the APU then stops itself. A start returns OUT_OF_MEMORY without the contiguous memory it needs,
// and TIMED_OUT when the voice processor takes no methods; the APU is then stopped and the debug output says why.
[[nodiscard]] Result Acquire();
void Release();

[[nodiscard]] Result Initialize();

// Gives back one caller's hold on the APU; after the last one, stops it and frees its memory. Destroy that caller's
// voices first.
void Shutdown();

// --- Voices

// Takes a hardware voice (a 3D one for the 3D types) and sets it up stopped, at full gain, front left and right.
[[nodiscard]] Result CreateVoice(Voice &voice, const Format &format);

// Stops the voice, waits for it to stop (up to 100 ms), and gives back its hardware voice and buffers.
void DestroyVoice(Voice &voice);

// Starts the voice from its buffer, or resumes a paused one.
[[nodiscard]] Result StartVoice(Voice &voice);

// Releases the voice: its amplitude envelope goes to its release phase.
[[nodiscard]] Result ReleaseVoice(Voice &voice);

// Stops the voice as soon as the hardware can; GetVoiceState says when it has. The voice is STOPPING until then: the
// voice processor takes the stop at its next frame (32 samples, 0.67 ms) and the APU's interrupt then marks the voice
// STOPPED: 0.4 to 0.5 ms on average on a 1.6, 0.7 ms at most (xemu: up to 5 ms; tests/title_helpers). SubmitBuffer, SetFormat and the
// envelopes' and filter's changes need a STOPPED voice.
[[nodiscard]] Result StopVoice(Voice &voice);

// How long StopVoiceAndWait waits by default, in microseconds: four times the longest stop measured.
inline constexpr uint32_t STOP_WAIT_MICROSECONDS = 20000;

// Stops the voice and waits until it is STOPPED, up to timeoutMicroseconds (the processor spins meanwhile): SUCCESS, or
// TIMED_OUT when it was not. For the title's threads, not a stream callback (the interrupt that marks the voice stopped
// cannot run under it).
[[nodiscard]] Result StopVoiceAndWait(Voice &voice, uint32_t timeoutMicroseconds = STOP_WAIT_MICROSECONDS);

// Plays a static voice's buffer again from its start, playing or not: stops it (StopVoiceAndWait), rewinds it to offset
// 0 and starts it, looping as it was set to. UNSUPPORTED for a stream.
[[nodiscard]] Result RestartVoice(Voice &voice);

// Pauses the voice where it is; StartVoice resumes it.
[[nodiscard]] Result PauseVoice(Voice &voice);

[[nodiscard]] VoiceState GetVoiceState(const Voice &voice);

// The voice's format; only on a stopped voice.
[[nodiscard]] Result SetFormat(Voice &voice, const Format &format);

// Gain 0 (muted) to 1 (full), linear amplitude: the voice is attenuated by -20 log10(gain) dB in the APU's 1/64 dB steps,
// muted below about -64 dB. The APU only attenuates, so 1 to 2 (accepted) play as 1.
[[nodiscard]] Result SetMasterGain(Voice &voice, float gain);

// The six channel gains of a 2D voice (combined with the master gain).
[[nodiscard]] Result SetChannelGains(Voice &voice, float frontLeft, float frontRight, float centre, float lfe, float rearLeft, float rearRight);

// Looping a static buffer.
[[nodiscard]] Result SetLooping(Voice &voice, bool looping);

// The playback rates (sample rate x pitch) the APU plays: its pitch field holds -8 to just under +2 octaves around
// 48 kHz. A higher rate makes the APU's front end trap and the console hang (observed on a 1.4 at exactly 4 x 48 kHz),
// so CreateVoice, SetFormat, SetPitch and PlaySound refuse rates outside these with INVALID_PARAMETER.
inline constexpr float MIN_PLAYBACK_RATE = 187.5f;
inline constexpr float MAX_PLAYBACK_RATE = 191967.6f;

// Whether the APU plays sampleRate x pitch.
[[nodiscard]] bool PlayableRate(float sampleRate, float pitch);

// Pitch as a multiple of the sample rate (1 the original); INVALID_PARAMETER when sample rate x pitch is outside
// MIN_PLAYBACK_RATE to MAX_PLAYBACK_RATE.
[[nodiscard]] Result SetPitch(Voice &voice, float pitch);

// The envelopes, or null to turn one off; turning one on or off needs a stopped voice, changing it does not.
[[nodiscard]] Result SetAmplitudeEnvelope(Voice &voice, const Envelope *envelope);
[[nodiscard]] Result SetFilterEnvelope(Voice &voice, const Envelope *envelope);

// The filter's mode, Q (0-7) and coefficients (b0, b1, b2, a1); only on a stopped voice.
[[nodiscard]] Result SetFilter(Voice &voice, FilterMode mode, uint8_t q, int16_t coefficient0, int16_t coefficient1, int16_t coefficient2,
                               int16_t coefficient3);

// The playing position in a static buffer, in samples of each channel (64 an ADPCM block).
[[nodiscard]] uint32_t GetPlaybackOffset(const Voice &voice);
// Moves a static voice to the sample at byteOffset in its buffer (for ADPCM, the start of the block it falls in). On a
// 1.6 the voice processor does not take the move, before the start or while the voice plays: the voice plays on from
// where it was (xemu takes it; tests/apu_adpcm shows both).
[[nodiscard]] Result SetPlaybackOffset(Voice &voice, uint32_t byteOffset);

// --- Buffers

// Gives a stopped voice one buffer to play once or loop (a static voice); it replaces the one before.
[[nodiscard]] Result SubmitBuffer(Voice &voice, const Buffer &buffer);

// Queues a buffer on a stream (up to two); when one has played, the callback runs and the next one plays. A buffer holds
// at most 16 segments of 65535 samples each (1023 blocks for ADPCM): about 21 s at 48 kHz in contiguous memory, less
// when its memory is in more pieces; a longer one gives OUT_OF_MEMORY.
[[nodiscard]] Result QueueBuffer(Voice &voice, const Buffer &buffer);

void SetBufferCallback(Voice &voice, BufferCallback callback, void *context);

// --- HRTF (3D voices)

// Sets HRTF entry index (0-127).
[[nodiscard]] Result SetHrtfFilter(uint32_t index, const HrtfFilter &filter);

// Sets HRTF entry index from the built-in measured filters for a direction: azimuth -180 to 180 degrees (0 in front,
// 90 to the right), elevation -40 to 90 (0 at ear level, 90 above).
[[nodiscard]] Result SetHrtfFilterFromAngles(uint32_t index, float azimuth, float elevation);

// The HRTF entry a 3D voice uses (NO_HRTF turns HRTF off), and its front and rear gains.
[[nodiscard]] Result SetHrtfTarget(Voice &voice, uint16_t index);
[[nodiscard]] Result SetHrtfGains(Voice &voice, float frontGain, float rearGain);

}  // namespace xodk::audio::apu
