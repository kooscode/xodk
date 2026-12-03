// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/audio/effects.hpp>: the GP DSP's reverb, effect chains, voice sends, speaker mode and load. Each
// function calls its C++ twin; the structures have the C++ ones' layouts.

#pragma once

#include <stdint.h>
#include <xodk/audio/apu.h>

#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xodk_audio_i3dl2_reverb {
    int32_t room;
    int32_t room_hf;
    float room_rolloff_factor;
    float decay_time;
    float decay_hf_ratio;
    int32_t reflections;
    float reflections_delay;
    int32_t reverb;
    float reverb_delay;
    float diffusion;
    float density;
    float hf_reference;
} xodk_audio_i3dl2_reverb;

typedef enum xodk_audio_reverb_preset {
    XODK_AUDIO_REVERB_DEFAULT,
    XODK_AUDIO_REVERB_GENERIC,
    XODK_AUDIO_REVERB_PADDED_CELL,
    XODK_AUDIO_REVERB_ROOM,
    XODK_AUDIO_REVERB_BATHROOM,
    XODK_AUDIO_REVERB_LIVING_ROOM,
    XODK_AUDIO_REVERB_STONE_ROOM,
    XODK_AUDIO_REVERB_AUDITORIUM,
    XODK_AUDIO_REVERB_CONCERT_HALL,
    XODK_AUDIO_REVERB_CAVE,
    XODK_AUDIO_REVERB_ARENA,
    XODK_AUDIO_REVERB_HANGAR,
    XODK_AUDIO_REVERB_CARPETED_HALLWAY,
    XODK_AUDIO_REVERB_HALLWAY,
    XODK_AUDIO_REVERB_STONE_CORRIDOR,
    XODK_AUDIO_REVERB_ALLEY,
    XODK_AUDIO_REVERB_FOREST,
    XODK_AUDIO_REVERB_CITY,
    XODK_AUDIO_REVERB_MOUNTAINS,
    XODK_AUDIO_REVERB_QUARRY,
    XODK_AUDIO_REVERB_PLAIN,
    XODK_AUDIO_REVERB_PARKING_LOT,
    XODK_AUDIO_REVERB_SEWER_PIPE,
    XODK_AUDIO_REVERB_UNDERWATER,
    XODK_AUDIO_REVERB_SMALL_ROOM,
    XODK_AUDIO_REVERB_MEDIUM_ROOM,
    XODK_AUDIO_REVERB_LARGE_ROOM,
    XODK_AUDIO_REVERB_MEDIUM_HALL,
    XODK_AUDIO_REVERB_LARGE_HALL,
    XODK_AUDIO_REVERB_PLATE,
} xodk_audio_reverb_preset;

#define XODK_AUDIO_REVERB_PRESET_COUNT 30

typedef enum xodk_audio_effect_type {
    XODK_AUDIO_EFFECT_CHORUS,
    XODK_AUDIO_EFFECT_COMPRESSOR,
    XODK_AUDIO_EFFECT_DISTORTION,
    XODK_AUDIO_EFFECT_ECHO,
    XODK_AUDIO_EFFECT_FLANGER,
    XODK_AUDIO_EFFECT_GARGLE,
    XODK_AUDIO_EFFECT_PARAMETRIC_EQUALIZER,
} xodk_audio_effect_type;

#define XODK_AUDIO_EFFECT_TYPE_COUNT 7

typedef enum xodk_audio_waveform {
    XODK_AUDIO_WAVEFORM_TRIANGLE,
    XODK_AUDIO_WAVEFORM_SINE,
    XODK_AUDIO_WAVEFORM_SQUARE,
} xodk_audio_waveform;

typedef struct xodk_audio_chorus_parameters {
    float wet_dry_mix;
    float depth;
    float feedback;
    float frequency;
    xodk_audio_waveform waveform;
    float delay;
    int32_t phase;
} xodk_audio_chorus_parameters;

typedef xodk_audio_chorus_parameters xodk_audio_flanger_parameters;

typedef struct xodk_audio_echo_parameters {
    float wet_dry_mix;
    float feedback;
    float left_delay;
    float right_delay;
    bool pan_delay;
} xodk_audio_echo_parameters;

typedef struct xodk_audio_compressor_parameters {
    float gain;
    float attack;
    float release;
    float threshold;
    float ratio;
} xodk_audio_compressor_parameters;

typedef struct xodk_audio_distortion_parameters {
    float gain;
    float edge;
    float post_eq_center_frequency;
    float post_eq_bandwidth;
    float pre_lowpass_cutoff;
} xodk_audio_distortion_parameters;

typedef struct xodk_audio_parametric_equalizer_parameters {
    float center;
    float bandwidth;
    float gain;
} xodk_audio_parametric_equalizer_parameters;

typedef struct xodk_audio_gargle_parameters {
    float rate;
    xodk_audio_waveform wave_shape;
} xodk_audio_gargle_parameters;

typedef struct xodk_audio_effect_parameters {
    xodk_audio_effect_type type;
    union {
        xodk_audio_chorus_parameters chorus;
        xodk_audio_compressor_parameters compressor;
        xodk_audio_distortion_parameters distortion;
        xodk_audio_echo_parameters echo;
        xodk_audio_flanger_parameters flanger;
        xodk_audio_gargle_parameters gargle;
        xodk_audio_parametric_equalizer_parameters equalizer;
    };
} xodk_audio_effect_parameters;

typedef enum xodk_audio_effect_chain {
    XODK_AUDIO_CHAIN_SUBMIX_1,
    XODK_AUDIO_CHAIN_SUBMIX_2,
    XODK_AUDIO_CHAIN_SUBMIX_3,
    XODK_AUDIO_CHAIN_SUBMIX_4,
    XODK_AUDIO_CHAIN_REVERB,
    XODK_AUDIO_CHAIN_MASTER,
} xodk_audio_effect_chain;

#define XODK_AUDIO_EFFECT_CHAIN_COUNT 6
#define XODK_AUDIO_MAX_EFFECTS_PER_CHAIN 4

typedef struct xodk_audio_effect {
    xodk_audio_effect_chain chain;
    uint32_t identifier;
} xodk_audio_effect;

typedef enum xodk_audio_send {
    XODK_AUDIO_SEND_REVERB,
    XODK_AUDIO_SEND_SUBMIX_1,
    XODK_AUDIO_SEND_SUBMIX_2,
    XODK_AUDIO_SEND_SUBMIX_3,
    XODK_AUDIO_SEND_SUBMIX_4,
} xodk_audio_send;

typedef enum xodk_audio_speaker_mode {
    XODK_AUDIO_SPEAKERS_STEREO,
    XODK_AUDIO_SPEAKERS_MONO,
    XODK_AUDIO_SPEAKERS_SURROUND,
} xodk_audio_speaker_mode;

typedef struct xodk_audio_effect_statistics {
    bool running;
    uint32_t frames_processed;
    uint32_t frames_skipped;
    uint32_t estimated_cycles;
    uint32_t cycle_budget;
    uint32_t idle_cycles;
    uint32_t delay_line_frames_late;
} xodk_audio_effect_statistics;

xodk_audio_i3dl2_reverb xodk_audio_get_reverb_preset(xodk_audio_reverb_preset preset);
const char *xodk_audio_describe_reverb_preset(xodk_audio_reverb_preset preset);
xodk_audio_result xodk_audio_set_reverb(const xodk_audio_i3dl2_reverb *reverb);
xodk_audio_result xodk_audio_set_reverb_preset(xodk_audio_reverb_preset preset);
xodk_audio_result xodk_audio_disable_reverb(void);

const char *xodk_audio_describe_effect_type(xodk_audio_effect_type type);
xodk_audio_effect_parameters xodk_audio_default_effect_parameters(xodk_audio_effect_type type);
xodk_audio_result xodk_audio_add_effect(xodk_audio_effect_chain chain, const xodk_audio_effect_parameters *parameters, xodk_audio_effect *effect);
xodk_audio_result xodk_audio_set_effect_parameters(const xodk_audio_effect *effect, const xodk_audio_effect_parameters *parameters);
xodk_audio_result xodk_audio_remove_effect(xodk_audio_effect *effect);
xodk_audio_result xodk_audio_set_effect_chain_output(xodk_audio_effect_chain chain, float output_gain, float reverb_send);

xodk_audio_result xodk_audio_set_voice_send(xodk_audio_voice *voice, xodk_audio_send send, float gain);

const char *xodk_audio_describe_speaker_mode(xodk_audio_speaker_mode mode);
xodk_audio_speaker_mode xodk_audio_get_console_speaker_mode(void);
xodk_audio_speaker_mode xodk_audio_get_speaker_mode(void);
xodk_audio_result xodk_audio_set_speaker_mode(xodk_audio_speaker_mode mode);
// The whole mix's gain in decibels (xodk::audio::apu::SetOutputGain); 6 dB by default.
float xodk_audio_get_output_gain(void);
xodk_audio_result xodk_audio_set_output_gain(float decibels);

xodk_audio_result xodk_audio_get_effect_statistics(xodk_audio_effect_statistics *statistics);

xodk_audio_result xodk_audio_run_effect_test_frames(const int32_t *input, uint32_t mixbins, uint32_t frames, int32_t *output);

typedef enum xodk_audio_effect_transfer {
    XODK_AUDIO_TRANSFER_X_TO_SCRATCH_LINEAR,
    XODK_AUDIO_TRANSFER_X_TO_SCRATCH_CIRCULAR,
    XODK_AUDIO_TRANSFER_SCRATCH_TO_X_LINEAR,
    XODK_AUDIO_TRANSFER_SCRATCH_TO_X_CIRCULAR,
    XODK_AUDIO_TRANSFER_X_TO_SCRATCH_CIRCULAR_WRAP,
    XODK_AUDIO_TRANSFER_SCRATCH_TO_MIXBUF,
} xodk_audio_effect_transfer;

#define XODK_AUDIO_EFFECT_TRANSFER_COUNT 6

typedef struct xodk_audio_effect_transfer_result {
    bool ended;
    uint32_t total;
    uint32_t matched;
    uint32_t first_index;
    uint32_t first_expected;
    uint32_t first_found;
} xodk_audio_effect_transfer_result;

typedef struct xodk_audio_effect_transfer_check {
    xodk_audio_effect_transfer_result results[XODK_AUDIO_EFFECT_TRANSFER_COUNT];
} xodk_audio_effect_transfer_check;

const char *xodk_audio_describe_effect_transfer(xodk_audio_effect_transfer transfer);
xodk_audio_result xodk_audio_check_effect_transfers(xodk_audio_effect_transfer_check *check);
xodk_audio_result xodk_audio_set_effect_load_test(uint32_t extra_cycles);

#ifdef __cplusplus
}
#endif
