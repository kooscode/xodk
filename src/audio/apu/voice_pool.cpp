// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Voice pools (voice_pool.hpp): 2D voices made once, each sound played on a stopped one, its buffer mapped again only
// when the voice played another sound last. A full STOP_OLDEST pool stops the sound started longest ago without waiting
// and plays on a spare voice.

#include <xodk/audio/voice_pool.hpp>

#include "audio/apu/driver.h"

#include <memory>
#include <new>
#include <xodk/audio/effects.hpp>

namespace xodk::audio::apu {

static_assert(MAX_POOL_VOICES == MAX_VOICES - MAX_3D_VOICES);

// A voice of a pool, the sound it played last (its buffer and samples) and when it started (the pool's play count then).
struct PoolVoice {
    Voice voice;
    const Buffer *buffer = nullptr;
    const void *samples = nullptr;
    uint32_t bytes = 0;
    uint64_t startedAt = 0;
    // Stopped by the pool for a newer sound, and not seen stopped yet: it no longer counts as playing.
    bool released = false;
};

struct VoicePool {
    std::unique_ptr<PoolVoice[]> voices;
    // The voices made (spares included), and the most that play at once.
    uint32_t count = 0;
    uint32_t limit = 0;
    WhenPoolFull whenFull = WhenPoolFull::FAIL;
    // The sounds played so far: each voice's startedAt says which it played last.
    uint64_t plays = 0;
};

namespace {

VoicePool *Fail(Result reason, Result *result)
{
    if (result != nullptr)
        *result = reason;
    return nullptr;
}

bool SameFormat(const Format &first, const Format &second)
{
    return first.sampleRate == second.sampleRate && first.channels == second.channels && first.bytesPerSample == second.bytesPerSample
           && first.codec == second.codec && first.type == second.type;
}

bool ValidSound(const Sound &sound, const PlayParameters &parameters)
{
    if (sound.format.type != VoiceType::STATIC_2D || sound.buffer.data == nullptr || sound.buffer.bytes == 0)
        return false;
    if (!PlayableRate(static_cast<float>(sound.format.sampleRate), parameters.pitch) || !(parameters.gain >= 0.0f && parameters.gain <= 2.0f))
        return false;
    return parameters.reverbSend >= 0.0f && parameters.reverbSend <= 2.0f && parameters.pan >= -1.0f && parameters.pan <= 1.0f;
}

// The pool's voices now: the first stopped one, the oldest playing one (not released), the earliest released one still
// stopping, and how many play.
struct PoolCensus {
    int32_t stopped = -1;
    int32_t oldest = -1;
    int32_t stopping = -1;
    uint32_t playing = 0;
};

PoolCensus TakeCensus(VoicePool &pool)
{
    PoolCensus census;
    for (uint32_t number = 0; number < pool.count; number++) {
        PoolVoice &entry = pool.voices[number];
        auto index = static_cast<int32_t>(number);
        if (GetVoiceState(entry.voice) == VoiceState::STOPPED) {
            entry.released = false;
            if (census.stopped < 0)
                census.stopped = index;
            continue;
        }
        if (entry.released) {
            if (census.stopping < 0 || entry.startedAt < pool.voices[census.stopping].startedAt)
                census.stopping = index;
            continue;
        }
        census.playing++;
        if (census.oldest < 0 || entry.startedAt < pool.voices[census.oldest].startedAt)
            census.oldest = index;
    }
    return census;
}

// The voice to play on, stopped (-1 with OUT_OF_VOICES or the result of a stop that failed in *result): a stopped one while
// fewer than the pool's limit play; on a full STOP_OLDEST pool, the oldest sound stopped without waiting and a stopped
// spare taken, or, with every spare still stopping, the earliest of them waited for.
int32_t ChooseVoice(VoicePool &pool, Result *result)
{
    *result = Result::SUCCESS;
    PoolCensus census = TakeCensus(pool);
    if (census.playing < pool.limit && census.stopped >= 0)
        return census.stopped;
    if (pool.whenFull != WhenPoolFull::STOP_OLDEST) {
        *result = Result::OUT_OF_VOICES;
        return -1;
    }
    if (census.playing >= pool.limit && census.oldest >= 0) {
        PoolVoice &oldest = pool.voices[census.oldest];
        if (census.stopped >= 0) {
            static_cast<void>(StopVoice(oldest.voice));
            oldest.released = true;
            return census.stopped;
        }
        census.stopping = census.stopping >= 0 ? census.stopping : census.oldest;
    }
    if (census.stopped >= 0)
        return census.stopped;
    if (census.stopping < 0) {
        *result = Result::OUT_OF_VOICES;
        return -1;
    }
    PoolVoice &waited = pool.voices[census.stopping];
    *result = StopVoiceAndWait(waited.voice);
    if (*result != Result::SUCCESS)
        return -1;
    waited.released = false;
    return census.stopping;
}

// Gives a stopped voice the sound: its format, and its buffer mapped again unless the voice played it last.
Result LoadSound(PoolVoice &entry, const Sound &sound)
{
    Voice &voice = entry.voice;
    if (!SameFormat(voice.format, sound.format)) {
        Result formatted = SetFormat(voice, sound.format);
        if (formatted != Result::SUCCESS)
            return formatted;
    }
    bool loaded = entry.buffer == &sound.buffer && entry.samples == sound.buffer.data && entry.bytes == sound.buffer.bytes
                  && voice.queuedBuffers[0] == &sound.buffer && !voice.streaming;
    if (loaded)
        return SetPlaybackOffset(voice, 0);
    entry.buffer = nullptr;
    Result submitted = SubmitBuffer(voice, sound.buffer);
    if (submitted != Result::SUCCESS)
        return submitted;
    entry.buffer = &sound.buffer;
    entry.samples = sound.buffer.data;
    entry.bytes = sound.buffer.bytes;
    return Result::SUCCESS;
}

// The voice's gains, pitch, send and looping as parameters say.
Result ApplyParameters(Voice &voice, const PlayParameters &parameters)
{
    float left = parameters.pan > 0.0f ? 1.0f - parameters.pan : 1.0f;
    float right = parameters.pan < 0.0f ? 1.0f + parameters.pan : 1.0f;
    Result result = SetLooping(voice, parameters.looping);
    if (result == Result::SUCCESS)
        result = SetMasterGain(voice, parameters.gain);
    if (result == Result::SUCCESS)
        result = SetChannelGains(voice, left, right, 0.0f, 0.0f, 0.0f, 0.0f);
    if (result == Result::SUCCESS)
        result = SetPitch(voice, parameters.pitch);
    if (result != Result::SUCCESS)
        return result;
    // Only a change of the send rewrites the voice's routing.
    if (voice.reverbSendGain != parameters.reverbSend || (parameters.reverbSend > 0.0f && voice.sendSubmix != 0))
        return SetVoiceSend(voice, Send::REVERB, parameters.reverbSend);
    return Result::SUCCESS;
}

}  // namespace

VoicePool *CreateVoicePool(uint32_t voiceCount, WhenPoolFull whenFull, Result *result)
{
    if (voiceCount == 0 || voiceCount > MAX_POOL_VOICES)
        return Fail(Result::INVALID_PARAMETER, result);
    auto *pool = new (std::nothrow) VoicePool;
    if (pool == nullptr)
        return Fail(Result::OUT_OF_MEMORY, result);
    pool->voices.reset(new (std::nothrow) PoolVoice[voiceCount + (whenFull == WhenPoolFull::STOP_OLDEST ? POOL_SPARE_VOICES : 0)]);
    if (pool->voices == nullptr) {
        delete pool;
        return Fail(Result::OUT_OF_MEMORY, result);
    }
    pool->whenFull = whenFull;
    pool->limit = voiceCount;
    const Format format{48000, 1, 2, Codec::PCM, VoiceType::STATIC_2D};
    for (uint32_t number = 0; number < voiceCount; number++) {
        Result created = CreateVoice(pool->voices[number].voice, format);
        if (created != Result::SUCCESS) {
            DestroyVoicePool(pool);
            return Fail(created, result);
        }
        pool->count++;
    }
    // The spares, as many as the APU has free 2D voices for.
    if (whenFull == WhenPoolFull::STOP_OLDEST) {
        for (uint32_t spare = 0; spare < POOL_SPARE_VOICES && pool->count < MAX_POOL_VOICES; spare++) {
            if (CreateVoice(pool->voices[pool->count].voice, format) != Result::SUCCESS)
                break;
            pool->count++;
        }
    }
    if (result != nullptr)
        *result = Result::SUCCESS;
    return pool;
}

void DestroyVoicePool(VoicePool *pool)
{
    if (pool == nullptr)
        return;
    for (uint32_t number = 0; number < pool->count; number++)
        DestroyVoice(pool->voices[number].voice);
    delete pool;
}

Result PlaySound(VoicePool *pool, const Sound &sound, const PlayParameters &parameters, uint32_t *voiceNumber)
{
    if (voiceNumber != nullptr)
        *voiceNumber = NO_POOL_VOICE;
    if (pool == nullptr || !ValidSound(sound, parameters))
        return Result::INVALID_PARAMETER;
    Result chosenResult = Result::SUCCESS;
    int32_t chosen = ChooseVoice(*pool, &chosenResult);
    if (chosen < 0)
        return chosenResult;
    PoolVoice &entry = pool->voices[chosen];
    Result result = LoadSound(entry, sound);
    if (result == Result::SUCCESS)
        result = ApplyParameters(entry.voice, parameters);
    if (result == Result::SUCCESS)
        result = StartVoice(entry.voice);
    if (result != Result::SUCCESS)
        return result;
    entry.startedAt = ++pool->plays;
    if (voiceNumber != nullptr)
        *voiceNumber = static_cast<uint32_t>(chosen);
    return Result::SUCCESS;
}

Voice *GetPoolVoice(VoicePool *pool, uint32_t voiceNumber)
{
    if (pool == nullptr || voiceNumber >= pool->count)
        return nullptr;
    return &pool->voices[voiceNumber].voice;
}

uint32_t GetPoolVoiceCount(const VoicePool *pool)
{
    return pool != nullptr ? pool->count : 0;
}

uint32_t CountBusyPoolVoices(const VoicePool *pool)
{
    if (pool == nullptr)
        return 0;
    uint32_t busy = 0;
    for (uint32_t number = 0; number < pool->count; number++) {
        if (GetVoiceState(pool->voices[number].voice) != VoiceState::STOPPED)
            busy++;
    }
    return busy;
}

PoolSound GetPoolSound(const VoicePool *pool, uint32_t voiceNumber)
{
    if (pool == nullptr || voiceNumber >= pool->count || pool->voices[voiceNumber].startedAt == 0)
        return PoolSound{};
    return PoolSound{voiceNumber, static_cast<uint32_t>(pool->voices[voiceNumber].startedAt)};
}

Voice *GetPoolSoundVoice(VoicePool *pool, const PoolSound &sound)
{
    if (pool == nullptr || sound.voice >= pool->count)
        return nullptr;
    PoolVoice &entry = pool->voices[sound.voice];
    if (static_cast<uint32_t>(entry.startedAt) != sound.play || entry.released)
        return nullptr;
    return &entry.voice;
}

Result SetPoolSoundGainAndPan(VoicePool *pool, const PoolSound &sound, float gain, float pan)
{
    if (!(gain >= 0.0f && gain <= 2.0f) || !(pan >= -1.0f && pan <= 1.0f))
        return Result::INVALID_PARAMETER;
    Voice *voice = GetPoolSoundVoice(pool, sound);
    if (voice == nullptr)
        return Result::INVALID_STATE;
    // The same pan law as PlaySound's.
    float left = pan > 0.0f ? 1.0f - pan : 1.0f;
    float right = pan < 0.0f ? 1.0f + pan : 1.0f;
    return SetChannelGains(*voice, gain * left, gain * right, 0.0f, 0.0f, 0.0f, 0.0f);
}

void StopPoolVoices(VoicePool *pool)
{
    if (pool == nullptr)
        return;
    for (uint32_t number = 0; number < pool->count; number++)
        static_cast<void>(StopVoice(pool->voices[number].voice));
}

}  // namespace xodk::audio::apu
