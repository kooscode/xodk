# Audio effects

`xodk/audio/effects.hpp` (C: `xodk/audio/effects.h`) runs effects on the APU's GP DSP, in XODK's own DSP program: they cost
the CPU nothing. Voices themselves (static and streamed buffers, envelopes, 3D HRTF) are in `xodk/audio/apu.hpp`.

## What it has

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
  processor sums voices at half level (6 dB of headroom); the default +6 dB makes that up, so a full-scale voice at gain
  1.0 plays at full scale and a louder mix clips. Lower it for many loud voices at once. xemu plays the mix without it
  (6 dB lower) unless its "Use DSP" setting is on.
- **DSP load:** `GetEffectStatistics` gives frames processed and skipped, and the current chains' estimated cycles against
  the frame's budget of about 88 800.

## Costs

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
