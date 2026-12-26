// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The audio area's C API (include/xodk/audio/*.h): each function is one call into its C++ twin, which link-time
// optimisation folds (docs/cpp_style.md section 8). The C structures carry the C++ ones' layouts, checked here; a C voice is the
// storage of a C++ Voice.

#include <cstddef>
#include <cstring>
#include <xodk/audio/apu.h>
#include <xodk/audio/apu.hpp>
#include <xodk/audio/effects.h>
#include <xodk/audio/effects.hpp>
#include <xodk/audio/voice_pool.h>
#include <xodk/audio/voice_pool.hpp>

using namespace xodk::audio;

static_assert(sizeof(xodk_audio_voice) == sizeof(apu::Voice) && alignof(xodk_audio_voice) == alignof(apu::Voice));
static_assert(sizeof(xodk_audio_format) == sizeof(apu::Format));
static_assert(offsetof(xodk_audio_format, codec) == offsetof(apu::Format, codec));
static_assert(offsetof(xodk_audio_format, type) == offsetof(apu::Format, type));
static_assert(XODK_AUDIO_POOL_SPARE_VOICES == apu::POOL_SPARE_VOICES);
static_assert(sizeof(xodk_audio_buffer) == sizeof(apu::Buffer));
static_assert(sizeof(xodk_audio_envelope) == sizeof(apu::Envelope));
static_assert(sizeof(xodk_audio_hrtf_filter) == sizeof(apu::HrtfFilter));
static_assert(offsetof(xodk_audio_hrtf_filter, interaural_delay) == offsetof(apu::HrtfFilter, interauralDelay));
static_assert(XODK_AUDIO_TIMED_OUT == static_cast<int>(apu::Result::TIMED_OUT));
static_assert(XODK_AUDIO_STOPPED == static_cast<int>(apu::VoiceState::STOPPED));
static_assert(XODK_AUDIO_STREAM_3D == static_cast<int>(apu::VoiceType::STREAM_3D));
static_assert(XODK_AUDIO_ADPCM == static_cast<int>(apu::Codec::ADPCM));
static_assert(XODK_AUDIO_FILTER_THREE_D_REVERB == static_cast<int>(apu::FilterMode::THREE_D_REVERB));
static_assert(XODK_AUDIO_HRTF_ENTRIES == apu::HRTF_ENTRIES && XODK_AUDIO_NO_HRTF == apu::NO_HRTF);
static_assert(XODK_AUDIO_STOP_WAIT_MICROSECONDS == apu::STOP_WAIT_MICROSECONDS);
static_assert(sizeof(xodk_audio_sound) == sizeof(apu::Sound) && offsetof(xodk_audio_sound, format) == offsetof(apu::Sound, format));
static_assert(sizeof(xodk_audio_play_parameters) == sizeof(apu::PlayParameters));
static_assert(offsetof(xodk_audio_play_parameters, reverb_send) == offsetof(apu::PlayParameters, reverbSend));
static_assert(offsetof(xodk_audio_play_parameters, looping) == offsetof(apu::PlayParameters, looping));
static_assert(XODK_AUDIO_POOL_FULL_STOP_OLDEST == static_cast<int>(apu::WhenPoolFull::STOP_OLDEST));
static_assert(XODK_AUDIO_MAX_POOL_VOICES == apu::MAX_POOL_VOICES && XODK_AUDIO_NO_POOL_VOICE == apu::NO_POOL_VOICE);
static_assert(sizeof(xodk_audio_i3dl2_reverb) == sizeof(apu::I3DL2Reverb));
static_assert(offsetof(xodk_audio_i3dl2_reverb, hf_reference) == offsetof(apu::I3DL2Reverb, hfReference));
static_assert(XODK_AUDIO_REVERB_PLATE == static_cast<int>(apu::ReverbPreset::PLATE) && XODK_AUDIO_REVERB_PRESET_COUNT == apu::REVERB_PRESET_COUNT);
static_assert(XODK_AUDIO_EFFECT_PARAMETRIC_EQUALIZER == static_cast<int>(apu::EffectType::PARAMETRIC_EQUALIZER));
static_assert(XODK_AUDIO_EFFECT_TYPE_COUNT == apu::EFFECT_TYPE_COUNT);
static_assert(XODK_AUDIO_WAVEFORM_SQUARE == static_cast<int>(apu::Waveform::SQUARE));
static_assert(sizeof(xodk_audio_effect_parameters) == sizeof(apu::EffectParameters));
static_assert(offsetof(xodk_audio_effect_parameters, chorus) == offsetof(apu::EffectParameters, chorus));
static_assert(sizeof(xodk_audio_chorus_parameters) == sizeof(apu::ChorusParameters));
static_assert(sizeof(xodk_audio_flanger_parameters) == sizeof(apu::FlangerParameters));
static_assert(sizeof(xodk_audio_echo_parameters) == sizeof(apu::EchoParameters));
static_assert(offsetof(xodk_audio_echo_parameters, pan_delay) == offsetof(apu::EchoParameters, panDelay));
static_assert(sizeof(xodk_audio_compressor_parameters) == sizeof(apu::CompressorParameters));
static_assert(sizeof(xodk_audio_distortion_parameters) == sizeof(apu::DistortionParameters));
static_assert(sizeof(xodk_audio_parametric_equalizer_parameters) == sizeof(apu::ParametricEqualizerParameters));
static_assert(sizeof(xodk_audio_gargle_parameters) == sizeof(apu::GargleParameters));
static_assert(XODK_AUDIO_CHAIN_MASTER == static_cast<int>(apu::EffectChain::MASTER) && XODK_AUDIO_EFFECT_CHAIN_COUNT == apu::EFFECT_CHAIN_COUNT);
static_assert(XODK_AUDIO_MAX_EFFECTS_PER_CHAIN == apu::MAX_EFFECTS_PER_CHAIN);
static_assert(sizeof(xodk_audio_effect) == sizeof(apu::Effect));
static_assert(XODK_AUDIO_SEND_SUBMIX_4 == static_cast<int>(apu::Send::SUBMIX_4));
static_assert(XODK_AUDIO_SPEAKERS_SURROUND == static_cast<int>(apu::SpeakerMode::SURROUND));
static_assert(sizeof(xodk_audio_effect_statistics) == sizeof(apu::EffectStatistics));
static_assert(offsetof(xodk_audio_effect_statistics, delay_line_frames_late) == offsetof(apu::EffectStatistics, delayLineFramesLate));

namespace {

apu::Voice &VoiceOf(xodk_audio_voice *voice)
{
    return *reinterpret_cast<apu::Voice *>(voice);
}

const apu::Voice &VoiceOf(const xodk_audio_voice *voice)
{
    return *reinterpret_cast<const apu::Voice *>(voice);
}

xodk_audio_result ResultOf(apu::Result result)
{
    return static_cast<xodk_audio_result>(result);
}

}  // namespace

extern "C" const char *xodk_audio_describe_result(xodk_audio_result result)
{
    return apu::DescribeResult(static_cast<apu::Result>(result));
}

extern "C" xodk_audio_result xodk_audio_initialize(void)
{
    return ResultOf(apu::Initialize());
}

extern "C" void xodk_audio_shutdown(void)
{
    apu::Shutdown();
}

extern "C" xodk_audio_result xodk_audio_acquire(void)
{
    return ResultOf(apu::Acquire());
}

extern "C" void xodk_audio_release(void)
{
    apu::Release();
}

extern "C" xodk_audio_result xodk_audio_create_voice(xodk_audio_voice *voice, const xodk_audio_format *format)
{
    return ResultOf(apu::CreateVoice(VoiceOf(voice), *reinterpret_cast<const apu::Format *>(format)));
}

extern "C" void xodk_audio_destroy_voice(xodk_audio_voice *voice)
{
    apu::DestroyVoice(VoiceOf(voice));
}

extern "C" xodk_audio_result xodk_audio_start_voice(xodk_audio_voice *voice)
{
    return ResultOf(apu::StartVoice(VoiceOf(voice)));
}

extern "C" xodk_audio_result xodk_audio_release_voice(xodk_audio_voice *voice)
{
    return ResultOf(apu::ReleaseVoice(VoiceOf(voice)));
}

extern "C" xodk_audio_result xodk_audio_stop_voice(xodk_audio_voice *voice)
{
    return ResultOf(apu::StopVoice(VoiceOf(voice)));
}

extern "C" xodk_audio_result xodk_audio_stop_voice_and_wait(xodk_audio_voice *voice, uint32_t timeout_microseconds)
{
    return ResultOf(apu::StopVoiceAndWait(VoiceOf(voice), timeout_microseconds));
}

extern "C" xodk_audio_result xodk_audio_restart_voice(xodk_audio_voice *voice)
{
    return ResultOf(apu::RestartVoice(VoiceOf(voice)));
}

extern "C" xodk_audio_result xodk_audio_pause_voice(xodk_audio_voice *voice)
{
    return ResultOf(apu::PauseVoice(VoiceOf(voice)));
}

extern "C" xodk_audio_voice_state xodk_audio_get_voice_state(const xodk_audio_voice *voice)
{
    return static_cast<xodk_audio_voice_state>(apu::GetVoiceState(VoiceOf(voice)));
}

extern "C" xodk_audio_result xodk_audio_set_format(xodk_audio_voice *voice, const xodk_audio_format *format)
{
    return ResultOf(apu::SetFormat(VoiceOf(voice), *reinterpret_cast<const apu::Format *>(format)));
}

extern "C" xodk_audio_result xodk_audio_set_master_gain(xodk_audio_voice *voice, float gain)
{
    return ResultOf(apu::SetMasterGain(VoiceOf(voice), gain));
}

extern "C" xodk_audio_result xodk_audio_set_channel_gains(xodk_audio_voice *voice, float front_left, float front_right, float centre, float lfe,
                                                           float rear_left, float rear_right)
{
    return ResultOf(apu::SetChannelGains(VoiceOf(voice), front_left, front_right, centre, lfe, rear_left, rear_right));
}

extern "C" xodk_audio_result xodk_audio_set_looping(xodk_audio_voice *voice, bool looping)
{
    return ResultOf(apu::SetLooping(VoiceOf(voice), looping));
}

extern "C" xodk_audio_result xodk_audio_set_pitch(xodk_audio_voice *voice, float pitch)
{
    return ResultOf(apu::SetPitch(VoiceOf(voice), pitch));
}

extern "C" xodk_audio_result xodk_audio_set_amplitude_envelope(xodk_audio_voice *voice, const xodk_audio_envelope *envelope)
{
    return ResultOf(apu::SetAmplitudeEnvelope(VoiceOf(voice), reinterpret_cast<const apu::Envelope *>(envelope)));
}

extern "C" xodk_audio_result xodk_audio_set_filter_envelope(xodk_audio_voice *voice, const xodk_audio_envelope *envelope)
{
    return ResultOf(apu::SetFilterEnvelope(VoiceOf(voice), reinterpret_cast<const apu::Envelope *>(envelope)));
}

extern "C" xodk_audio_result xodk_audio_set_filter(xodk_audio_voice *voice, xodk_audio_filter_mode mode, uint8_t q, int16_t coefficient0,
                                                   int16_t coefficient1, int16_t coefficient2, int16_t coefficient3)
{
    return ResultOf(apu::SetFilter(VoiceOf(voice), static_cast<apu::FilterMode>(mode), q, coefficient0, coefficient1, coefficient2, coefficient3));
}

extern "C" uint32_t xodk_audio_get_playback_offset(const xodk_audio_voice *voice)
{
    return apu::GetPlaybackOffset(VoiceOf(voice));
}

extern "C" xodk_audio_result xodk_audio_set_playback_offset(xodk_audio_voice *voice, uint32_t byte_offset)
{
    return ResultOf(apu::SetPlaybackOffset(VoiceOf(voice), byte_offset));
}

extern "C" xodk_audio_result xodk_audio_submit_buffer(xodk_audio_voice *voice, const xodk_audio_buffer *buffer)
{
    return ResultOf(apu::SubmitBuffer(VoiceOf(voice), *reinterpret_cast<const apu::Buffer *>(buffer)));
}

extern "C" xodk_audio_result xodk_audio_queue_buffer(xodk_audio_voice *voice, const xodk_audio_buffer *buffer)
{
    return ResultOf(apu::QueueBuffer(VoiceOf(voice), *reinterpret_cast<const apu::Buffer *>(buffer)));
}

// The C callback takes the voice as its C storage, which is the same pointer.
extern "C" void xodk_audio_set_buffer_callback(xodk_audio_voice *voice, xodk_audio_buffer_callback callback, void *context)
{
    apu::SetBufferCallback(VoiceOf(voice), reinterpret_cast<apu::BufferCallback>(callback), context);
}

extern "C" xodk_audio_result xodk_audio_set_hrtf_filter(uint32_t index, const xodk_audio_hrtf_filter *filter)
{
    return ResultOf(apu::SetHrtfFilter(index, *reinterpret_cast<const apu::HrtfFilter *>(filter)));
}

extern "C" xodk_audio_result xodk_audio_set_hrtf_filter_from_angles(uint32_t index, float azimuth, float elevation)
{
    return ResultOf(apu::SetHrtfFilterFromAngles(index, azimuth, elevation));
}

extern "C" xodk_audio_result xodk_audio_set_hrtf_target(xodk_audio_voice *voice, uint16_t index)
{
    return ResultOf(apu::SetHrtfTarget(VoiceOf(voice), index));
}

extern "C" xodk_audio_result xodk_audio_set_hrtf_gains(xodk_audio_voice *voice, float front_gain, float rear_gain)
{
    return ResultOf(apu::SetHrtfGains(VoiceOf(voice), front_gain, rear_gain));
}

// The effects.

extern "C" xodk_audio_i3dl2_reverb xodk_audio_get_reverb_preset(xodk_audio_reverb_preset preset)
{
    apu::I3DL2Reverb reverb = apu::GetReverbPreset(static_cast<apu::ReverbPreset>(preset));
    xodk_audio_i3dl2_reverb copy;
    std::memcpy(&copy, &reverb, sizeof(copy));
    return copy;
}

extern "C" const char *xodk_audio_describe_reverb_preset(xodk_audio_reverb_preset preset)
{
    return apu::DescribeReverbPreset(static_cast<apu::ReverbPreset>(preset));
}

extern "C" xodk_audio_result xodk_audio_set_reverb(const xodk_audio_i3dl2_reverb *reverb)
{
    return ResultOf(apu::SetReverb(*reinterpret_cast<const apu::I3DL2Reverb *>(reverb)));
}

extern "C" xodk_audio_result xodk_audio_set_reverb_preset(xodk_audio_reverb_preset preset)
{
    return ResultOf(apu::SetReverbPreset(static_cast<apu::ReverbPreset>(preset)));
}

extern "C" xodk_audio_result xodk_audio_disable_reverb(void)
{
    return ResultOf(apu::DisableReverb());
}

extern "C" const char *xodk_audio_describe_effect_type(xodk_audio_effect_type type)
{
    return apu::DescribeEffectType(static_cast<apu::EffectType>(type));
}

extern "C" xodk_audio_effect_parameters xodk_audio_default_effect_parameters(xodk_audio_effect_type type)
{
    apu::EffectParameters parameters = apu::DefaultEffectParameters(static_cast<apu::EffectType>(type));
    xodk_audio_effect_parameters copy;
    std::memcpy(&copy, &parameters, sizeof(copy));
    return copy;
}

extern "C" xodk_audio_result xodk_audio_add_effect(xodk_audio_effect_chain chain, const xodk_audio_effect_parameters *parameters,
                                                   xodk_audio_effect *effect)
{
    return ResultOf(apu::AddEffect(static_cast<apu::EffectChain>(chain), *reinterpret_cast<const apu::EffectParameters *>(parameters),
                                   reinterpret_cast<apu::Effect *>(effect)));
}

extern "C" xodk_audio_result xodk_audio_set_effect_parameters(const xodk_audio_effect *effect, const xodk_audio_effect_parameters *parameters)
{
    return ResultOf(apu::SetEffectParameters(*reinterpret_cast<const apu::Effect *>(effect), *reinterpret_cast<const apu::EffectParameters *>(parameters)));
}

extern "C" xodk_audio_result xodk_audio_remove_effect(xodk_audio_effect *effect)
{
    return ResultOf(apu::RemoveEffect(*reinterpret_cast<apu::Effect *>(effect)));
}

extern "C" xodk_audio_result xodk_audio_set_effect_chain_output(xodk_audio_effect_chain chain, float output_gain, float reverb_send)
{
    return ResultOf(apu::SetEffectChainOutput(static_cast<apu::EffectChain>(chain), output_gain, reverb_send));
}

extern "C" xodk_audio_result xodk_audio_set_voice_send(xodk_audio_voice *voice, xodk_audio_send send, float gain)
{
    return ResultOf(apu::SetVoiceSend(VoiceOf(voice), static_cast<apu::Send>(send), gain));
}

extern "C" const char *xodk_audio_describe_speaker_mode(xodk_audio_speaker_mode mode)
{
    return apu::DescribeSpeakerMode(static_cast<apu::SpeakerMode>(mode));
}

extern "C" xodk_audio_speaker_mode xodk_audio_get_console_speaker_mode(void)
{
    return static_cast<xodk_audio_speaker_mode>(apu::GetConsoleSpeakerMode());
}

extern "C" xodk_audio_speaker_mode xodk_audio_get_speaker_mode(void)
{
    return static_cast<xodk_audio_speaker_mode>(apu::GetSpeakerMode());
}

extern "C" xodk_audio_result xodk_audio_set_speaker_mode(xodk_audio_speaker_mode mode)
{
    return ResultOf(apu::SetSpeakerMode(static_cast<apu::SpeakerMode>(mode)));
}

extern "C" float xodk_audio_get_output_gain(void)
{
    return apu::GetOutputGain();
}

extern "C" xodk_audio_result xodk_audio_set_output_gain(float decibels)
{
    return ResultOf(apu::SetOutputGain(decibels));
}

extern "C" xodk_audio_result xodk_audio_get_effect_statistics(xodk_audio_effect_statistics *statistics)
{
    return ResultOf(apu::GetEffectStatistics(reinterpret_cast<apu::EffectStatistics *>(statistics)));
}

extern "C" xodk_audio_result xodk_audio_run_effect_test_frames(const int32_t *input, uint32_t mixbins, uint32_t frames, int32_t *output)
{
    return ResultOf(apu::RunEffectTestFrames(input, mixbins, frames, output));
}

static_assert(XODK_AUDIO_TRANSFER_SCRATCH_TO_MIXBUF == static_cast<int>(apu::EffectTransfer::SCRATCH_TO_MIXBUF));
static_assert(XODK_AUDIO_EFFECT_TRANSFER_COUNT == apu::EFFECT_TRANSFER_COUNT);
static_assert(sizeof(xodk_audio_effect_transfer_check) == sizeof(apu::EffectTransferCheck));
static_assert(offsetof(xodk_audio_effect_transfer_result, first_found) == offsetof(apu::EffectTransferResult, firstFound));

extern "C" const char *xodk_audio_describe_effect_transfer(xodk_audio_effect_transfer transfer)
{
    return apu::DescribeEffectTransfer(static_cast<apu::EffectTransfer>(transfer));
}

extern "C" xodk_audio_result xodk_audio_check_effect_transfers(xodk_audio_effect_transfer_check *check)
{
    return ResultOf(apu::CheckEffectTransfers(reinterpret_cast<apu::EffectTransferCheck *>(check)));
}

extern "C" xodk_audio_result xodk_audio_set_effect_load_test(uint32_t extra_cycles)
{
    return ResultOf(apu::SetEffectLoadTest(extra_cycles));
}

// --- Voice pools

extern "C" xodk_audio_play_parameters xodk_audio_default_play_parameters(void)
{
    const apu::PlayParameters parameters;
    return xodk_audio_play_parameters{parameters.gain, parameters.pitch, parameters.pan, parameters.reverbSend, parameters.looping};
}

extern "C" xodk_audio_voice_pool *xodk_audio_create_voice_pool(uint32_t voice_count, xodk_audio_when_pool_full when_full, xodk_audio_result *result)
{
    apu::Result outcome = apu::Result::SUCCESS;
    apu::VoicePool *pool = apu::CreateVoicePool(voice_count, static_cast<apu::WhenPoolFull>(when_full), &outcome);
    if (result != nullptr)
        *result = ResultOf(outcome);
    return reinterpret_cast<xodk_audio_voice_pool *>(pool);
}

extern "C" void xodk_audio_destroy_voice_pool(xodk_audio_voice_pool *pool)
{
    apu::DestroyVoicePool(reinterpret_cast<apu::VoicePool *>(pool));
}

// The sound is passed on by reference: the voice keeps the address of its buffer.
extern "C" xodk_audio_result xodk_audio_play_sound(xodk_audio_voice_pool *pool, const xodk_audio_sound *sound, const xodk_audio_play_parameters *parameters,
                                                   uint32_t *voice_number)
{
    const apu::PlayParameters defaults;
    return ResultOf(apu::PlaySound(reinterpret_cast<apu::VoicePool *>(pool), *reinterpret_cast<const apu::Sound *>(sound),
                                   parameters != nullptr ? *reinterpret_cast<const apu::PlayParameters *>(parameters) : defaults, voice_number));
}

extern "C" xodk_audio_voice *xodk_audio_get_pool_voice(xodk_audio_voice_pool *pool, uint32_t voice_number)
{
    return reinterpret_cast<xodk_audio_voice *>(apu::GetPoolVoice(reinterpret_cast<apu::VoicePool *>(pool), voice_number));
}

extern "C" uint32_t xodk_audio_get_pool_voice_count(const xodk_audio_voice_pool *pool)
{
    return apu::GetPoolVoiceCount(reinterpret_cast<const apu::VoicePool *>(pool));
}

extern "C" uint32_t xodk_audio_count_busy_pool_voices(const xodk_audio_voice_pool *pool)
{
    return apu::CountBusyPoolVoices(reinterpret_cast<const apu::VoicePool *>(pool));
}

extern "C" void xodk_audio_stop_pool_voices(xodk_audio_voice_pool *pool)
{
    apu::StopPoolVoices(reinterpret_cast<apu::VoicePool *>(pool));
}

extern "C" xodk_audio_pool_sound xodk_audio_get_pool_sound(const xodk_audio_voice_pool *pool, uint32_t voice_number)
{
    apu::PoolSound sound = apu::GetPoolSound(reinterpret_cast<const apu::VoicePool *>(pool), voice_number);
    return xodk_audio_pool_sound{sound.voice, sound.play};
}

extern "C" xodk_audio_voice *xodk_audio_get_pool_sound_voice(xodk_audio_voice_pool *pool, xodk_audio_pool_sound sound)
{
    return reinterpret_cast<xodk_audio_voice *>(apu::GetPoolSoundVoice(reinterpret_cast<apu::VoicePool *>(pool), apu::PoolSound{sound.voice, sound.play}));
}

extern "C" xodk_audio_result xodk_audio_set_pool_sound_gain_and_pan(xodk_audio_voice_pool *pool, xodk_audio_pool_sound sound, float gain, float pan)
{
    return static_cast<xodk_audio_result>(
        apu::SetPoolSoundGainAndPan(reinterpret_cast<apu::VoicePool *>(pool), apu::PoolSound{sound.voice, sound.play}, gain, pan));
}
