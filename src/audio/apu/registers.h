// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The MCPX audio processing unit's registers and memory structures as the driver uses them: the global registers, the
// voice processor's PIO methods, the bit fields of a voice's configuration, and the structures the voice processor
// reads from memory (voices, scatter-gather entries, notifiers). Offsets and values describe the hardware
// (https://xboxdevwiki.net/APU and observation of the hardware); only what the driver uses is here.

#pragma once

#include <cstddef>
#include <cstdint>

namespace xodk::audio::apu {

// --- Address space

inline constexpr uintptr_t APU_REGISTERS = 0xFE800000;
// The voice processor's PIO methods, and the global (GP) and encode (EP) DSPs' register blocks.
inline constexpr uint32_t VOICE_PROCESSOR = 0x00020000;
inline constexpr uint32_t GLOBAL_PROCESSOR = 0x00030000;
inline constexpr uint32_t ENCODE_PROCESSOR = 0x00050000;
inline constexpr uintptr_t AC97_REGISTERS = 0xFEC00000;
inline constexpr uint32_t APU_INTERRUPT_LINE = 5;

// --- Global registers

inline constexpr uint32_t INTERRUPT_STATUS = 0x1000;
inline constexpr uint32_t INTERRUPT_ENABLE = 0x1004;
inline constexpr uint32_t INTERRUPT_GLOBAL = 1u << 0;
inline constexpr uint32_t INTERRUPT_FRONT_END_TRAP = 1u << 4;
inline constexpr uint32_t INTERRUPT_FRONT_END_NOTIFY = 1u << 5;
inline constexpr uint32_t INTERRUPT_FRONT_END_VOICE = 1u << 6;

// The front end, which takes the PIO methods: its method mode and why it trapped. Trapped is the mode it reads while it
// waits at a method for software to release it (halted, then free running); it takes no method until then.
inline constexpr uint32_t FRONT_END_CONTROL = 0x1100;
inline constexpr uint32_t FRONT_END_METHOD_MODE = 0x000000E0;
inline constexpr uint32_t FRONT_END_METHOD_MODE_FREE_RUNNING = 0x00000000;
inline constexpr uint32_t FRONT_END_METHOD_MODE_HALTED = 0x00000080;
inline constexpr uint32_t FRONT_END_METHOD_MODE_TRAPPED = 0x000000E0;
// The value FRONT_END_CONTROL holds while the front end is programmed: halted.
inline constexpr uint32_t FRONT_END_SET_UP = 0x00000088;
// The trap enables a running front end has on top of that.
inline constexpr uint32_t FRONT_END_TRAP_ENABLES = 0x00001007;
inline constexpr uint32_t FRONT_END_TRAP_REASON = 0x00000F00;
inline constexpr uint32_t FRONT_END_TRAP_REASON_REQUESTED = 0x00000F00;
inline constexpr uint32_t FRONT_END_NOTIFIER_ADDRESS = 0x115C;
// The method and parameter a trap stopped at.
inline constexpr uint32_t FRONT_END_TRAPPED_METHOD = 0x1300;
inline constexpr uint32_t FRONT_END_TRAPPED_PARAMETER = 0x1304;
// The methods that trap on purpose; the voice processor's "voice idle" message is one.
inline constexpr uint32_t FRONT_END_TRAP_FORCE0 = 0x1500;
inline constexpr uint32_t FRONT_END_TRAP_FORCE1 = 0x1504;
inline constexpr uint32_t FRONT_END_TRAP_IDLE_VOICE = 1u << 15;
// The method the voice processor sends the front end when a voice goes idle.
inline constexpr uint32_t IDLE_VOICE_METHOD = 0x8000;

inline constexpr uint32_t SOUND_ENGINE_CONTROL = 0x2000;
// The setup engine's mode: off when 0.
inline constexpr uint32_t SOUND_ENGINE_MODE = 0x00000018;
inline constexpr uint32_t GLOBAL_SAMPLE_COUNT = 0x200C;
// The memory the voice processor reads: voices, buffer scatter-gather entries, stream segment lists, HRTF filters.
inline constexpr uint32_t VOICE_ARRAY_ADDRESS = 0x202C;
inline constexpr uint32_t BUFFER_ENTRIES_ADDRESS = 0x2030;
inline constexpr uint32_t STREAM_SEGMENTS_ADDRESS = 0x2034;
inline constexpr uint32_t HRTF_TARGETS_ADDRESS = 0x2038;
inline constexpr uint32_t HRTF_CURRENTS_ADDRESS = 0x203C;
// The global DSP's program scatter-gather entries and output FIFO entries.
inline constexpr uint32_t GP_PROGRAM_ENTRIES_ADDRESS = 0x2040;
inline constexpr uint32_t GP_FIFO_ENTRIES_ADDRESS = 0x2044;
inline constexpr uint32_t GP_PROGRAM_ENTRY_LIMIT = 0x20D4;
inline constexpr uint32_t GP_FIFO_ENTRY_LIMIT = 0x20D8;
inline constexpr uint32_t GP_OUTPUT_FIFO0_BASE = 0x3024;
inline constexpr uint32_t GP_OUTPUT_FIFO0_END = 0x3028;

// The voice lists (2D, 3D, multipass): the top of each, and the voice the processor is on and goes to next.
inline constexpr uint32_t TOP_VOICE_2D = 0x2054;
inline constexpr uint32_t CURRENT_VOICE_2D = 0x2058;
inline constexpr uint32_t NEXT_VOICE_2D = 0x205C;
inline constexpr uint32_t TOP_VOICE_3D = 0x2060;
inline constexpr uint32_t CURRENT_VOICE_3D = 0x2064;
inline constexpr uint32_t NEXT_VOICE_3D = 0x2068;
inline constexpr uint32_t TOP_VOICE_MULTIPASS = 0x206C;
inline constexpr uint32_t CURRENT_VOICE_MULTIPASS = 0x2070;
inline constexpr uint32_t NEXT_VOICE_MULTIPASS = 0x2074;
inline constexpr uint32_t NO_VOICE = 0xFFFF;

// The GP's other output FIFOs (base, end, current; 16 bytes apart from FIFO 0's) and FIFO 0's current position.
inline constexpr uint32_t GP_OUTPUT_FIFO0_CURRENT = 0x302C;
inline constexpr uint32_t GP_OUTPUT_FIFO_STRIDE = 0x10;
inline constexpr uint32_t GP_OUTPUT_FIFOS = 4;

// A DSP's memory windows (in its own block): X memory (MIXBUF from word $1400 on) and Y memory, a word in 4 bytes.
inline constexpr uint32_t GP_X_MEMORY = 0x0000;
inline constexpr uint32_t GP_Y_MEMORY = 0x6000;
// A DSP's reset register (in its own block): out of reset, and the DSP core running.
inline constexpr uint32_t DSP_RESET = 0xFFFC;
inline constexpr uint32_t DSP_RESET_RELEASE = 1u << 0;
inline constexpr uint32_t DSP_RESET_RUN = 1u << 1;

// --- Voice processor PIO methods (from VOICE_PROCESSOR)

// The free space in the PIO FIFO, in bytes (the FIFO holds 32 words).
inline constexpr uint32_t PIO_FREE = 0x0010;
inline constexpr uint32_t PIO_FIFO_WORDS = 32;
inline constexpr uint32_t PIO_SYNCHRONISE = 0x0104;
inline constexpr uint32_t PIO_SYNCHRONISE_REQUEST = 2;
// Voice processing: 0 off, 1 on.
inline constexpr uint32_t PIO_SET_PROCESSING = 0x010C;
inline constexpr uint32_t PIO_SET_ANTECEDENT_VOICE = 0x0120;
inline constexpr uint32_t ANTECEDENT_HANDLE = 0x0000FFFF;
inline constexpr uint32_t ANTECEDENT_LIST = 0x00030000;
inline constexpr uint32_t ANTECEDENT_LIST_TOP_2D = 1;
inline constexpr uint32_t ANTECEDENT_LIST_TOP_3D = 2;
inline constexpr uint32_t PIO_VOICE_ON = 0x0124;
// The envelopes VOICE_ON starts, and their first phase.
inline constexpr uint32_t VOICE_ON_AMPLITUDE_ENVELOPE = 0xF0000000;
inline constexpr uint32_t VOICE_ON_FILTER_ENVELOPE = 0x0F000000;
inline constexpr uint32_t ENVELOPE_PHASE_DELAY = 1;
inline constexpr uint32_t PIO_VOICE_OFF = 0x0128;
inline constexpr uint32_t PIO_VOICE_RELEASE = 0x012C;
inline constexpr uint32_t PIO_VOICE_PAUSE = 0x0140;
inline constexpr uint32_t VOICE_PAUSE_PAUSED = 1u << 18;
inline constexpr uint32_t PIO_SET_CURRENT_HRTF_ENTRY = 0x0160;
inline constexpr uint32_t PIO_SET_CURRENT_SEGMENT_PAGE = 0x0190;
inline constexpr uint32_t SEGMENT_PAGE = 0x003FFFC0;
inline constexpr uint32_t PIO_SET_SUBMIX_HEADROOM = 0x0200;
inline constexpr uint32_t PIO_SET_HRTF_HEADROOM = 0x0280;
inline constexpr uint32_t PIO_SET_HRTF_SUBMIXES = 0x02C0;
inline constexpr uint32_t PIO_SET_CURRENT_VOICE = 0x02F8;
inline constexpr uint32_t PIO_VOICE_LOCK = 0x02FC;
inline constexpr uint32_t PIO_SET_VOICE_BINS = 0x0300;
inline constexpr uint32_t PIO_SET_VOICE_FORMAT = 0x0304;
inline constexpr uint32_t PIO_SET_VOICE_ENVELOPE0 = 0x0308;
inline constexpr uint32_t PIO_SET_VOICE_AMPLITUDE_ENVELOPE = 0x030C;
inline constexpr uint32_t PIO_SET_VOICE_ENVELOPE1 = 0x0310;
inline constexpr uint32_t PIO_SET_VOICE_FILTER_ENVELOPE = 0x0314;
inline constexpr uint32_t PIO_SET_VOICE_MISCELLANEOUS = 0x0318;
inline constexpr uint32_t PIO_SET_VOICE_HRTF_TARGET = 0x031C;
inline constexpr uint32_t PIO_SET_VOICE_SEGMENTS_A = 0x0320;
inline constexpr uint32_t PIO_SET_VOICE_SEGMENTS_B = 0x035C;
inline constexpr uint32_t VOICE_SEGMENTS_BASE = 0xFFFFFF00;
inline constexpr uint32_t VOICE_SEGMENTS_COUNT = 0x000000FF;
// Two voice methods the driver clears when it sets a voice up; their purpose is not known.
inline constexpr uint32_t PIO_VOICE_UNKNOWN_350 = 0x0350;
inline constexpr uint32_t PIO_VOICE_UNKNOWN_370 = 0x0370;
inline constexpr uint32_t PIO_SET_VOICE_VOLUME_A = 0x0360;
inline constexpr uint32_t PIO_SET_VOICE_VOLUME_B = 0x0364;
inline constexpr uint32_t PIO_SET_VOICE_VOLUME_C = 0x0368;
inline constexpr uint32_t PIO_SET_VOICE_LFO_ENVELOPE = 0x036C;
inline constexpr uint32_t PIO_SET_VOICE_FILTER_A = 0x0374;
inline constexpr uint32_t PIO_SET_VOICE_FILTER_B = 0x0378;
inline constexpr uint32_t PIO_SET_VOICE_PITCH = 0x037C;
inline constexpr uint32_t PIO_SET_VOICE_BUFFER_BASE = 0x03A0;
inline constexpr uint32_t PIO_SET_VOICE_BUFFER_LOOP_OFFSET = 0x03A4;
inline constexpr uint32_t PIO_SET_VOICE_BUFFER_CURRENT_OFFSET = 0x03D8;
inline constexpr uint32_t PIO_SET_VOICE_BUFFER_END_OFFSET = 0x03DC;
inline constexpr uint32_t PIO_SET_HRIR = 0x0400;
inline constexpr uint32_t PIO_SET_HRIR_LAST = 0x043C;
inline constexpr uint32_t PIO_SET_SEGMENT_ADDRESS = 0x0600;
inline constexpr uint32_t PIO_SET_SEGMENT_LENGTH = 0x0604;
inline constexpr uint32_t PIO_SET_CURRENT_INPUT_ENTRY = 0x0804;
inline constexpr uint32_t PIO_SET_INPUT_ENTRY_ADDRESS = 0x0808;
inline constexpr uint32_t PIO_SET_OUTPUT_BUFFER_BASE = 0x1000;
inline constexpr uint32_t PIO_SET_OUTPUT_BUFFER_LENGTH = 0x1004;
inline constexpr uint32_t PIO_SET_CURRENT_OUTPUT_ENTRY = 0x1800;
inline constexpr uint32_t PIO_SET_OUTPUT_ENTRY_ADDRESS = 0x1808;

// --- A voice's configuration words (the PIO_SET_VOICE_ methods and HardwareVoice)

// Bins: the mixbin each of volumes 0-5 goes to (6 and 7 are in the format word).
inline constexpr uint32_t BINS_VOLUME0 = 0x1Fu << 0;
inline constexpr uint32_t BINS_VOLUME1 = 0x1Fu << 5;
inline constexpr uint32_t BINS_VOLUME2 = 0x1Fu << 10;
inline constexpr uint32_t BINS_VOLUME3 = 0x1Fu << 16;
inline constexpr uint32_t BINS_VOLUME4 = 0x1Fu << 21;
inline constexpr uint32_t BINS_VOLUME5 = 0x1Fu << 26;

inline constexpr uint32_t FORMAT_BIN_VOLUME6 = 0x1Fu << 0;
inline constexpr uint32_t FORMAT_BIN_VOLUME7 = 0x1Fu << 5;
inline constexpr uint32_t FORMAT_HEADROOM = 0x7u << 13;
inline constexpr uint32_t FORMAT_SAMPLES_PER_BLOCK = 0x1Fu << 16;
// Persist: the voice stays on the list when it runs out of data (streams).
inline constexpr uint32_t FORMAT_PERSIST = 1u << 23;
// Data type: stream segments instead of one buffer.
inline constexpr uint32_t FORMAT_STREAM = 1u << 24;
inline constexpr uint32_t FORMAT_LOOP = 1u << 25;
inline constexpr uint32_t FORMAT_STEREO = 1u << 27;
inline constexpr uint32_t FORMAT_SAMPLE_SIZE = 0x3u << 28;
inline constexpr uint32_t SAMPLE_SIZE_U8 = 0;
inline constexpr uint32_t SAMPLE_SIZE_S16 = 1;
inline constexpr uint32_t SAMPLE_SIZE_S24 = 2;
inline constexpr uint32_t SAMPLE_SIZE_S32 = 3;
inline constexpr uint32_t FORMAT_CONTAINER_SIZE = 0x3u << 30;
inline constexpr uint32_t CONTAINER_SIZE_8 = 0;
inline constexpr uint32_t CONTAINER_SIZE_16 = 1;
inline constexpr uint32_t CONTAINER_SIZE_ADPCM = 2;
inline constexpr uint32_t CONTAINER_SIZE_32 = 3;

// The envelopes, in 512-sample units: the amplitude envelope's attack and delay (envelope 0), decay, hold and sustain
// (amplitude envelope word), release (LFO/envelope word); the filter envelope's in envelope 1, the filter envelope
// word and the miscellaneous word, with the same fields.
inline constexpr uint32_t ENVELOPE_ATTACK = 0xFFFu << 0;
inline constexpr uint32_t ENVELOPE_DELAY = 0xFFFu << 12;
inline constexpr uint32_t ENVELOPE_DECAY = 0xFFFu << 0;
inline constexpr uint32_t ENVELOPE_HOLD = 0xFFFu << 12;
inline constexpr uint32_t ENVELOPE_SUSTAIN = 0xFFu << 24;
inline constexpr uint32_t ENVELOPE_RELEASE = 0xFFFu << 0;

// The miscellaneous word: the filter mode, the filter's Q, and the notification interrupt.
inline constexpr uint32_t MISCELLANEOUS_FILTER_MODE = 0x3u << 16;
inline constexpr uint32_t MISCELLANEOUS_FILTER_Q = 0x7u << 18;
inline constexpr uint32_t MISCELLANEOUS_NOTIFY = 1u << 23;

// Volumes: 12-bit attenuations in 1/64 dB; volumes 6 and 7 are split over the three words, 4 bits each.
inline constexpr uint32_t VOLUME_A_VOLUME0 = 0x0000FFF0;
inline constexpr uint32_t VOLUME_A_VOLUME1 = 0xFFF00000;
inline constexpr uint32_t VOLUME_A_VOLUME6_BITS0 = 0x0000000F;
inline constexpr uint32_t VOLUME_A_VOLUME7_BITS0 = 0x000F0000;
inline constexpr uint32_t VOLUME_B_VOLUME2 = 0x0000FFF0;
inline constexpr uint32_t VOLUME_B_VOLUME3 = 0xFFF00000;
inline constexpr uint32_t VOLUME_B_VOLUME6_BITS4 = 0x0000000F;
inline constexpr uint32_t VOLUME_B_VOLUME7_BITS4 = 0x000F0000;
inline constexpr uint32_t VOLUME_C_VOLUME4 = 0x0000FFF0;
inline constexpr uint32_t VOLUME_C_VOLUME5 = 0xFFF00000;
inline constexpr uint32_t VOLUME_C_VOLUME6_BITS8 = 0x0000000F;
inline constexpr uint32_t VOLUME_C_VOLUME7_BITS8 = 0x000F0000;
inline constexpr uint32_t VOLUME_MUTE = 0xFFF;

// The filter coefficients: two 16-bit coefficients a word.
inline constexpr uint32_t FILTER_LOW = 0x0000FFFF;
inline constexpr uint32_t FILTER_HIGH = 0xFFFF0000;

// The pitch word: the pitch (4096 per octave from 48 kHz) and the next voice on the voice's list.
inline constexpr uint32_t PITCH_PITCH = 0xFFFF0000;
inline constexpr uint32_t PITCH_NEXT_VOICE = 0x0000FFFF;

// The voice processor's state words: a voice not yet started, the current and end offsets in blocks.
inline constexpr uint32_t STATE_NEW_VOICE = 1u << 20;
inline constexpr uint32_t OFFSET_CURRENT = 0x00FFFFFF;
inline constexpr uint32_t NEXT_END_OFFSET = 0x00FFFFFF;

// --- Limits

inline constexpr uint32_t MAX_VOICES = 256;
// Voices 0-63 are the 3D (HRTF) voices.
inline constexpr uint32_t MAX_3D_VOICES = 64;
inline constexpr uint32_t SEGMENTS_PER_LIST = 16;
inline constexpr uint32_t SEGMENT_LISTS_PER_VOICE = 2;
inline constexpr uint32_t SEGMENTS_PER_VOICE = SEGMENTS_PER_LIST * SEGMENT_LISTS_PER_VOICE;
inline constexpr uint32_t MAX_BUFFER_ENTRIES = 2048;
// Notifiers: two global ones, then four per voice (the first two for the voice's segment lists A and B).
inline constexpr uint32_t FIRST_VOICE_NOTIFIER = 2;
inline constexpr uint32_t NOTIFIERS_PER_VOICE = 4;
inline constexpr uint32_t NOTIFIER_COUNT = FIRST_VOICE_NOTIFIER + MAX_VOICES * NOTIFIERS_PER_VOICE;
inline constexpr uint8_t NOTIFICATION_DONE = 0x01;
inline constexpr uint8_t NOTIFICATION_IN_PROGRESS = 0x80;
// One encode processor frame (256 samples at 48 kHz), in microseconds.
inline constexpr uint32_t FRAME_MICROSECONDS = 5333;

// --- Structures in memory

// A scatter-gather entry or stream segment: a physical address, and a length with format bits.
struct [[gnu::packed]] PrdEntry {
    uint32_t physicalAddress;
    uint32_t lengthAndFormat;
};

static_assert(sizeof(PrdEntry) == 8);

// A notifier: the voice processor writes its status byte.
struct [[gnu::packed]] Notifier {
    uint8_t reserved[15];
    uint8_t status;
};

static_assert(sizeof(Notifier) == 16);

// A voice as the voice processor keeps it in memory: its configuration, the processor's state, and its targets.
struct [[gnu::packed]] HardwareVoice {
    uint32_t bins;
    uint32_t format;
    uint32_t envelope0;
    uint32_t amplitudeEnvelope;
    uint32_t envelope1;
    uint32_t filterEnvelope;
    uint32_t miscellaneous;
    uint32_t hrtfTarget;
    uint32_t reserved0[13];
    uint32_t state;
    uint32_t currentOffset;
    uint32_t next;
    uint32_t volumeA;
    uint32_t volumeB;
    uint32_t volumeC;
    uint32_t lfoEnvelope;
    uint32_t reserved1;
    uint32_t filterA;
    uint32_t filterB;
    uint32_t pitch;
};

static_assert(sizeof(HardwareVoice) == 128);
static_assert(offsetof(HardwareVoice, state) == 0x54);
static_assert(offsetof(HardwareVoice, pitch) == 0x7C);

// HRTF filter memory: 64-byte targets (two a 3D voice) and 128-byte current states (one a 3D voice).
inline constexpr uint32_t HRTF_TARGETS_PER_VOICE = 2;
inline constexpr uint32_t HRTF_TARGET_BYTES = 0x40;
inline constexpr uint32_t HRTF_CURRENT_BYTES = 0x80;

}  // namespace xodk::audio::apu
