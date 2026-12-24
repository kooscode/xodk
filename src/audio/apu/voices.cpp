// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 Ryzee119
// SPDX-FileCopyrightText: 2026 XODK contributors

// Voices: taking and giving back hardware voices (0-63 are 3D), starting, pausing, releasing and stopping them, and
// their configuration: format, gains (attenuations in the volume words), pitch, envelopes, filter, HRTF target and the
// effect sends. A Voice keeps a copy of its configuration words, so a change is a lock, the changed words and an unlock.
//
// A voice has eight volumes, each into a mixbin (a stereo voice's even volumes carry its left channel, the odd ones its
// right). Without HRTF: volumes 0-5 the six speakers, 6 and 7 the send (the reverb bus, mixbins 10 and 11, or a submix,
// mixbins 12 + 2n and 13 + 2n). With HRTF: volumes 0-3 the HRTF outputs (to mixbins 6-9, whatever the bins say), 4 and
// 5 the reverb send, 6 and 7 the submix send.

#include "audio/apu/driver.h"
#include "audio/apu/hardware_stop.h"

#include <algorithm>
#include <cmath>
#include <xodk/audio/effects.hpp>
#include <cstring>

namespace xodk::audio::apu {

namespace {

// The hardware voice words a 3D voice may take (voices 0-63), and the rest.
constexpr uint32_t WORDS_3D = MAX_3D_VOICES / 32;


bool IsThreeD(VoiceType type)
{
    return type == VoiceType::STATIC_3D || type == VoiceType::STREAM_3D;
}

// A free hardware voice of the kind asked for, taken; -1 when there is none.
int32_t AllocateVoice(bool threeD)
{
    PioSection section;
    uint32_t first = threeD ? 0 : WORDS_3D;
    uint32_t end = threeD ? WORDS_3D : MAX_VOICES / 32;
    for (uint32_t word = first; word < end; word++) {
        if (freeVoices[word] == 0)
            continue;
        uint32_t bit = __builtin_ctz(freeVoices[word]);
        freeVoices[word] &= ~(1u << bit);
        return static_cast<int32_t>(word * 32 + bit);
    }
    return -1;
}

void FreeVoice(uint32_t index)
{
    PioSection section;
    freeVoices[index / 32] |= 1u << (index % 32);
}

// The pitch word's value for a sample rate: 4096 * log2(rate / 48000), within the field's playable range (callers check
// PlayableRate first; the clamp keeps a value that slipped through from trapping the APU).
uint32_t PitchOf(float sampleRate)
{
    auto pitch = static_cast<int32_t>(4096.0f * std::log2(sampleRate / 48000.0f));
    pitch = std::clamp(pitch, -0x8000, 0x1FFF);
    return Field(PITCH_PITCH, static_cast<uint16_t>(static_cast<int16_t>(pitch)));
}

// A linear gain as the hardware's attenuation: 1/64 dB units, 12 bits, 0xFFF mute.
uint32_t AttenuationOf(float gain)
{
    if (gain <= 0.0f)
        return VOLUME_MUTE;
    // -20 log10(gain) = -6.0206 log2(gain)
    float decibels = -6.0206f * std::log2(gain);
    auto units = static_cast<int32_t>(decibels * 64.0f);
    if (units <= 0)
        return 0;
    if (units >= static_cast<int32_t>(VOLUME_MUTE))
        return VOLUME_MUTE;
    return static_cast<uint32_t>(units);
}

// Works out the voice's volume words from its gains (the header comment has the layout).
void UpdateVolumes(Voice &voice)
{
    uint32_t master = AttenuationOf(voice.masterGain);
    uint32_t reverbSend = master + AttenuationOf(voice.reverbSendGain);
    uint32_t submixSend = voice.sendSubmix != 0 ? master + AttenuationOf(voice.submixSendGain) : VOLUME_MUTE;
    uint32_t volume[8];
    if (voice.hrtfTarget != NO_HRTF) {
        uint32_t front = AttenuationOf(voice.hrtfFrontGain);
        uint32_t rear = AttenuationOf(voice.hrtfRearGain);
        volume[0] = master + front;
        volume[1] = master + front;
        volume[2] = master + rear;
        volume[3] = master + rear;
        volume[4] = reverbSend;
        volume[5] = reverbSend;
        volume[6] = submixSend;
        volume[7] = submixSend;
    } else {
        for (int channel = 0; channel < 6; channel++)
            volume[channel] = master + AttenuationOf(voice.channelGains[channel]);
        // One send: the submix's when there is one, else the reverb's.
        uint32_t send = voice.sendSubmix != 0 ? submixSend : reverbSend;
        volume[6] = send;
        volume[7] = send;
    }
    for (uint32_t &value : volume) {
        if (value > VOLUME_MUTE)
            value = VOLUME_MUTE;
    }
    voice.volumeA = Field(VOLUME_A_VOLUME0, volume[0]) | Field(VOLUME_A_VOLUME1, volume[1]) | Field(VOLUME_A_VOLUME6_BITS0, volume[6])
                    | Field(VOLUME_A_VOLUME7_BITS0, volume[7]);
    voice.volumeB = Field(VOLUME_B_VOLUME2, volume[2]) | Field(VOLUME_B_VOLUME3, volume[3]) | Field(VOLUME_B_VOLUME6_BITS4, volume[6] >> 4)
                    | Field(VOLUME_B_VOLUME7_BITS4, volume[7] >> 4);
    voice.volumeC = Field(VOLUME_C_VOLUME4, volume[4]) | Field(VOLUME_C_VOLUME5, volume[5]) | Field(VOLUME_C_VOLUME6_BITS8, volume[6] >> 8)
                    | Field(VOLUME_C_VOLUME7_BITS8, volume[7] >> 8);
}

void WriteVolumes(const Voice &voice)
{
    WriteVoiceMethods(voice, {{PIO_SET_VOICE_VOLUME_A, voice.volumeA}, {PIO_SET_VOICE_VOLUME_B, voice.volumeB}, {PIO_SET_VOICE_VOLUME_C, voice.volumeC}});
}

// Replaces the bits of word that mask covers with value.
void SetBits(uint32_t &word, uint32_t mask, uint32_t value)
{
    word = (word & ~mask) | Field(mask, value);
}

// A command that changes a running voice's state, at DISPATCH_LEVEL so the DPC does not run in between.
using DispatchLevel = PioSection;

}  // namespace

uint32_t ContainerSizeOf(const Format &format)
{
    if (format.codec == Codec::ADPCM)
        return CONTAINER_SIZE_ADPCM;
    switch (format.bytesPerSample) {
    case 1:
        return CONTAINER_SIZE_8;
    case 2:
        return CONTAINER_SIZE_16;
    case 3:
    case 4:
        return CONTAINER_SIZE_32;
    default:
        return 0;
    }
}

uint32_t SampleSizeOf(const Format &format)
{
    if (format.codec == Codec::ADPCM)
        return SAMPLE_SIZE_S24;
    switch (format.bytesPerSample) {
    case 1:
        return SAMPLE_SIZE_U8;
    case 2:
        return SAMPLE_SIZE_S16;
    case 3:
        return SAMPLE_SIZE_S24;
    case 4:
        return SAMPLE_SIZE_S32;
    default:
        return 0;
    }
}

void WriteVoiceConfiguration(const Voice &voice)
{
    PioSection section;
    if (!WaitForPio(18))
        return;
    WriteMethod(PIO_SET_CURRENT_VOICE, voice.index);
    WriteMethod(PIO_VOICE_UNKNOWN_350, 0);
    WriteMethod(PIO_VOICE_UNKNOWN_370, 0);
    WriteMethod(PIO_SET_VOICE_FORMAT, voice.formatWord);
    WriteMethod(PIO_SET_VOICE_MISCELLANEOUS, voice.miscellaneous);
    WriteMethod(PIO_SET_VOICE_ENVELOPE0, voice.envelope0);
    WriteMethod(PIO_SET_VOICE_AMPLITUDE_ENVELOPE, voice.amplitudeEnvelopeWord);
    WriteMethod(PIO_SET_VOICE_ENVELOPE1, voice.envelope1);
    WriteMethod(PIO_SET_VOICE_FILTER_ENVELOPE, voice.filterEnvelopeWord);
    WriteMethod(PIO_SET_VOICE_LFO_ENVELOPE, voice.lfoEnvelope);
    WriteMethod(PIO_SET_VOICE_FILTER_A, voice.filterA);
    WriteMethod(PIO_SET_VOICE_FILTER_B, voice.filterB);
    WriteMethod(PIO_SET_VOICE_BINS, voice.bins);
    WriteMethod(PIO_SET_VOICE_VOLUME_A, voice.volumeA);
    WriteMethod(PIO_SET_VOICE_VOLUME_B, voice.volumeB);
    WriteMethod(PIO_SET_VOICE_VOLUME_C, voice.volumeC);
    WriteMethod(PIO_SET_VOICE_PITCH, voice.pitchWord);
    WriteMethod(PIO_SET_VOICE_HRTF_TARGET, voice.hrtfTarget);
}

void WriteVoiceMethods(const Voice &voice, std::initializer_list<std::pair<uint32_t, uint32_t>> methods)
{
    PioSection section;
    if (!WaitForPio(static_cast<uint32_t>(methods.size()) + 3))
        return;
    WriteMethod(PIO_SET_CURRENT_VOICE, voice.index);
    WriteMethod(PIO_VOICE_LOCK, 1);
    for (const auto &[method, value] : methods)
        WriteMethod(method, value);
    WriteMethod(PIO_VOICE_LOCK, 0);
}

// --- Creating and destroying

Result CreateVoice(Voice &voice, const Format &format)
{
    if (!PlayableRate(static_cast<float>(format.sampleRate), 1.0f))
        return Result::INVALID_PARAMETER;
    int32_t index = AllocateVoice(IsThreeD(format.type));
    if (index < 0)
        return Result::OUT_OF_VOICES;
    memset(static_cast<void *>(&voice), 0, sizeof(voice));
    voice.formatWord = Field(FORMAT_HEADROOM, 7);
    voice.miscellaneous = MISCELLANEOUS_NOTIFY;
    voice.state = VoiceState::STOPPED;
    voice.index = static_cast<uint32_t>(index);
    WriteVoiceConfiguration(voice);
    Result result = SetFormat(voice, format);
    if (result != Result::SUCCESS) {
        FreeVoice(voice.index);
        return result;
    }
    // A cleared voice has HRTF target 0; turning HRTF off sets up the 2D mixbins.
    static_cast<void>(SetHrtfTarget(voice, NO_HRTF));
    static_cast<void>(SetMasterGain(voice, 1.0f));
    static_cast<void>(SetChannelGains(voice, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f));
    static_cast<void>(SetHrtfGains(voice, 1.0f, 1.0f));
    static_cast<void>(SetPitch(voice, 1.0f));
    return Result::SUCCESS;
}

void DestroyVoice(Voice &voice)
{
    static_cast<void>(StopVoice(voice));
    // Waits up to 100 ms for the voice processor to report it idle.
    for (int32_t remaining = 100000; GetVoiceState(voice) != VoiceState::STOPPED && remaining > 0; remaining -= 100)
        KeStallExecutionProcessor(100);
    for (const Buffer *&buffer : voice.queuedBuffers) {
        if (buffer == nullptr)
            continue;
        UnlockBuffer(*buffer);
        buffer = nullptr;
    }
    if (voice.bufferEntryCount > 0) {
        FreeBufferEntries(voice.firstBufferEntry, voice.bufferEntryCount);
        voice.bufferEntryCount = 0;
    }
    FreeVoice(voice.index);
}

// --- Playing

Result StartVoice(Voice &voice)
{
    if (voice.queuedBuffers[0] == nullptr && voice.queuedBuffers[1] == nullptr)
        return Result::INVALID_STATE;
    if (voice.state == VoiceState::PAUSED) {
        DispatchLevel dispatch;
        if (!WaitForPio(1))
            return Result::TIMED_OUT;
        voice.state = VoiceState::PLAYING;
        WriteMethod(PIO_VOICE_PAUSE, voice.index);
        return Result::SUCCESS;
    }
    if (GetVoiceState(voice) != VoiceState::STOPPED)
        return Result::SUCCESS;

    bool twoD = !IsThreeD(voice.format.type);
    uint32_t antecedent = Field(ANTECEDENT_HANDLE, NO_VOICE) | Field(ANTECEDENT_LIST, twoD ? ANTECEDENT_LIST_TOP_2D : ANTECEDENT_LIST_TOP_3D);
    DispatchLevel dispatch;
    if (!WaitForPio(7))
        return Result::TIMED_OUT;
    // A stream persists on the voice list while it waits for buffers.
    SetBits(voice.formatWord, FORMAT_PERSIST, voice.streaming ? 1 : 0);
    SetBits(voice.formatWord, FORMAT_LOOP, voice.looping ? 1 : 0);
    voice.state = VoiceState::PLAYING;
    startedVoices[voice.index] = &voice;
    notifiers[NotifierOf(voice.index, 0)].status = NOTIFICATION_IN_PROGRESS;
    notifiers[NotifierOf(voice.index, 1)].status = NOTIFICATION_IN_PROGRESS;
    WriteMethod(PIO_SET_CURRENT_VOICE, voice.index);
    WriteMethod(PIO_VOICE_LOCK, 1);
    WriteMethod(PIO_SET_VOICE_FORMAT, voice.formatWord);
    WriteMethod(PIO_SET_ANTECEDENT_VOICE, antecedent);
    WriteMethod(PIO_VOICE_ON, voice.index | voice.voiceOnFlags);
    WriteMethod(PIO_VOICE_PAUSE, voice.index);
    WriteMethod(PIO_VOICE_LOCK, 0);
    return Result::SUCCESS;
}

Result ReleaseVoice(Voice &voice)
{
    if (voice.state != VoiceState::PLAYING)
        return Result::SUCCESS;
    DispatchLevel dispatch;
    if (!WaitForPio(5))
        return Result::TIMED_OUT;
    voice.formatWord &= ~FORMAT_PERSIST;
    voice.state = VoiceState::STOPPING;
    WriteMethod(PIO_SET_CURRENT_VOICE, voice.index);
    WriteMethod(PIO_VOICE_LOCK, 1);
    WriteMethod(PIO_SET_VOICE_FORMAT, voice.formatWord);
    WriteMethod(PIO_VOICE_LOCK, 0);
    WriteMethod(PIO_VOICE_RELEASE, voice.index);
    return Result::SUCCESS;
}

Result StopVoice(Voice &voice)
{
    if (voice.state == VoiceState::STOPPED)
        return Result::SUCCESS;
    DispatchLevel dispatch;
    if (!WaitForPio(5))
        return Result::TIMED_OUT;
    voice.formatWord &= ~(FORMAT_PERSIST | FORMAT_LOOP);
    voice.state = VoiceState::STOPPING;
    WriteMethod(PIO_SET_CURRENT_VOICE, voice.index);
    WriteMethod(PIO_VOICE_LOCK, 1);
    WriteMethod(PIO_SET_VOICE_FORMAT, voice.formatWord);
    WriteMethod(PIO_VOICE_LOCK, 0);
    WriteMethod(PIO_VOICE_OFF, voice.index);
    return Result::SUCCESS;
}

Result PauseVoice(Voice &voice)
{
    if (voice.state == VoiceState::STOPPED)
        return Result::SUCCESS;
    DispatchLevel dispatch;
    if (!WaitForPio(1))
        return Result::TIMED_OUT;
    voice.state = VoiceState::PAUSED;
    WriteMethod(PIO_VOICE_PAUSE, voice.index | VOICE_PAUSE_PAUSED);
    return Result::SUCCESS;
}

VoiceState GetVoiceState(const Voice &voice)
{
    return voice.state;
}

Result StopVoiceAndWait(Voice &voice, uint32_t timeoutMicroseconds)
{
    // How often the voice's state is read while it stops.
    constexpr uint32_t POLL_MICROSECONDS = 50;
    Result stopped = StopVoice(voice);
    if (stopped != Result::SUCCESS)
        return stopped;
    for (uint32_t waited = 0; GetVoiceState(voice) != VoiceState::STOPPED; waited += POLL_MICROSECONDS) {
        if (waited >= timeoutMicroseconds)
            return Result::TIMED_OUT;
        KeStallExecutionProcessor(POLL_MICROSECONDS);
    }
    return Result::SUCCESS;
}

Result RestartVoice(Voice &voice)
{
    if (voice.streaming)
        return Result::UNSUPPORTED;
    Result stopped = StopVoiceAndWait(voice);
    if (stopped != Result::SUCCESS)
        return stopped;
    Result rewound = SetPlaybackOffset(voice, 0);
    if (rewound != Result::SUCCESS)
        return rewound;
    return StartVoice(voice);
}

// --- Configuration

Result SetFormat(Voice &voice, const Format &format)
{
    if (format.channels == 0 || !PlayableRate(static_cast<float>(format.sampleRate), voice.pitch > 0.0f ? voice.pitch : 1.0f))
        return Result::INVALID_PARAMETER;
    if (voice.state != VoiceState::STOPPED)
        return Result::INVALID_STATE;
    // A change between 2D and 3D moves the voice to a hardware voice of the other kind.
    bool wantThreeD = IsThreeD(format.type);
    if (wantThreeD != (voice.index < MAX_3D_VOICES)) {
        int32_t index = AllocateVoice(wantThreeD);
        if (index < 0)
            return Result::OUT_OF_VOICES;
        FreeVoice(voice.index);
        voice.index = static_cast<uint32_t>(index);
        WriteVoiceConfiguration(voice);
    }
    voice.format = format;
    SetBits(voice.formatWord, FORMAT_CONTAINER_SIZE, ContainerSizeOf(format));
    SetBits(voice.formatWord, FORMAT_SAMPLE_SIZE, SampleSizeOf(format));
    // Streams play stream segments (two lists, queued in turn); static voices one buffer, which can loop.
    SetBits(voice.formatWord, FORMAT_STREAM, voice.streaming ? 1 : 0);
    SetBits(voice.formatWord, FORMAT_STEREO, format.channels == 2 ? 1 : 0);
    SetBits(voice.formatWord, FORMAT_SAMPLES_PER_BLOCK, format.channels - 1u);
    voice.pitchWord = (voice.pitchWord & ~PITCH_PITCH) | PitchOf(static_cast<float>(format.sampleRate) * voice.pitch);
    WriteVoiceMethods(voice, {{PIO_SET_VOICE_FORMAT, voice.formatWord}, {PIO_SET_VOICE_PITCH, voice.pitchWord}});
    return Result::SUCCESS;
}

Result SetMasterGain(Voice &voice, float gain)
{
    if (voice.masterGain == gain)
        return Result::SUCCESS;
    voice.masterGain = gain;
    UpdateVolumes(voice);
    WriteVolumes(voice);
    return Result::SUCCESS;
}

Result SetChannelGains(Voice &voice, float frontLeft, float frontRight, float centre, float lfe, float rearLeft, float rearRight)
{
    const float gains[6] = {frontLeft, frontRight, centre, lfe, rearLeft, rearRight};
    if (memcmp(voice.channelGains, gains, sizeof(gains)) == 0)
        return Result::SUCCESS;
    memcpy(voice.channelGains, gains, sizeof(gains));
    UpdateVolumes(voice);
    WriteVolumes(voice);
    return Result::SUCCESS;
}

Result SetHrtfGains(Voice &voice, float frontGain, float rearGain)
{
    if (voice.hrtfFrontGain == frontGain && voice.hrtfRearGain == rearGain)
        return Result::SUCCESS;
    voice.hrtfFrontGain = frontGain;
    voice.hrtfRearGain = rearGain;
    UpdateVolumes(voice);
    WriteVolumes(voice);
    return Result::SUCCESS;
}

Result SetLooping(Voice &voice, bool looping)
{
    if (voice.streaming && looping)
        return Result::UNSUPPORTED;
    voice.looping = looping;
    SetBits(voice.formatWord, FORMAT_LOOP, looping ? 1 : 0);
    WriteVoiceMethods(voice, {{PIO_SET_VOICE_FORMAT, voice.formatWord}});
    return Result::SUCCESS;
}

// The pitch method is written without changing the voice's copy of the pitch word, as the voice processor keeps the
// voice list link in the same word.
bool PlayableRate(float sampleRate, float pitch)
{
    float rate = sampleRate * pitch;
    return rate >= MIN_PLAYBACK_RATE && rate <= MAX_PLAYBACK_RATE;
}

Result SetPitch(Voice &voice, float pitch)
{
    if (!PlayableRate(static_cast<float>(voice.format.sampleRate), pitch))
        return Result::INVALID_PARAMETER;
    voice.pitch = pitch;
    WriteVoiceMethods(voice, {{PIO_SET_VOICE_PITCH, PitchOf(static_cast<float>(voice.format.sampleRate) * pitch)}});
    return Result::SUCCESS;
}

Result SetAmplitudeEnvelope(Voice &voice, const Envelope *envelope)
{
    if (GetVoiceState(voice) != VoiceState::STOPPED)
        return Result::INVALID_STATE;
    if (envelope == nullptr) {
        voice.voiceOnFlags &= ~VOICE_ON_AMPLITUDE_ENVELOPE;
        voice.amplitudeEnvelopeEnabled = false;
        return Result::SUCCESS;
    }
    voice.amplitudeEnvelope = *envelope;
    SetBits(voice.envelope0, ENVELOPE_ATTACK, envelope->attack);
    SetBits(voice.envelope0, ENVELOPE_DELAY, envelope->delay);
    SetBits(voice.amplitudeEnvelopeWord, ENVELOPE_DECAY, envelope->decay);
    SetBits(voice.amplitudeEnvelopeWord, ENVELOPE_HOLD, envelope->hold);
    SetBits(voice.amplitudeEnvelopeWord, ENVELOPE_SUSTAIN, envelope->sustainLevel);
    SetBits(voice.lfoEnvelope, ENVELOPE_RELEASE, envelope->release);
    voice.voiceOnFlags |= Field(VOICE_ON_AMPLITUDE_ENVELOPE, ENVELOPE_PHASE_DELAY);
    voice.amplitudeEnvelopeEnabled = true;
    WriteVoiceMethods(voice, {{PIO_SET_VOICE_ENVELOPE0, voice.envelope0},
                              {PIO_SET_VOICE_AMPLITUDE_ENVELOPE, voice.amplitudeEnvelopeWord},
                              {PIO_SET_VOICE_LFO_ENVELOPE, voice.lfoEnvelope}});
    return Result::SUCCESS;
}

Result SetFilterEnvelope(Voice &voice, const Envelope *envelope)
{
    if (GetVoiceState(voice) != VoiceState::STOPPED)
        return Result::INVALID_STATE;
    if (envelope == nullptr) {
        voice.voiceOnFlags &= ~VOICE_ON_FILTER_ENVELOPE;
        voice.filterEnvelopeEnabled = false;
        return Result::SUCCESS;
    }
    voice.filterEnvelope = *envelope;
    SetBits(voice.envelope1, ENVELOPE_ATTACK, envelope->attack);
    SetBits(voice.envelope1, ENVELOPE_DELAY, envelope->delay);
    SetBits(voice.filterEnvelopeWord, ENVELOPE_DECAY, envelope->decay);
    SetBits(voice.filterEnvelopeWord, ENVELOPE_HOLD, envelope->hold);
    SetBits(voice.filterEnvelopeWord, ENVELOPE_SUSTAIN, envelope->sustainLevel);
    SetBits(voice.miscellaneous, ENVELOPE_RELEASE, envelope->release);
    voice.voiceOnFlags |= Field(VOICE_ON_FILTER_ENVELOPE, ENVELOPE_PHASE_DELAY);
    voice.filterEnvelopeEnabled = true;
    WriteVoiceMethods(voice, {{PIO_SET_VOICE_ENVELOPE1, voice.envelope1},
                              {PIO_SET_VOICE_FILTER_ENVELOPE, voice.filterEnvelopeWord},
                              {PIO_SET_VOICE_MISCELLANEOUS, voice.miscellaneous}});
    return Result::SUCCESS;
}

Result SetFilter(Voice &voice, FilterMode mode, uint8_t q, int16_t coefficient0, int16_t coefficient1, int16_t coefficient2, int16_t coefficient3)
{
    if (voice.state != VoiceState::STOPPED)
        return Result::INVALID_STATE;
    voice.filterA = Field(FILTER_LOW, static_cast<uint16_t>(coefficient0)) | Field(FILTER_HIGH, static_cast<uint16_t>(coefficient1));
    voice.filterB = Field(FILTER_LOW, static_cast<uint16_t>(coefficient2)) | Field(FILTER_HIGH, static_cast<uint16_t>(coefficient3));
    SetBits(voice.miscellaneous, MISCELLANEOUS_FILTER_MODE, static_cast<uint32_t>(mode));
    SetBits(voice.miscellaneous, MISCELLANEOUS_FILTER_Q, q);
    WriteVoiceMethods(voice,
                      {{PIO_SET_VOICE_FILTER_A, voice.filterA}, {PIO_SET_VOICE_FILTER_B, voice.filterB}, {PIO_SET_VOICE_MISCELLANEOUS, voice.miscellaneous}});
    return Result::SUCCESS;
}

uint32_t GetPlaybackOffset(const Voice &voice)
{
    return hardwareVoices[voice.index].currentOffset & OFFSET_CURRENT;
}

Result SetPlaybackOffset(Voice &voice, uint32_t byteOffset)
{
    if (voice.streaming)
        return Result::UNSUPPORTED;
    // The voice processor's offsets count samples (an ADPCM offset goes to the start of the block it falls in).
    uint32_t sampleOffset = BytesToSamples(voice.format, byteOffset);
    // A voice just started is not set up in memory until the voice processor has taken it.
    if (GetVoiceState(voice) != VoiceState::STOPPED) {
        // The voice processor takes a new voice within a frame (667 microseconds) while it runs.
        constexpr uint32_t NEW_VOICE_TIMEOUT = 100'000;
        auto taken = [&] {
            return (hardwareVoices[voice.index].state & STATE_NEW_VOICE) == 0;
        };
        if (!WaitFor(taken, NEW_VOICE_TIMEOUT, 10))
            return Result::TIMED_OUT;
    }
    if (sampleOffset > (hardwareVoices[voice.index].next & NEXT_END_OFFSET))
        return Result::INVALID_PARAMETER;
    WriteVoiceMethods(voice, {{PIO_SET_VOICE_BUFFER_CURRENT_OFFSET, sampleOffset}});
    return Result::SUCCESS;
}

// Works out the voice's mixbins (the bins word and the format word's bins of volumes 6 and 7) from its HRTF target and
// sends (the header comment has the layout). A send that is off keeps the mixbins it had: its volumes are muted.
void UpdateBins(Voice &voice)
{
    uint32_t submixBin = voice.sendSubmix != 0 ? SendMixbin(voice.sendSubmix) : 6;
    if (voice.hrtfTarget != NO_HRTF) {
        uint32_t reverbBin = SendMixbin(0);
        voice.bins = Field(BINS_VOLUME0, 6) | Field(BINS_VOLUME1, 7) | Field(BINS_VOLUME2, 8) | Field(BINS_VOLUME3, 9) | Field(BINS_VOLUME4, reverbBin)
                     | Field(BINS_VOLUME5, reverbBin + 1);
    } else {
        voice.bins = Field(BINS_VOLUME0, 0) | Field(BINS_VOLUME1, 1) | Field(BINS_VOLUME2, 2) | Field(BINS_VOLUME3, 3) | Field(BINS_VOLUME4, 4)
                     | Field(BINS_VOLUME5, 5);
        if (voice.sendSubmix == 0 && voice.reverbSendGain > 0.0f)
            submixBin = SendMixbin(0);
    }
    SetBits(voice.formatWord, FORMAT_BIN_VOLUME6, submixBin);
    SetBits(voice.formatWord, FORMAT_BIN_VOLUME7, submixBin + 1);
}

// Writes the voice's routing: its HRTF target, mixbins and volumes.
void WriteRouting(const Voice &voice)
{
    WriteVoiceMethods(voice, {{PIO_SET_VOICE_HRTF_TARGET, voice.hrtfTarget},
                              {PIO_SET_VOICE_BINS, voice.bins},
                              {PIO_SET_VOICE_FORMAT, voice.formatWord},
                              {PIO_SET_VOICE_VOLUME_A, voice.volumeA},
                              {PIO_SET_VOICE_VOLUME_B, voice.volumeB},
                              {PIO_SET_VOICE_VOLUME_C, voice.volumeC}});
}

// --- HRTF

// The 3D voices' volumes 0-3 always go to the HRTF submixes (mixbins 6-9, set at start-up), whatever their bins say;
// turning HRTF on or off changes the voice's mixbin layout (the header comment).
Result SetHrtfTarget(Voice &voice, uint16_t index)
{
    if (index >= HRTF_ENTRIES && index != NO_HRTF)
        return Result::INVALID_PARAMETER;
    bool layoutChanges = (voice.hrtfTarget == NO_HRTF) != (index == NO_HRTF);
    voice.hrtfTarget = index;
    if (!layoutChanges) {
        WriteVoiceMethods(voice, {{PIO_SET_VOICE_HRTF_TARGET, voice.hrtfTarget}});
        return Result::SUCCESS;
    }
    UpdateBins(voice);
    UpdateVolumes(voice);
    WriteRouting(voice);
    return Result::SUCCESS;
}

// --- Effect sends

Result SetVoiceSend(Voice &voice, Send send, float gain)
{
    uint32_t target = static_cast<uint32_t>(send);
    if (target > static_cast<uint32_t>(Send::SUBMIX_4) || gain < 0.0f || gain > 2.0f)
        return Result::INVALID_PARAMETER;
    bool threeD = voice.hrtfTarget != NO_HRTF;
    if (send == Send::REVERB) {
        voice.reverbSendGain = gain;
        // A 2D voice has one send.
        if (!threeD && gain > 0.0f)
            voice.sendSubmix = 0;
    } else {
        Result fed = FeedSubmix(target - 1);
        if (fed != Result::SUCCESS)
            return fed;
        voice.sendSubmix = gain > 0.0f ? target : 0;
        voice.submixSendGain = gain;
        if (!threeD && gain > 0.0f)
            voice.reverbSendGain = 0.0f;
    }
    UpdateBins(voice);
    UpdateVolumes(voice);
    WriteRouting(voice);
    return Result::SUCCESS;
}

}  // namespace xodk::audio::apu
