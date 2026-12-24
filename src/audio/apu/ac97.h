// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 Ryzee119
// SPDX-FileCopyrightText: 2026 XODK contributors

// The MCPX's AC97 controller as the driver uses it: the codec's mixer registers and the bus master that plays the GP
// DSP's output buffer to the analogue (PCM out) and digital (S/PDIF) outputs, and the two input bus masters (PCM in,
// microphone) only so that one left running can be stopped. From the AC97 2.1 specification
// (https://web.archive.org/web/20260416043004/https://www.alsa-project.org/files/pub/datasheets/intel/ac97r21.pdf) and
// AMD's 8111 data book (https://web.archive.org/web/20060322081039/http://www.amd.com/us-en/assets/content_type/
// white_papers_and_tech_docs/24467.pdf).

#pragma once

#include <cstddef>
#include <cstdint>

namespace xodk::audio::apu {

inline constexpr uint32_t AC97_MIXER = 0x000;
inline constexpr uint32_t AC97_BUS_MASTER = 0x100;

// A bus master's descriptor list: the index registers count to 31 and wrap, and past the last valid descriptor the
// MCPX keeps reading the list's other entries (the nxdk fork's hal/audio finding), so every entry must be valid.
inline constexpr uint32_t AC97_DESCRIPTORS = 32;

// A bus master buffer descriptor.
struct alignas(8) Ac97Descriptor {
    uint32_t physicalAddress;
    uint16_t sampleCount;
    uint16_t control;  // bit 15: interrupt on completion; bit 14: last in the stream
};

// The codec's mixer registers the driver sets (volumes in 1.5 dB steps, left in the high byte).
struct [[gnu::packed]] Ac97Mixer {
    uint8_t reserved0[0x02];
    volatile uint16_t masterVolume;     // 0x02
    uint8_t reserved1[0x14];
    volatile uint16_t pcmOutVolume;     // 0x18
    uint8_t reserved2[0x0C];
    volatile uint16_t powerDownControl; // 0x26
};

static_assert(sizeof(Ac97Mixer) == 0x28);

struct [[gnu::packed]] Ac97BusMaster {
    uint8_t reserved0[0x06];
    volatile uint8_t pcmInStatus;             // 0x06, low byte (AC97_STATUS_*)
    uint8_t reserved6[0x04];
    volatile uint8_t pcmInControl;            // 0x0B
    uint8_t reserved7[0x04];
    volatile uint32_t pcmOutDescriptors;      // 0x10
    volatile uint8_t pcmOutCurrentIndex;      // 0x14
    volatile uint8_t pcmOutLastValidIndex;    // 0x15
    volatile uint8_t pcmOutStatus;            // 0x16, low byte (AC97_STATUS_*)
    uint8_t reserved1;
    volatile uint16_t pcmOutSamplesLeft;      // 0x18, the samples of the current descriptor still to play
    uint8_t reserved2;
    volatile uint8_t pcmOutControl;           // 0x1B
    uint8_t reserved3[0x0A];
    volatile uint8_t microphoneStatus;        // 0x26, low byte (AC97_STATUS_*)
    uint8_t reserved8[0x04];
    volatile uint8_t microphoneControl;       // 0x2B
    volatile uint32_t globalControl;          // 0x2C
    volatile uint32_t globalStatus;           // 0x30
    volatile uint8_t codecAccess;             // 0x34, the codec access semaphore: reading it takes it (bit 0 was clear)
    uint8_t reserved4[0x3B];
    volatile uint32_t spdifDescriptors;       // 0x70
    volatile uint8_t spdifCurrentIndex;       // 0x74
    volatile uint8_t spdifLastValidIndex;     // 0x75
    volatile uint8_t spdifStatus;             // 0x76, low byte (AC97_STATUS_*)
    uint8_t reserved5[0x04];
    volatile uint8_t spdifControl;            // 0x7B
    volatile uint32_t mcpxControl;            // 0x7C, MCPX specific
};

static_assert(sizeof(Ac97BusMaster) == 0x80);
static_assert(offsetof(Ac97BusMaster, pcmOutStatus) == 0x16 && offsetof(Ac97BusMaster, pcmOutControl) == 0x1B);
static_assert(offsetof(Ac97BusMaster, pcmOutSamplesLeft) == 0x18 && offsetof(Ac97BusMaster, globalControl) == 0x2C);
static_assert(offsetof(Ac97BusMaster, codecAccess) == 0x34 && offsetof(Ac97BusMaster, spdifDescriptors) == 0x70);
static_assert(offsetof(Ac97BusMaster, pcmInStatus) == 0x06 && offsetof(Ac97BusMaster, pcmInControl) == 0x0B);
static_assert(offsetof(Ac97BusMaster, microphoneStatus) == 0x26 && offsetof(Ac97BusMaster, microphoneControl) == 0x2B);
static_assert(offsetof(Ac97BusMaster, spdifStatus) == 0x76 && offsetof(Ac97BusMaster, spdifControl) == 0x7B);

// The global control register: bit 1 releases the cold reset (the codec is held in reset while it is clear), bit 2
// asks for a warm reset, bit 3 shuts the AC-link off.
inline constexpr uint32_t AC97_GLOBAL_COLD_RESET_RELEASE = 0x00000002;
inline constexpr uint32_t AC97_GLOBAL_WARM_RESET = 0x00000004;
inline constexpr uint32_t AC97_GLOBAL_LINK_SHUT_OFF = 0x00000008;
// The global status register: the primary codec is ready.
inline constexpr uint32_t AC97_GLOBAL_CODEC_READY = 0x00000100;
inline constexpr uint8_t AC97_CODEC_ACCESS_TAKEN = 0x01;
inline constexpr uint16_t AC97_POWER_ALL_ON = 0x0000;
inline constexpr uint8_t AC97_BUS_MASTER_RUN = 0x01;
inline constexpr uint8_t AC97_BUS_MASTER_RESET = 0x02;
// A bus master's status: bit 0 reads set while its DMA is halted; writing ones clears the others (all of them at once).
inline constexpr uint8_t AC97_STATUS_HALTED = 0x01;
inline constexpr uint8_t AC97_STATUS_CLEAR_ALL = 0xFF;
// The value the MCPX's control register at 0x7C takes for output.
inline constexpr uint32_t AC97_MCPX_OUTPUT = 0x02000000;

}  // namespace xodk::audio::apu
