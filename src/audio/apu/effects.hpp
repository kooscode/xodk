// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Hardware audio effects on the APU's GP DSP: an I3DL2 reverb shared by every voice, four submixes each with a chain of
// up to four effects (chorus, compressor, distortion, echo, flanger, gargle, parametric equalizer), a master chain on
// the final mix, the speaker mode (stereo, mono or matrix surround, from the console's settings unless the title
// chooses), and the DSP's load. The parameters follow the public I3DL2 guideline and the DirectX 8 DirectSound effect
// parameters (units and ranges), so a title written for those finds its way. The C API is <xodk/audio/effects.h>.
//
//     apu::SetReverbPreset(apu::ReverbPreset::CONCERT_HALL);
//     apu::SetVoiceSend(voice, apu::Send::REVERB, 0.5f);           // the voice into the reverb
//     apu::Effect echo;
//     apu::AddEffect(apu::EffectChain::SUBMIX_1, apu::DefaultEffectParameters(apu::EffectType::ECHO), &echo);
//     apu::SetVoiceSend(other, apu::Send::SUBMIX_1, 1.0f);         // another voice through the echo
//
// Changes take effect together at the start of a DSP frame (32 samples, 0.67 ms): each call writes the new
// configuration and the DSP takes it whole. The calls are for the title's threads (not for a stream callback).

#pragma once

#include <cstdint>
#include <xodk/audio/apu.hpp>

namespace xodk::audio::apu {

// --- The reverb (I3DL2, Interactive 3D Audio Rendering Guidelines Level 2.0)

// The I3DL2 listener parameters, in the guideline's units: levels in millibels (hundredths of a decibel).
struct I3DL2Reverb {
    int32_t room;               // -10000 to 0 mB: the level of the whole reverb
    int32_t roomHf;             // -10000 to 0 mB: its level at hfReference, relative to room
    float roomRolloffFactor;    // 0 to 10: kept for the shape; the global reverb has no distance, so it is not used
    float decayTime;            // 0.1 to 20 s: the late reverberation's decay to -60 dB at low frequencies
    float decayHfRatio;         // 0.1 to 2: the decay at hfReference over decayTime (above 1 counts as 1)
    int32_t reflections;        // -10000 to 1000 mB: the early reflections' level, relative to room
    float reflectionsDelay;     // 0 to 0.3 s: the first reflection's delay (at least 0.67 ms, a DSP frame)
    int32_t reverb;             // -10000 to 2000 mB: the late reverberation's level, relative to room
    float reverbDelay;          // 0 to 0.1 s: the late reverberation's delay after the first reflection
    float diffusion;            // 0 to 100 %: the echo density of the late reverberation
    float density;              // 0 to 100 %: the modal density (the size of the room's delay network)
    float hfReference;          // 20 to 20000 Hz
};

// The I3DL2 guideline's standard environments (as DirectX 8 names them).
enum class ReverbPreset : uint32_t {
    DEFAULT,
    GENERIC,
    PADDED_CELL,
    ROOM,
    BATHROOM,
    LIVING_ROOM,
    STONE_ROOM,
    AUDITORIUM,
    CONCERT_HALL,
    CAVE,
    ARENA,
    HANGAR,
    CARPETED_HALLWAY,
    HALLWAY,
    STONE_CORRIDOR,
    ALLEY,
    FOREST,
    CITY,
    MOUNTAINS,
    QUARRY,
    PLAIN,
    PARKING_LOT,
    SEWER_PIPE,
    UNDERWATER,
    SMALL_ROOM,
    MEDIUM_ROOM,
    LARGE_ROOM,
    MEDIUM_HALL,
    LARGE_HALL,
    PLATE,
};

inline constexpr uint32_t REVERB_PRESET_COUNT = 30;

[[nodiscard]] I3DL2Reverb GetReverbPreset(ReverbPreset preset);
[[nodiscard]] const char *DescribeReverbPreset(ReverbPreset preset);

// Turns the reverb on with these parameters, or changes them (the delay network is kept: a change sounds smooth).
[[nodiscard]] Result SetReverb(const I3DL2Reverb &reverb);
[[nodiscard]] Result SetReverbPreset(ReverbPreset preset);

// Turns the reverb off (its tail stops) and gives back its memory.
[[nodiscard]] Result DisableReverb();

// --- Effects

enum class EffectType : uint32_t {
    CHORUS,
    COMPRESSOR,
    DISTORTION,
    ECHO,
    FLANGER,
    GARGLE,
    PARAMETRIC_EQUALIZER,
};

inline constexpr uint32_t EFFECT_TYPE_COUNT = 7;

[[nodiscard]] const char *DescribeEffectType(EffectType type);

enum class Waveform : uint32_t {
    TRIANGLE,
    SINE,     // chorus and flanger
    SQUARE,   // gargle
};

// Chorus: copies of the sound delayed by a slowly swept time. The delay plus its sweep fits in 21 ms.
struct ChorusParameters {
    float wetDryMix;  // 0 to 100 %: the delayed sound's share of the output
    float depth;      // 0 to 100 %: the sweep, as a share of the delay
    float feedback;   // -99 to 99 %
    float frequency;  // 0 to 10 Hz: the sweep's rate
    Waveform waveform;
    float delay;      // 0 to 20 ms: the delay in the middle of the sweep
    int32_t phase;    // -180, -90, 0, 90 or 180 degrees: the right side's sweep against the left's
};

// Flanger: a chorus with a short delay and strong feedback. The delay plus its sweep fits in 10 ms.
struct FlangerParameters {
    float wetDryMix;
    float depth;
    float feedback;
    float frequency;
    Waveform waveform;
    float delay;      // 0 to 4 ms
    int32_t phase;
};

// Echo: each side delayed and fed back.
struct EchoParameters {
    float wetDryMix;   // 0 to 100 %
    float feedback;    // 0 to 100 %
    float leftDelay;   // 1 to 2000 ms
    float rightDelay;  // 1 to 2000 ms
    bool panDelay;     // the echoes swap sides each time (ping-pong)
};

// Compressor: the level above the threshold reduced by the ratio. It looks one DSP frame (0.67 ms) ahead.
struct CompressorParameters {
    float gain;       // -60 to 60 dB, after the compression
    float attack;     // 0.01 to 500 ms
    float release;    // 50 to 3000 ms
    float threshold;  // -60 to 0 dB
    float ratio;      // 1 to 100
};

// Distortion: low-passed, driven into a soft clip, then band-passed.
struct DistortionParameters {
    float gain;                   // -60 to 0 dB
    float edge;                   // 0 to 100 %: how hard it is driven
    float postEqCenterFrequency;  // 100 to 8000 Hz
    float postEqBandwidth;        // 100 to 8000 Hz
    float preLowpassCutoff;       // 100 to 8000 Hz
};

// Parametric equalizer: one peaking band.
struct ParametricEqualizerParameters {
    float center;     // 80 to 16000 Hz
    float bandwidth;  // 1 to 36 semitones
    float gain;       // -15 to 15 dB
};

// Gargle: amplitude modulation.
struct GargleParameters {
    float rate;          // 1 to 1000 Hz
    Waveform waveShape;  // TRIANGLE or SQUARE
};

// An effect's type and its parameters.
struct EffectParameters {
    EffectType type;
    union {
        ChorusParameters chorus;
        CompressorParameters compressor;
        DistortionParameters distortion;
        EchoParameters echo;
        FlangerParameters flanger;
        GargleParameters gargle;
        ParametricEqualizerParameters equalizer;
    };
};

// The DirectX 8 defaults of each effect.
[[nodiscard]] EffectParameters DefaultEffectParameters(EffectType type);

// The chains: one on each of the four submixes (voices send to them), one after the reverb (on its output), and the
// master chain on the final mix.
enum class EffectChain : uint32_t {
    SUBMIX_1,
    SUBMIX_2,
    SUBMIX_3,
    SUBMIX_4,
    REVERB,
    MASTER,
};

inline constexpr uint32_t EFFECT_CHAIN_COUNT = 6;
inline constexpr uint32_t MAX_EFFECTS_PER_CHAIN = 4;

// An effect added to a chain; a handle the driver fills in.
struct Effect {
    EffectChain chain;
    uint32_t identifier;  // 0: none
};

// Adds an effect at the end of chain (it processes what the effects before it made). OUT_OF_MEMORY when the DSP has no
// room for its state (chorus and flanger delay lines are in the DSP's own memory: a chorus and a flanger fit, two
// choruses do not); QUEUE_FULL when the chain has MAX_EFFECTS_PER_CHAIN.
[[nodiscard]] Result AddEffect(EffectChain chain, const EffectParameters &parameters, Effect *effect);

// Changes an effect's parameters while it plays (the type stays).
[[nodiscard]] Result SetEffectParameters(const Effect &effect, const EffectParameters &parameters);

// Takes an effect out of its chain and gives back its memory.
[[nodiscard]] Result RemoveEffect(Effect &effect);

// A submix chain's output: its level in the final mix, and how much of it goes to the reverb. Defaults 1 and 0.
[[nodiscard]] Result SetEffectChainOutput(EffectChain chain, float outputGain, float reverbSend);

// --- Voice sends

// Where a voice's send goes: the reverb, or one of the submixes.
enum class Send : uint32_t {
    REVERB,
    SUBMIX_1,
    SUBMIX_2,
    SUBMIX_3,
    SUBMIX_4,
};

// Sends the voice to send at gain (0 to 1; the APU only attenuates, so 1 to 2 play as 1; master gain applies), besides its speakers or HRTF. A 2D voice
// has one send: setting another moves it there. A 3D voice has a reverb send and one submix send. Gain 0 turns a send
// off.
[[nodiscard]] Result SetVoiceSend(Voice &voice, Send send, float gain);

// --- The output

enum class SpeakerMode : uint32_t {
    STEREO,    // the centre, LFE and rears folded into both sides (-3, -6 and -3 dB)
    MONO,      // both sides the same
    SURROUND,  // stereo with the rears matrix-encoded for a Pro Logic decoder
};

[[nodiscard]] const char *DescribeSpeakerMode(SpeakerMode mode);

// The console's setting (the dashboard's audio settings in the EEPROM), read when the APU starts.
[[nodiscard]] SpeakerMode GetConsoleSpeakerMode();

// The mode the output is in, and the title's choice in place of the console's.
[[nodiscard]] SpeakerMode GetSpeakerMode();
[[nodiscard]] Result SetSpeakerMode(SpeakerMode mode);

// The gain of the whole mix, the last step before the speakers, in decibels (-96 to +24; below -96 is silence). The
// voice processor sums voices into its mixbins at half their level (6 dB of headroom, so that loud voices add up without
// clipping), and the default, 0 dB, keeps that headroom: one voice at full scale and a gain of 1.0 plays at half scale,
// and two of them reach full scale, where the mix is clipped. +6 dB makes the headroom up (one full-scale voice at full
// scale); a console's analogue output, and an HDMI adapter fed from it, distorts well below full scale, so a title raises
// the gain only for a quiet mix whose peaks stay under about 60% of full scale (sdk/PERFORMANCE.md, section 10).
inline constexpr float DEFAULT_OUTPUT_GAIN_DECIBELS = 0.0f;
[[nodiscard]] float GetOutputGain();
[[nodiscard]] Result SetOutputGain(float decibels);

// --- The DSP's load

struct EffectStatistics {
    bool running;                 // the DSP program runs (false: the effects calls return UNSUPPORTED)
    uint32_t framesProcessed;     // since the APU started
    uint32_t framesSkipped;       // frames the DSP had no time for (its output skipped): short of 1500 a second
    uint32_t estimatedCycles;     // the frame's cost of the current chains, from each effect's measured cost
    uint32_t cycleBudget;         // instruction cycles in a frame (about 88 800)
    uint32_t idleCycles;          // the DSP's wait for the last frame (about 5 cycles a poll; 0 in xemu)
    uint32_t delayLineFramesLate; // frames whose delay line transfers had not finished in time
};

[[nodiscard]] Result GetEffectStatistics(EffectStatistics *statistics);

// --- Testing the DSP (tests and measurements)

// Runs frames DSP frames with the first mixbins mixbins of what the voice processor mixed replaced by input (frames x
// mixbins x 32 samples, each a 24-bit sample in the low bits of an int32_t, full scale +-2^23) and copies each frame's
// output (32 left samples then 32 right, 24-bit, before the conversion to 16 bits) to output (frames x 64). The frames
// are heard. Waits for them (frames / 1500 s and a little more); TIMED_OUT when the DSP did not finish.
[[nodiscard]] Result RunEffectTestFrames(const int32_t *input, uint32_t mixbins, uint32_t frames, int32_t *output);

// The DSP's transfers checked one at a time with known words (diagnostics for a console): each kind of DMA transfer the
// program uses, and whether words written into MIXBUF at a frame's start are still there after the chains.
enum class EffectTransfer : uint32_t {
    X_TO_SCRATCH_LINEAR,
    X_TO_SCRATCH_CIRCULAR,
    SCRATCH_TO_X_LINEAR,
    SCRATCH_TO_X_CIRCULAR,
    X_TO_SCRATCH_CIRCULAR_WRAP,
    SCRATCH_TO_MIXBUF,
};

inline constexpr uint32_t EFFECT_TRANSFER_COUNT = 6;

struct EffectTransferResult {
    bool ended;              // the DMA list ended (its end-of-list flag came)
    uint32_t total;          // words checked
    uint32_t matched;        // words found as written
    uint32_t firstIndex;     // the first word that was not, what was expected and what was found
    uint32_t firstExpected;
    uint32_t firstFound;
};

struct EffectTransferCheck {
    EffectTransferResult results[EFFECT_TRANSFER_COUNT];
};

[[nodiscard]] const char *DescribeEffectTransfer(EffectTransfer transfer);
[[nodiscard]] Result CheckEffectTransfers(EffectTransferCheck *check);

// Has the DSP spend extraCycles more instruction cycles each frame (0: none), to measure how much of the frame is left:
// frames start to be skipped (GetEffectStatistics) when its work and these pass the budget.
[[nodiscard]] Result SetEffectLoadTest(uint32_t extraCycles);

}  // namespace xodk::audio::apu
