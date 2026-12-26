// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/audio/voice_pool.hpp>: sound effects on a pool of APU voices. Each function calls its C++ twin.

#pragma once

#include <stdint.h>
#include <xodk/audio/apu.h>

#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xodk_audio_voice_pool xodk_audio_voice_pool;

typedef enum xodk_audio_when_pool_full {
    XODK_AUDIO_POOL_FULL_FAIL,
    XODK_AUDIO_POOL_FULL_STOP_OLDEST,
} xodk_audio_when_pool_full;

// A sound: its samples and their format (type XODK_AUDIO_STATIC_2D). It stays alive and unchanged while a voice plays it.
typedef struct xodk_audio_sound {
    xodk_audio_buffer buffer;
    xodk_audio_format format;
} xodk_audio_sound;

typedef struct xodk_audio_play_parameters {
    float gain;
    float pitch;
    float pan;
    float reverb_send;
    bool looping;
} xodk_audio_play_parameters;

#define XODK_AUDIO_MAX_POOL_VOICES 192
#define XODK_AUDIO_NO_POOL_VOICE 0xFFFFFFFFu
#define XODK_AUDIO_POOL_SPARE_VOICES 4

// A sound the pool started: its voice and which play on that voice it was (apu::PoolSound).
typedef struct xodk_audio_pool_sound {
    uint32_t voice;
    uint32_t play;
} xodk_audio_pool_sound;

// Gain 1, pitch 1, pan 0, no reverb, played once.
xodk_audio_play_parameters xodk_audio_default_play_parameters(void);
// Null on failure, with the reason in *result when result is not null.
xodk_audio_voice_pool *xodk_audio_create_voice_pool(uint32_t voice_count, xodk_audio_when_pool_full when_full, xodk_audio_result *result);
void xodk_audio_destroy_voice_pool(xodk_audio_voice_pool *pool);
// parameters null plays with the defaults; voice_number may be null.
xodk_audio_result xodk_audio_play_sound(xodk_audio_voice_pool *pool, const xodk_audio_sound *sound, const xodk_audio_play_parameters *parameters,
                                        uint32_t *voice_number);
xodk_audio_voice *xodk_audio_get_pool_voice(xodk_audio_voice_pool *pool, uint32_t voice_number);
uint32_t xodk_audio_get_pool_voice_count(const xodk_audio_voice_pool *pool);
uint32_t xodk_audio_count_busy_pool_voices(const xodk_audio_voice_pool *pool);
void xodk_audio_stop_pool_voices(xodk_audio_voice_pool *pool);
// The sound last started on voice_number; the voice still playing it (null once the pool gave the voice to another
// sound); its gain and pan set while it plays.
xodk_audio_pool_sound xodk_audio_get_pool_sound(const xodk_audio_voice_pool *pool, uint32_t voice_number);
xodk_audio_voice *xodk_audio_get_pool_sound_voice(xodk_audio_voice_pool *pool, xodk_audio_pool_sound sound);
xodk_audio_result xodk_audio_set_pool_sound_gain_and_pan(xodk_audio_voice_pool *pool, xodk_audio_pool_sound sound, float gain, float pan);

#ifdef __cplusplus
}
#endif
