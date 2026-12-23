# Audio

`xodk/audio/effects.hpp` (C: `xodk/audio/effects.h`) runs effects on the APU's GP DSP, in XODK's own DSP program: they cost
the CPU nothing. Voices themselves (static and streamed buffers, envelopes, 3D HRTF) are in `xodk/audio/apu.hpp`; sound
effects on a pool of them in `xodk/audio/voice_pool.hpp` (below).

## Sound effects

A voice pool plays each sound on whichever of its voices is free, so a title keeps no voice list of its own:

```cpp
namespace apu = xodk::audio::apu;

apu::VoicePool *effects = apu::CreateVoicePool(16, apu::WhenPoolFull::STOP_OLDEST);
static const apu::Sound jump{{samples, bytes}, {22050, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}};
static_cast<void>(apu::PlaySound(effects, jump, {.gain = 0.8f, .pitch = 1.1f, .pan = -0.5f}));
```

- `PlayParameters`: gain, pitch, pan (-1 left to 1 right), reverb send, looping. Each sound may have its own 2D format.
- A full pool fails (`WhenPoolFull::FAIL`, `OUT_OF_VOICES`) or steals its oldest voice (`STOP_OLDEST`): the stop is
  issued asynchronously and the sound starts on one of `POOL_SPARE_VOICES` (4) spare voices, 15 to 19 µs per
  `PlaySound` on a 1.4 against 730 µs when it waited for the stop. More than four steals within one stop's latency
  (about 0.5 ms) block again.
- `PlaySound` returns the voice number; `GetPoolSound` returns a handle (`PoolSound`: voice number and play serial).
  `SetPoolSoundGainAndPan` sets gain and pan in one register write (1.8 µs on a 1.4; 96 voices updated per frame cost
  0.17 to 0.22 ms). `GetPoolSoundVoice` returns the voice for `SetPitch`, `SetMasterGain`, `StopVoice` and
  `GetVoiceState` (a finished voice is no longer `PLAYING`). Both reject a handle whose voice has been stolen
  (`INVALID_STATE`, null), so a stale handle cannot modify the new sound.

```cpp
uint32_t number = apu::NO_POOL_VOICE;
if (apu::PlaySound(effects, rocket, {.looping = true}, &number) == apu::Result::SUCCESS)
    channel.sound = apu::GetPoolSound(effects, number);
// Each frame, gain and pan from the title's own spatialisation (distance attenuation, direction to the listener):
if (apu::SetPoolSoundGainAndPan(effects, channel.sound, gain, pan) == apu::Result::INVALID_STATE)
    channel.sound = {};  // the voice was stolen for a newer sound
```
- A voice that played the same `Sound` last replays it from the start without mapping its buffer again. Keep `Sound`s
  alive while they play (static, or with the assets).
- Playback rate (sample rate x pitch) is limited to `MIN_PLAYBACK_RATE` (187.5 Hz) to `MAX_PLAYBACK_RATE` (just under
  192 kHz): the APU traps at 4 x 48 kHz and the console stops, so `SetPitch`, `SetFormat`, `CreateVoice` and `PlaySound`
  return `INVALID_PARAMETER` outside that range. Clamp computed pitches (Doppler) before setting them.
- A pool is for one thread (the main loop). C: `xodk/audio/voice_pool.h`.

Stopping takes a moment: `StopVoice` leaves the voice `STOPPING` until the voice processor takes the stop at its next
frame (0.67 ms) and the APU's interrupt marks it `STOPPED`: 0.4 to 0.5 ms on average on a 1.6, 0.7 ms at most (xemu: 5 ms at most). `SubmitBuffer`,
`SetFormat` and the envelope and filter changes need a stopped voice. `StopVoiceAndWait(voice)` stops and waits (20 ms at
most by default, else `TIMED_OUT`); `RestartVoice(voice)` plays a static voice again from its start. A release
(`ReleaseVoice`) stays `STOPPING` for its envelope's release time.

## Gain staging

- **Assets at one peak:** normalise every sound to the same peak (about -1 dBFS) when it is made, so that a gain means the
  same for each.
- **The mix per voice:** set each sound's place in the mix with its voice's gain (`PlayParameters::gain`, `SetMasterGain`):
  music about 0.5, effects 0.6 to 1.0, quiet ambience 0.2 to 0.3.
- **The whole with the output gain:** `SetOutputGain` (below) scales everything together. The voice processor sums voices
  at half level; many loud voices at once clip at full scale, so lower the output gain (a few dB) rather than every voice.
- **Ducking:** lower the music voice's gain (by about 6 dB, 0.5x) while an important effect or speech plays, and raise it
  over a quarter of a second after; `SetMasterGain` changes a playing voice at once.

## Effects

### What it has

- **I3DL2 reverb** for the whole title.
  - The I3DL2 guideline's listener parameters: room and its high frequencies, decay time and its high-frequency ratio,
    reflections and their delay, reverb and its delay, diffusion, density, HF reference.
  - Its thirty standard environments: `SetReverbPreset(ReverbPreset::CONCERT_HALL)`.
  - Early reflections and an eight-line feedback delay network, its delay lines in system memory.
  - A voice sends to it with `SetVoiceSend`.
- **Effect chains:** chorus, compressor, distortion, echo, flanger, gargle, parametric equalizer, with the DirectX 8
  effects' parameters and defaults (`DefaultEffectParameters`).
  - Four submixes, each with a chain of up to four effects. Voices send to a submix; its output goes to the mix and, at a
    level, to the reverb.
  - The reverb's output has one chain.
  - The master chain processes the final mix, so SDL's audio gets it too.
  - `SetEffectParameters` changes parameters while the effect plays; a change takes effect whole at the start of a DSP
    frame (0.67 ms).
- **Speaker mode** from the console's audio setting: stereo, mono, or surround as a matrix for Pro Logic decoders.
  `SetSpeakerMode` overrides it. Centre, LFE and rears fold into the stereo output.
- **Output level:** `SetOutputGain(decibels)` sets the whole mix's gain, the last step before the speakers. The voice
  processor sums voices at half level (6 dB of headroom) and the default, 0 dB, keeps it: a full-scale voice at gain 1.0
  plays at half scale, and loud voices add up without clipping. +6 dB makes the headroom up, for a quiet mix only: a
  console's analogue output distorts above about 60% of full scale (`PERFORMANCE.md`, section 10). xemu plays the mix
  without the gain unless its "Use DSP" setting is on.
- **DSP load:** `GetEffectStatistics` gives frames processed and skipped, and the current chains' estimated cycles against
  the frame's budget of about 88 800.

### Costs

DSP cycles per frame of 32 samples, measured on a console:

| Part | Cycles |
|---|---|
| the program itself | about 1 600 |
| each running submix chain | 520 more |
| reverb | 26 100 |
| chorus or flanger | 7 200 |
| distortion | 4 400 |
| echo | 2 500 |
| parametric equalizer | 2 200 |
| gargle | 1 100 |
| compressor | 1 100 |

- DSP Y memory (2048 words): a chorus takes 2 x 1024, a flanger 2 x 512. One chorus and one flanger fit at once.
- In xemu the effects are heard only with its "Use DSP" setting on.
- Sample: `samples/audio/audio_effects`.
