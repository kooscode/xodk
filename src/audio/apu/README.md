# xodk::audio::apu

Hardware audio on the MCPX APU: the voice processor mixes the voices, the GP DSP runs the program in `src/audio/dsp`. Based
on Ryzee119's nxdk-audio, rewritten in C++23 for XODK.

- **Voices:** up to 256 at once, 64 of them 3D, mixed by the hardware into six speaker mixbins (front left and right,
  centre, LFE, rear left and right). The analogue output is stereo: the DSP program folds centre, LFE and rears into it
  (centre and rears at -3 dB, LFE at -6 dB).
- **Formats:** PCM at 8, 16, 24 (in 4 bytes) and 32 bits, mono or stereo, any sample rate; Xbox ADPCM decoded by the hardware.
- **Buffers:** static (one-shot or looping) and streams (two buffers queued in turn, with a callback when one has played).
- **Envelopes:** amplitude and filter: delay, attack, hold, decay, sustain, release.
- **3D:** head-related transfer functions, for headphones.
- **Effects** on the GP DSP (`effects.hpp`): an I3DL2 reverb with the guideline's presets; chorus, compressor, distortion,
  echo, flanger, gargle and parametric equalizer in chains on four submixes, after the reverb and on the master mix; voice
  sends; the speaker mode from the console's settings (stereo, mono, matrix surround); the DSP's load.
- **Sound effects** (`voice_pool.hpp`): a pool of 2D voices that plays each sound on a free one (or the oldest), at a
  gain, pitch, pan and reverb send; `StopVoiceAndWait` and `RestartVoice` for a title's own voices.
- **Sharing:** several clients (SDL's audio and a title's own voices); `Acquire` and `Release` count them, as `Initialize`
  and `Shutdown` do.
- **Stop and start order:** a stop turns voice processing off, halts the front end and turns the setup engine off before
  the DSPs go into reset, and every start begins with that stop; the stock audio library does the same
  (`sdk/PERFORMANCE.md`, section 10). A start then releases the front-end traps a title that left without stopping its
  APU still holds; every wait for the voice processor is bounded, and a start that cannot finish returns `TIMED_OUT`.
- **Shutdown:** when the title exits or launches another (a shutdown notification), the voice processor, the GP DSP and both
  AC97 bus masters stop, so nothing writes into the next title's memory.
- **Memory the hardware reads by address** (voice arrays, page tables, the AC97 descriptor lists, the output buffer) is
  contiguous memory, and a caller's sample buffers are locked while a voice holds them: the kernel may move any other
  page of the title (image, heap, stacks) when it makes a contiguous allocation. A codec that never gets ready is reported to the
  debug output and the APU runs without sound.

Titles reach it through `<xodk.hpp>` (`xodk::audio::apu`; `<xodk/audio/apu.hpp>` alone also works) or, in C, `<xodk.h>`
(`xodk_audio_` names). SDL's audio goes through the driver too (`src/engines/sdl3/audio`), so SDL titles get hardware
mixing without this API. The samples `audio_stream`, `audio_midi`, `audio_spatial`, `audio_effects` and `audio_synth` show
streaming, envelopes, HRTF and the effects.

```cpp
#include <cstdint>
#include <xodk.hpp>

namespace apu = xodk::audio::apu;

extern const uint8_t sound[];
extern const uint32_t soundBytes;

int main()
{
    if (apu::Initialize() != apu::Result::SUCCESS)
        return 1;
    apu::Voice voice;
    if (apu::CreateVoice(voice, {44100, 2, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}) != apu::Result::SUCCESS)
        return 1;
    // The buffer must stay alive while the voice plays it.
    static const apu::Buffer buffer{sound, soundBytes};
    static_cast<void>(apu::SubmitBuffer(voice, buffer));
    static_cast<void>(apu::StartVoice(voice));
    // ...
    static_cast<void>(apu::StopVoice(voice));
    apu::DestroyVoice(voice);
    apu::Shutdown();
    return 0;
}
```

## The GP DSP program

`src/audio/dsp/effects.a56` (with `reverb.a56` and `effect_routines.a56`) is XODK's own, written from a clean-room
description of the stock GP effects' behaviour.

- **Each frame** it copies the configuration the driver committed (the driver writes a staging block, then a request word;
  the program copies the block whole at a frame's start), folds the speaker and HRTF mixbins into the stereo mix, runs the
  chains, and writes the mix to its output FIFO (the AC97 buffer) and to mixbins 0 and 1 (which xemu plays).
- **The output buffer** is read by both AC97 outputs, the S/PDIF one 16 frames behind the PCM one. The FIFO's write
  position starts 0x600 bytes (384 frames) ahead of them, as the stock audio library starts its writer: level with
  them, the S/PDIF output read the frame being written and its sound was distorted on a console.
- **Memory:** delay lines longer than a frame live in scratch memory (system pages the GP reaches through its page table,
  `scratch.cpp`), moved by DMA while waiting for the next frame; the chorus's and flanger's rings are in Y memory.
- **Driver side:** addresses and layouts come from a header generated from `effects.out`; the effects' fixed-point
  parameters are worked out on the CPU (`effect_design.cpp`).
- **Tests:** `tests/apu_effects_host` runs the program on the build machine (`tools/dsp_frame_runner`, on Matt Borgerson's
  DSP56300 emulator) against reference models in the same fixed-point arithmetic (`tests/common/effect_models.cpp`), word
  for word, and measures each part's cycles; `tests/apu_effects` does the same on a console or in xemu through
  `RunEffectTestFrames` and measures the frame's headroom.
- **xemu (0.8.136) differences the program avoids:** it mirrors MIXBUF at X:$0C00-$0FFF (nothing is kept there); its
  arithmetic shift right loses the sign (halving uses multiplies); its MAX keeps the smaller value (CMP and TLT instead); it
  runs the GP for only 1000 cycles a frame unless "Use DSP" is on.

## Still to do

- Direct 5.1 output (Dolby Digital on the S/PDIF output).
- The ear of each HRTF output, measured on a console (tests/apu_effects prints the mixbins' levels).
- More checks of the HRTF filters.
- Fewer voices on request, to save memory.

## Inside

| File | What it holds |
|---|---|
| `engine.cpp` | start-up and shut-down (voice processor memory, the GP DSP and its program, the AC97 output), the interrupt |
| `voices.cpp` | voice allocation, formats, volumes, pitch, envelopes, filters, start and stop |
| `buffers.cpp` | static and stream buffers, the buffer entries the hardware reads |
| `voice_pool.cpp` | voice pools: sound effects on whichever voice is free |
| `hrtf.cpp`, `hrtf_*.inc` | 3D voices: the HRTF filters and their selection by azimuth and elevation |
| `effects.cpp`, `effect_design.cpp`, `effect_presets.cpp` | the effects API: the configuration and its commit, the effects' memory and chains; their fixed-point design; the presets and defaults |
| `scratch.cpp` | the GP's scratch memory: its page table, the program's pages, the delay lines' allocations |
| `driver.h`, `registers.h`, `ac97.h` | the driver's shared state, the APU's registers (written from hardware facts) and the AC97 codec's |

## Sources

- https://xboxdevwiki.net/APU
- xemu, as a description of the hardware.
- The SONICOM HRTF dataset (CC BY 4.0), https://www.sonicom.eu/tools-and-resources/hrtf-dataset/, as converted by
  https://github.com/Ryzee119/xbox-apu-hrtf.
- The DSP56300 assembler and emulator, https://github.com/mborgerson/dsp56300 (MIT).
- The I3DL2 Interactive 3D Audio Rendering Guidelines Level 2.0 (IA-SIG) for the reverb's parameters and presets, the
  DirectX 8 DirectSound effects' documented parameters for the effects', the Audio EQ Cookbook (R. Bristow-Johnson) for the
  biquads, and the DSP56300 Family Manual.
