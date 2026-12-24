// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2005 Robin Mulloy
// SPDX-FileCopyrightText: 2006 Tom Burns
// SPDX-FileCopyrightText: 2006 Guillaume Lamonoca
// SPDX-FileCopyrightText: 2006 Richard Osborne
// SPDX-FileCopyrightText: 2017-2020 Jannik Vogel
// SPDX-FileCopyrightText: 2019 Lucas Jansson
// SPDX-FileCopyrightText: 2021 Kosmas Raptis
// SPDX-FileCopyrightText: 2021 GXTX
// SPDX-FileCopyrightText: 2021 Stefan Schmidt
// SPDX-FileCopyrightText: 2022 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// The video output on the kernel's AV calls (AvSetDisplayMode, AvSendTVEncoderOption) and the NV2A's CRTC and DAC
// registers: the modes each AV pack and TV standard allow, the framebuffer, the encoder's filters, the gamma ramp, and
// the vertical blank interrupt.

#include <atomic>
#include <cassert>
#include <cstring>
#include <thread>
#include <chrono>
#include <mutex>
#include <xodk/debug/output.hpp>
#include <xodk/graphics/video.hpp>
#include "graphics/video/video_private.h"
#include "runtime/kernel/kernel.h"

namespace xodk::graphics::video {

namespace {

// --- The NV2A's registers

constexpr uintptr_t GPU_REGISTERS = 0xFD000000;
constexpr uint32_t PMC_INTERRUPT_ENABLE = 0x00000140;
constexpr uint32_t PMC_INTERRUPT_ENABLE_DISABLED = 0;
constexpr uint32_t PMC_INTERRUPT_ENABLE_HARDWARE = 1;
constexpr uint32_t PCRTC_INTERRUPT = 0x00600100;
constexpr uint32_t PCRTC_INTERRUPT_VERTICAL_BLANK_RESET = 1;
constexpr uint32_t PCRTC_INTERRUPT_ENABLE = 0x00600140;
constexpr uint32_t PCRTC_INTERRUPT_ENABLE_VERTICAL_BLANK = 1;
constexpr uint32_t PCRTC_START = 0x00600800;
constexpr uint32_t PCRTC_RASTER = 0x00600808;
constexpr uint32_t DAC_WRITE_ADDRESS = 0x006813C8;
constexpr uint32_t DAC_PALETTE_DATA = 0x006813C9;
constexpr uint32_t CRTC_INDEX = 0x006013D4;
constexpr uint32_t CRTC_DATA = 0x006013D5;

// The CRTC registers that give the layout of the picture on screen: the pitch in 8-byte units (low bits, bits 3-5 in
// the middle register's top bits, bit 6 in the high register's bit 5) and the pixel depth code (0 with the display off,
// 2 for 15 and 16 bits a pixel, 3 for 32), behind the extended registers' lock.
constexpr uint8_t CRTC_LOCK = 0x1F;
constexpr uint8_t CRTC_UNLOCK_VALUE = 0x57;
constexpr uint8_t CRTC_PITCH_LOW = 0x13;
constexpr uint8_t CRTC_PITCH_MIDDLE = 0x19;
constexpr uint8_t CRTC_PITCH_MIDDLE_BITS = 0xE0;
constexpr uint8_t CRTC_PITCH_HIGH = 0x25;
constexpr uint8_t CRTC_PITCH_HIGH_BIT = 0x20;
constexpr uint8_t CRTC_PIXEL_DEPTH = 0x28;
constexpr uint8_t CRTC_PIXEL_DEPTH_BITS = 0x7F;
constexpr uint8_t PIXEL_DEPTH_16 = 2;
constexpr uint8_t PIXEL_DEPTH_32 = 3;

// Physical memory is mapped from here, so a physical framebuffer address is read there.
constexpr uintptr_t CONTIGUOUS_MAPPING = 0x80000000;

// The interrupt line of the NV2A (the vertical blank among its sources).
constexpr ULONG GPU_INTERRUPT_LINE = 3;

// The framebuffer address the CRTC takes: physical, so the top bit of the contiguous mapping is dropped.
constexpr uintptr_t PHYSICAL_ADDRESS_MASK = 0x7FFFFFFF;

volatile uint32_t &Register32(uint32_t offset)
{
    return *reinterpret_cast<volatile uint32_t *>(GPU_REGISTERS + offset);
}

volatile uint8_t &Register8(uint32_t offset)
{
    return *reinterpret_cast<volatile uint8_t *>(GPU_REGISTERS + offset);
}

PVOID GpuRegisters()
{
    return reinterpret_cast<PVOID>(GPU_REGISTERS);
}

// --- The TV encoder

// AvSendTVEncoderOption's options.
constexpr ULONG ENCODER_GET_SETTINGS = 6;
constexpr ULONG ENCODER_VIDEO_DISABLE = 9;
constexpr ULONG ENCODER_FLICKER_FILTER = 11;
constexpr ULONG ENCODER_ZERO_MODE = 12;
constexpr ULONG ENCODER_GET_MODE = 13;
constexpr ULONG ENCODER_SOFTEN_FILTER = 14;

// TV standards in the settings word.
constexpr uint32_t STANDARD_NTSC_M = 0x00000100;
constexpr uint32_t STANDARD_NTSC_J = 0x00000200;
constexpr uint32_t STANDARD_PAL = 0x00000300;

// The kernel's framebuffer formats.
constexpr ULONG FORMAT_A1R5G5B5 = 0x10;
constexpr ULONG FORMAT_R5G6B5 = 0x11;
constexpr ULONG FORMAT_A8R8G8B8 = 0x12;

// A mode a TV standard and AV pack allow, with the kernel's AV mode for it. The top bit of an HDTV pack's AV mode marks
// a progressive (or 1080i) HD mode.
struct ModeSetting {
    uint32_t avMode;
    int width;
    int height;
    int refreshHz;
    uint32_t standard;
    uint32_t avPack;
};

constexpr uint32_t AV_MODE_HD = 0x80000000;

// clang-format off
constexpr ModeSetting MODES[] = {
    {0x44030307, 640, 480, 50, STANDARD_PAL, AV_PACK_STANDARD},
    {0x44040408, 720, 480, 50, STANDARD_PAL, AV_PACK_STANDARD},
    {0x0401010B, 640, 480, 60, STANDARD_PAL, AV_PACK_STANDARD},
    {0x0402020C, 720, 480, 60, STANDARD_PAL, AV_PACK_STANDARD},
    {0x04010101, 640, 480, 60, STANDARD_NTSC_M, AV_PACK_STANDARD},
    {0x04020202, 720, 480, 60, STANDARD_NTSC_M, AV_PACK_STANDARD},
    {0x04010103, 640, 480, 60, STANDARD_NTSC_J, AV_PACK_STANDARD},
    {0x04020204, 720, 480, 60, STANDARD_NTSC_J, AV_PACK_STANDARD},

    {0x44030307, 640, 480, 50, STANDARD_PAL, AV_PACK_RFU},
    {0x44040408, 720, 480, 50, STANDARD_PAL, AV_PACK_RFU},
    {0x0401010B, 640, 480, 60, STANDARD_PAL, AV_PACK_RFU},
    {0x0402020C, 720, 480, 60, STANDARD_PAL, AV_PACK_RFU},
    {0x04010101, 640, 480, 60, STANDARD_NTSC_M, AV_PACK_RFU},
    {0x04020202, 720, 480, 60, STANDARD_NTSC_M, AV_PACK_RFU},
    {0x04010103, 640, 480, 60, STANDARD_NTSC_J, AV_PACK_RFU},
    {0x04020204, 720, 480, 60, STANDARD_NTSC_J, AV_PACK_RFU},

    {0x60030307, 640, 480, 50, STANDARD_PAL, AV_PACK_SCART},
    {0x60040408, 720, 480, 50, STANDARD_PAL, AV_PACK_SCART},
    {0x2001010B, 640, 480, 60, STANDARD_PAL, AV_PACK_SCART},
    {0x2002020C, 720, 480, 60, STANDARD_PAL, AV_PACK_SCART},
    {0x20010101, 640, 480, 60, STANDARD_NTSC_M, AV_PACK_SCART},
    {0x20020202, 720, 480, 60, STANDARD_NTSC_M, AV_PACK_SCART},
    {0x20010103, 640, 480, 60, STANDARD_NTSC_J, AV_PACK_SCART},
    {0x20020204, 720, 480, 60, STANDARD_NTSC_J, AV_PACK_SCART},

    {0x48030314, 640, 480, 50, STANDARD_PAL, AV_PACK_HDTV},       // 480i
    {0x48040415, 720, 480, 50, STANDARD_PAL, AV_PACK_HDTV},       // 480i
    {0x08010119, 640, 480, 60, STANDARD_PAL, AV_PACK_HDTV},       // 480i
    {0x0802021A, 720, 480, 60, STANDARD_PAL, AV_PACK_HDTV},       // 480i
    {0x0801010D, 640, 480, 60, STANDARD_NTSC_M, AV_PACK_HDTV},    // 480i
    {0x0802020E, 720, 480, 60, STANDARD_NTSC_M, AV_PACK_HDTV},    // 480i
    {0x88070701, 640, 480, 60, STANDARD_NTSC_M, AV_PACK_HDTV},    // 480p
    {0x88080801, 720, 480, 60, STANDARD_NTSC_M, AV_PACK_HDTV},    // 480p
    {0x880B0A02, 1280, 720, 60, STANDARD_NTSC_M, AV_PACK_HDTV},   // 720p
    {0x880E0C03, 1920, 1080, 60, STANDARD_NTSC_M, AV_PACK_HDTV},  // 1080i
    {0x0801010D, 640, 480, 60, STANDARD_NTSC_J, AV_PACK_HDTV},    // 480i
    {0x0802020E, 720, 480, 60, STANDARD_NTSC_J, AV_PACK_HDTV},    // 480i
    {0x88070701, 640, 480, 60, STANDARD_NTSC_J, AV_PACK_HDTV},    // 480p
    {0x88080801, 720, 480, 60, STANDARD_NTSC_J, AV_PACK_HDTV},    // 480p
    {0x880B0A02, 1280, 720, 60, STANDARD_NTSC_J, AV_PACK_HDTV},   // 720p
    {0x880E0C03, 1920, 1080, 60, STANDARD_NTSC_J, AV_PACK_HDTV},  // 1080i

    {0xC0060601, 640, 480, 60, STANDARD_NTSC_M, AV_PACK_VGA},
    {0xC0030303, 800, 600, 60, STANDARD_NTSC_M, AV_PACK_VGA},
    {0xC0040404, 1024, 768, 60, STANDARD_NTSC_M, AV_PACK_VGA},

    {0x44030307, 640, 480, 50, STANDARD_PAL, AV_PACK_SVIDEO},
    {0x44040408, 720, 480, 50, STANDARD_PAL, AV_PACK_SVIDEO},
    {0x0401010B, 640, 480, 60, STANDARD_PAL, AV_PACK_SVIDEO},
    {0x0402020C, 720, 480, 60, STANDARD_PAL, AV_PACK_SVIDEO},
    {0x04010101, 640, 480, 60, STANDARD_NTSC_M, AV_PACK_SVIDEO},
    {0x04020202, 720, 480, 60, STANDARD_NTSC_M, AV_PACK_SVIDEO},
    {0x04010103, 640, 480, 60, STANDARD_NTSC_J, AV_PACK_SVIDEO},
    {0x04020204, 720, 480, 60, STANDARD_NTSC_J, AV_PACK_SVIDEO},
};
// clang-format on

constexpr size_t MODE_COUNT = sizeof(MODES) / sizeof(MODES[0]);

// --- State

// The framebuffer StartMode made (null after ReleaseFramebuffer), and the one the display scans out (a title's own after
// SetFramebuffer); released, the mode's framebuffer is made again when GetFramebuffer is called.
uint8_t *framebufferMemory = nullptr;
uint8_t *framebuffer = nullptr;
bool framebufferReleased = false;
// Held while the mode's framebuffer is released or made again (the debug screen may draw from another thread), and the
// FramebufferUse objects alive, which keep it from being released.
std::mutex releaseLock;
std::atomic<int> framebufferUsers{0};
uint32_t encoderSettings = 0;
uint32_t currentAvMode = 0;
VideoMode currentMode = {};
int flickerLevel = 5;
bool flickerSet = false;
bool softenEnabled = false;
bool softenSet = false;
GammaRampEntry gammaRamp[GAMMA_RAMP_ENTRIES];
// Whether the pixel clock was seen running since the last mode set (PixelClockRuns).
bool pixelClockSeen = false;

// The vertical blank interrupt: its service routine queues a DPC that pulses the event the waiters wait on.
KINTERRUPT verticalBlankInterrupt;
KDPC verticalBlankDpc;
HANDLE verticalBlankEvent;
bool verticalBlankConnected = false;

void __stdcall WakeVerticalBlankWaiters(PKDPC, PVOID, PVOID, PVOID)
{
    NtPulseEvent(verticalBlankEvent, nullptr);
}

BOOLEAN __stdcall ServiceVerticalBlank(PKINTERRUPT, PVOID)
{
    if (Register32(PMC_INTERRUPT_ENABLE) == 0)
        return FALSE;
    Register32(PCRTC_INTERRUPT) = PCRTC_INTERRUPT_VERTICAL_BLANK_RESET;
    KeInsertQueueDpc(&verticalBlankDpc, nullptr, nullptr);
    return TRUE;
}

// Connects the vertical blank interrupt, with the vertical blank itself still masked. False when the interrupt is
// taken.
bool ConnectVerticalBlank()
{
    Register32(PMC_INTERRUPT_ENABLE) = PMC_INTERRUPT_ENABLE_DISABLED;
    Register32(PCRTC_INTERRUPT_ENABLE) = 0;
    Register32(PCRTC_INTERRUPT) = PCRTC_INTERRUPT_VERTICAL_BLANK_RESET;
    KIRQL irql;
    ULONG vector = HalGetInterruptVector(GPU_INTERRUPT_LINE, &irql);
    NtCreateEvent(&verticalBlankEvent, nullptr, NotificationEvent, FALSE);
    KeInitializeDpc(&verticalBlankDpc, WakeVerticalBlankWaiters, nullptr);
    KeInitializeInterrupt(&verticalBlankInterrupt, ServiceVerticalBlank, nullptr, vector, irql, LevelSensitive, TRUE);
    bool connected = KeConnectInterrupt(&verticalBlankInterrupt) != FALSE;
    Register32(PMC_INTERRUPT_ENABLE) = PMC_INTERRUPT_ENABLE_HARDWARE;
    return connected;
}

// The refresh to use for DEFAULT_REFRESH_HZ: PAL consoles have a 50/60 Hz setting, the others are 60 Hz.
int DefaultRefreshHz(uint32_t settings)
{
    bool pal = (settings & ENCODER_STANDARD) == STANDARD_PAL;
    if (pal && (settings & ENCODER_60HZ) == 0)
        return 50;
    return 60;
}

// Whether the console's settings allow mode on its HDTV pack: with 480p on, the 480i modes are left out (so a 480p
// one is picked); each HD mode needs its setting.
bool HdtvAllows(const ModeSetting &mode, uint32_t settings)
{
    bool hd = (mode.avMode & AV_MODE_HD) != 0;
    bool allow480p = (settings & ENCODER_480P) != 0;
    if (mode.height == 480)
        return hd == allow480p;
    if (mode.height == 720 && hd)
        return (settings & ENCODER_720P) != 0;
    if (mode.height == 1080 && hd)
        return (settings & ENCODER_1080I) != 0;
    return true;
}

// The index of the next mode from first on that settings allow at refreshHz; MODE_COUNT when there is none.
size_t FindMode(size_t first, uint32_t settings, int refreshHz)
{
    uint32_t avPack = settings & ENCODER_AV_PACK;
    uint32_t standard = settings & ENCODER_STANDARD;
    bool pal = standard == STANDARD_PAL;
    for (size_t index = first; index < MODE_COUNT; index++) {
        const ModeSetting &mode = MODES[index];
        if (mode.avPack != avPack || mode.standard != standard || mode.refreshHz != refreshHz)
            continue;
        if (!pal && avPack == AV_PACK_HDTV && !HdtvAllows(mode, settings))
            continue;
        return index;
    }
    return MODE_COUNT;
}

// Whether avMode at height lines is progressive: the HD modes but 1080i.
bool IsProgressiveMode(uint32_t avMode, int height)
{
    return (avMode & AV_MODE_HD) != 0 && height != 1080;
}

ULONG FormatOf(int bitsPerPixel)
{
    switch (bitsPerPixel) {
    case 15:
        return FORMAT_A1R5G5B5;
    case 16:
        return FORMAT_R5G6B5;
    default:
        assert(bitsPerPixel == 32);
        return FORMAT_A8R8G8B8;
    }
}

// The bytes of a framebuffer of width x height at bitsPerPixel.
size_t ScreenBytes(int width, int height, int bitsPerPixel)
{
    return static_cast<size_t>(width) * ((bitsPerPixel + 7) / 8) * height;
}

// A new framebuffer of bytes, a copy of picture or black, or null when there is no contiguous memory for it.
uint8_t *MakeFramebuffer(size_t bytes, const uint8_t *picture = nullptr)
{
    auto *memory = static_cast<uint8_t *>(MmAllocateContiguousMemoryEx(bytes, 0, PHYSICAL_ADDRESS_MASK, PAGE_SIZE, PAGE_READWRITE | PAGE_WRITECOMBINE));
    if (memory == nullptr)
        return nullptr;
    if (picture != nullptr)
        memcpy(memory, picture, bytes);
    else
        memset(memory, 0, bytes);
    FlushFramebuffer();
    return memory;
}

uint8_t ReadCrtc(uint8_t index)
{
    Register8(CRTC_INDEX) = index;
    return Register8(CRTC_DATA);
}

// The picture the display shows when it has pitch and the depth of bitsPerPixel and its memory holds bytes (the
// splash of the kernel or the previous title, or this title's framebuffer); null when there is none of that layout.
const uint8_t *FindShownPicture(int pitch, int bitsPerPixel, size_t bytes)
{
    uintptr_t start = Register32(PCRTC_START) & PHYSICAL_ADDRESS_MASK;
    if (start == 0)
        return nullptr;
    uint8_t savedIndex = Register8(CRTC_INDEX);
    Register8(CRTC_INDEX) = CRTC_LOCK;
    Register8(CRTC_DATA) = CRTC_UNLOCK_VALUE;
    uint32_t units = ReadCrtc(CRTC_PITCH_LOW);
    units |= static_cast<uint32_t>(ReadCrtc(CRTC_PITCH_MIDDLE) & CRTC_PITCH_MIDDLE_BITS) << 3;
    units |= static_cast<uint32_t>(ReadCrtc(CRTC_PITCH_HIGH) & CRTC_PITCH_HIGH_BIT) << 6;
    uint8_t depth = ReadCrtc(CRTC_PIXEL_DEPTH) & CRTC_PIXEL_DEPTH_BITS;
    Register8(CRTC_INDEX) = savedIndex;
    if (units * 8 != static_cast<uint32_t>(pitch) || depth != (bitsPerPixel == 32 ? PIXEL_DEPTH_32 : PIXEL_DEPTH_16))
        return nullptr;
    auto *picture = reinterpret_cast<const uint8_t *>(CONTIGUOUS_MAPPING | start);
    if (MmQueryAllocationSize(const_cast<uint8_t *>(picture)) < bytes)
        return nullptr;
    return picture;
}

// --- A mode change a quick reboot cut short

// How long the raster position may stand still before the pixel clock counts as stopped, in microseconds, checked
// every PIXEL_CLOCK_WAIT_STEP: a line of the slowest mode (576i) takes 64.
constexpr uint32_t PIXEL_CLOCK_TIMEOUT = 2'000;
constexpr uint32_t PIXEL_CLOCK_WAIT_STEP = 10;

// Whether the pixel clock runs. The TV encoder supplies it, and the CRTC counts its lines on it, through the vertical
// blank too, so the raster position moves within a line's time. An encoder in reset supplies none: a mode change
// starts with that reset, and a quick reboot can cut it there.
bool PixelClockRuns()
{
    uint32_t position = Register32(PCRTC_RASTER);
    for (uint32_t waited = 0; waited < PIXEL_CLOCK_TIMEOUT; waited += PIXEL_CLOCK_WAIT_STEP) {
        if (Register32(PCRTC_RASTER) != position)
            return true;
        KeStallExecutionProcessor(PIXEL_CLOCK_WAIT_STEP);
    }
    return Register32(PCRTC_RASTER) != position;
}

// Whether the display runs avMode as the kernel left it after a whole mode change: the kernel's mode word is avMode,
// the CRTC's pixel depth is set and the pixel clock runs. The kernel keeps its mode word across a quick reboot and
// writes it at the end of a mode change, which begins with the display off (pixel depth 0) and the encoder in reset:
// cut in between, the word still names the mode before, with the hardware part-way into another.
bool DisplayRunsMode(uint32_t avMode)
{
    ULONG kernelMode = 0;
    AvSendTVEncoderOption(GpuRegisters(), ENCODER_GET_MODE, 0, &kernelMode);
    if (kernelMode != avMode)
        return false;
    uint8_t savedIndex = Register8(CRTC_INDEX);
    Register8(CRTC_INDEX) = CRTC_LOCK;
    Register8(CRTC_DATA) = CRTC_UNLOCK_VALUE;
    uint8_t depth = ReadCrtc(CRTC_PIXEL_DEPTH) & CRTC_PIXEL_DEPTH_BITS;
    Register8(CRTC_INDEX) = savedIndex;
    return depth != 0 && PixelClockRuns();
}

// --- The picture a title leaves for the next one

// The block the kernel keeps across the reboot into the next title (AvSetSavedDataAddress): a 64-byte surface header,
// then the pixels at a pitch of the width's bytes rounded up to 64. The kernel reads only the pixels' physical address, and moves the
// block to low memory before the next title starts; the next title shows it until its first frame, then frees it.
struct SavedPictureHeader {
    uint32_t common;         // SAVED_PICTURE_COMMON
    uint32_t pixelsAddress;  // physical
    uint32_t fence;          // 0; a GPU copy that fills the block stores its fence here
    uint32_t format;         // the surface format, in the layout of a texture's format word (SURFACE_...)
    uint32_t size;           // width - 1, height - 1 and pitch / 64 - 1 (SIZE_...); 0 for a swizzled surface
    uint32_t parent;         // 0
    uint32_t unused[10];
};
static_assert(sizeof(SavedPictureHeader) == 64);

// The header's first word: owns its memory (bit 31), bit 24 (set in every such header), a surface (type 5, bits 16-18),
// one reference.
constexpr uint32_t SAVED_PICTURE_COMMON = 0x81050001;
constexpr uint32_t COMMON_TYPE_SHIFT = 16;
constexpr uint32_t COMMON_TYPE_MASK = 0x7;
constexpr uint32_t COMMON_TYPE_SURFACE = 5;
// The format word of a linear 2D surface with one level: DMA context 1, border from the texture, two dimensions, the
// colour format (the kernel's framebuffer formats are the linear colour formats' codes) in bits 8-15.
constexpr uint32_t SURFACE_LINEAR_2D = 0x00010029;
constexpr uint32_t SURFACE_COLOR_SHIFT = 8;
constexpr uint32_t SURFACE_COLOR_MASK = 0xFF;
// The highest address the kernel gives the boot animation's block.
constexpr ULONG_PTR SAVED_PICTURE_HIGHEST_ADDRESS = 0x03FFAFFF;
constexpr uint32_t SIZE_WIDTH_MASK = 0x00000FFF;
constexpr uint32_t SIZE_HEIGHT_SHIFT = 12;
constexpr uint32_t SIZE_HEIGHT_MASK = 0x00FFF000;
constexpr uint32_t SIZE_PITCH_SHIFT = 24;
constexpr uint32_t SIZE_PITCH_UNIT = 64;

// The block a title took for itself (TakePreviousTitleFrame), until ReleasePreviousTitleFrame.
SavedPictureHeader *takenFrame = nullptr;

// Frees the block the previous title or the boot animation left, if the kernel still holds one.
void FreeSavedPicture()
{
    PVOID saved = AvGetSavedDataAddress();
    if (saved == nullptr)
        return;
    MmPersistContiguousMemory(saved, MmQueryAllocationSize(saved), FALSE);
    MmFreeContiguousMemory(saved);
    AvSetSavedDataAddress(nullptr);
}

// Switches the display to avMode with a new framebuffer, black or a copy of the picture on screen. When the screen
// shows a picture of the mode's layout, the output stays on: a TV or an HDMI adapter then keeps its picture (the kernel
// only switches the framebuffer for the mode it shows). The framebuffer the boot animation or the previous title left
// (kept across the reboot) is freed.
void StartMode(uint32_t avMode, int width, int height, int bitsPerPixel, StartPicture picture)
{
    int pitch = width * ((bitsPerPixel + 7) / 8);
    size_t bytes = ScreenBytes(width, height, bitsPerPixel);
    const uint8_t *shown = FindShownPicture(pitch, bitsPerPixel, bytes);
    currentAvMode = avMode;
    if (shown == nullptr)
        SetOutputEnabled(false);

    // Made before the old framebuffers are freed, so the picture can be copied from them.
    uint8_t *made = MakeFramebuffer(bytes, picture == StartPicture::KEEP ? shown : nullptr);
    assert(made != nullptr);
    FreeSavedPicture();
    if (framebufferMemory != nullptr)
        MmFreeContiguousMemory(framebufferMemory);
    framebufferMemory = made;
    framebufferReleased = false;

    // For the mode word it holds, the kernel only switches the pitch, the pixel format and the framebuffer; any other
    // word gets the whole change, encoder reset and timing included. Unless the display demonstrably runs avMode, the
    // kernel's word is zeroed first, so that it makes the whole change: over a change that a quick reboot cut short it
    // repairs the hardware (on a debug kit the short path left the Conexant encoder in reset, and the palette write
    // below, with no pixel clock, stopped the console), and a change cut short from here on leaves no word that names
    // a mode the hardware is not in.
    if (!DisplayRunsMode(avMode))
        AvSendTVEncoderOption(GpuRegisters(), ENCODER_ZERO_MODE, 0, nullptr);
    pixelClockSeen = false;
    ULONG step = 0;
    do {
        step = AvSetDisplayMode(GpuRegisters(), step, avMode, FormatOf(bitsPerPixel), pitch,
                                reinterpret_cast<uintptr_t>(framebufferMemory) & PHYSICAL_ADDRESS_MASK);
    } while (step != 0);
    framebuffer = framebufferMemory;

    // The flicker filter blends each line with its neighbours, which only helps interlaced output (480i, 576i, 1080i);
    // on progressive modes (480p, 720p) it only blurs.
    // The kernel may have set the filters itself, so they are sent again.
    bool progressive = IsProgressiveMode(avMode, height);
    flickerSet = false;
    softenSet = false;
    SetFlickerFilter(progressive ? 0 : 5);
    SetSoftenFilter(false);
    GammaRampEntry linear[GAMMA_RAMP_ENTRIES];
    for (size_t index = 0; index < GAMMA_RAMP_ENTRIES; index++) {
        auto value = static_cast<uint8_t>(index);
        linear[index] = GammaRampEntry{value, value, value};
    }
    SetGammaRamp(0, linear);
    // Switched on even when it was left on: the screen's registers can describe a picture of this layout while the
    // output is off (OXOS leaves its splash mode set with the output off), and turning on an output that is on changes
    // nothing on screen.
    SetOutputEnabled(true);
}

}  // namespace

const uint8_t *SavePictureForNextTitle(const uint8_t *pixels, uint32_t pitch)
{
    if (currentMode.width == 0)
        return nullptr;
    FreeSavedPicture();
    auto lineBytes = static_cast<uint32_t>(currentMode.width * ((currentMode.bitsPerPixel + 7) / 8));
    uint32_t copyPitch = (lineBytes + SIZE_PITCH_UNIT - 1) / SIZE_PITCH_UNIT * SIZE_PITCH_UNIT;
    auto height = static_cast<uint32_t>(currentMode.height);
    size_t bytes = sizeof(SavedPictureHeader) + size_t{copyPitch} * height;
    auto *header = static_cast<SavedPictureHeader *>(
        MmAllocateContiguousMemoryEx(bytes, 0, SAVED_PICTURE_HIGHEST_ADDRESS, sizeof(SavedPictureHeader), PAGE_READWRITE | PAGE_WRITECOMBINE));
    if (header == nullptr)
        return nullptr;
    auto *copy = reinterpret_cast<uint8_t *>(header + 1);
    for (uint32_t line = 0; line < height; line++)
        memcpy(copy + line * copyPitch, pixels + line * pitch, lineBytes);
    *header = SavedPictureHeader{};
    header->common = SAVED_PICTURE_COMMON;
    header->pixelsAddress = MmGetPhysicalAddress(copy);
    header->format = SURFACE_LINEAR_2D | (FormatOf(currentMode.bitsPerPixel) << SURFACE_COLOR_SHIFT);
    header->size = (static_cast<uint32_t>(currentMode.width) - 1) | ((height - 1) << SIZE_HEIGHT_SHIFT)
                   | ((copyPitch / SIZE_PITCH_UNIT - 1) << SIZE_PITCH_SHIFT);
    FlushFramebuffer();
    MmPersistContiguousMemory(header, MmQueryAllocationSize(header), TRUE);
    AvSetSavedDataAddress(header);
    // The same mode with the copy as its framebuffer: the kernel only moves the display to it.
    ULONG step = 0;
    do {
        step = AvSetDisplayMode(GpuRegisters(), step, currentAvMode, FormatOf(currentMode.bitsPerPixel), copyPitch, header->pixelsAddress);
    } while (step != 0);
    return copy;
}

bool TakePreviousTitleFrame(PreviousTitleFrame *picture)
{
    auto *header = static_cast<SavedPictureHeader *>(AvGetSavedDataAddress());
    if (header == nullptr || ((header->common >> COMMON_TYPE_SHIFT) & COMMON_TYPE_MASK) != COMMON_TYPE_SURFACE || header->size == 0)
        return false;
    int bitsPerPixel = 0;
    switch ((header->format >> SURFACE_COLOR_SHIFT) & SURFACE_COLOR_MASK) {
    case FORMAT_A1R5G5B5:
        bitsPerPixel = 15;
        break;
    case FORMAT_R5G6B5:
        bitsPerPixel = 16;
        break;
    case FORMAT_A8R8G8B8:
        bitsPerPixel = 32;
        break;
    default:
        return false;
    }
    // The kernel moved the block, and kept the pixels' offset in it.
    AvSetSavedDataAddress(nullptr);
    takenFrame = header;
    picture->pixels = reinterpret_cast<const uint8_t *>(CONTIGUOUS_MAPPING | header->pixelsAddress);
    picture->width = static_cast<int>((header->size & SIZE_WIDTH_MASK) + 1);
    picture->height = static_cast<int>(((header->size & SIZE_HEIGHT_MASK) >> SIZE_HEIGHT_SHIFT) + 1);
    picture->pitch = ((header->size >> SIZE_PITCH_SHIFT) + 1) * SIZE_PITCH_UNIT;
    picture->bitsPerPixel = bitsPerPixel;
    return true;
}

void ReleasePreviousTitleFrame()
{
    if (takenFrame == nullptr)
        return;
    MmPersistContiguousMemory(takenFrame, MmQueryAllocationSize(takenFrame), FALSE);
    MmFreeContiguousMemory(takenFrame);
    takenFrame = nullptr;
}

uint32_t GetEncoderSettings()
{
    if (encoderSettings == 0) {
        ULONG settings = 0;
        AvSendTVEncoderOption(GpuRegisters(), ENCODER_GET_SETTINGS, 0, &settings);
        encoderSettings = settings;
    }
    return encoderSettings;
}

AvPack GetAvPack()
{
    auto pack = static_cast<AvPack>(GetEncoderSettings() & ENCODER_AV_PACK);
    if (pack > AvPack::S_VIDEO)
        return AvPack::NONE;
    return pack;
}

const char *DescribeAvPack(AvPack pack)
{
    switch (pack) {
    case AvPack::COMPOSITE:
        return "Composite";
    case AvPack::RF:
        return "RF";
    case AvPack::SCART:
        return "SCART";
    case AvPack::COMPONENT:
        return "Component";
    case AvPack::VGA:
        return "VGA";
    case AvPack::S_VIDEO:
        return "S-Video";
    case AvPack::NONE:
        break;
    }
    return "None";
}

bool NextMode(ModeListPosition &position, int bitsPerPixel, int refreshHz, VideoMode *mode)
{
    if (position.next >= MODE_COUNT)
        return false;
    uint32_t settings = GetEncoderSettings();
    if (bitsPerPixel == DEFAULT_BITS_PER_PIXEL)
        bitsPerPixel = 32;
    if (refreshHz == DEFAULT_REFRESH_HZ)
        refreshHz = DefaultRefreshHz(settings);
    size_t index = FindMode(position.next, settings, refreshHz);
    position.next = index + 1;
    if (index >= MODE_COUNT)
        return false;
    *mode = VideoMode{MODES[index].width, MODES[index].height, bitsPerPixel, refreshHz};
    return true;
}

bool SetMode(int width, int height, int bitsPerPixel, int refreshHz, StartPicture picture)
{
    ModeListPosition position;
    VideoMode mode;
    while (NextMode(position, bitsPerPixel, refreshHz, &mode)) {
        if (mode.width != width || mode.height != height)
            continue;
        // The old framebuffer is freed: a FramebufferUse in progress (the debug screen drawing from another thread)
        // finishes with it first, and new ones wait for the lock, then see the new mode and framebuffer.
        std::lock_guard locked(releaseLock);
        while (framebufferUsers > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        StartMode(MODES[position.next - 1].avMode, mode.width, mode.height, mode.bitsPerPixel, picture);
        currentMode = mode;
        return true;
    }
    std::lock_guard locked(releaseLock);
    currentMode = VideoMode{};
    return false;
}

bool IsProgressive(const VideoMode &mode)
{
    // The first mode of that size in the list, as SetMode takes it.
    ModeListPosition position;
    VideoMode listed;
    while (NextMode(position, mode.bitsPerPixel, mode.refreshHz, &listed)) {
        if (listed.width == mode.width && listed.height == mode.height)
            return IsProgressiveMode(MODES[position.next - 1].avMode, listed.height);
    }
    return false;
}

VideoMode GetMode()
{
    return currentMode;
}

uint32_t GetAvMode()
{
    return currentAvMode;
}

uint8_t *GetFramebuffer()
{
    // Made again once released, except where the kernel cannot allocate (a DPC: the GPU's error report).
    if (framebufferReleased && currentMode.width != 0 && KeGetCurrentIrql() < DISPATCH_LEVEL) {
        std::lock_guard locked(releaseLock);
        if (framebufferReleased)
            framebufferMemory = MakeFramebuffer(ScreenBytes(currentMode.width, currentMode.height, currentMode.bitsPerPixel));
        if (framebufferReleased && framebufferMemory != nullptr) {
            framebuffer = framebufferMemory;
            framebufferReleased = false;
        }
    }
    return framebuffer;
}

FramebufferUse::FramebufferUse()
{
    // Counted under the lock (where the kernel lets it be taken), so that a release cannot free the buffer between
    // its check and this use.
    if (KeGetCurrentIrql() < DISPATCH_LEVEL) {
        std::lock_guard locked(releaseLock);
        framebufferUsers++;
        mode = currentMode;
    } else {
        framebufferUsers++;
        mode = currentMode;
    }
    pixels = GetFramebuffer();
}

FramebufferUse::~FramebufferUse()
{
    framebufferUsers--;
}

bool ReleaseFramebuffer()
{
    std::lock_guard locked(releaseLock);
    if (framebufferMemory == nullptr || framebuffer != framebufferMemory)
        return true;
    if (framebufferUsers > 0)
        return false;
    if ((Register32(PCRTC_START) & PHYSICAL_ADDRESS_MASK) == (reinterpret_cast<uintptr_t>(framebufferMemory) & PHYSICAL_ADDRESS_MASK))
        return false;
    MmFreeContiguousMemory(framebufferMemory);
    framebufferMemory = nullptr;
    framebuffer = nullptr;
    framebufferReleased = true;
    return true;
}

void SetFramebuffer(uint8_t *newFramebuffer)
{
    assert((reinterpret_cast<uintptr_t>(newFramebuffer) & ~PHYSICAL_ADDRESS_MASK) == 0);
    framebuffer = newFramebuffer;
    Register32(PCRTC_START) = reinterpret_cast<uintptr_t>(newFramebuffer) & PHYSICAL_ADDRESS_MASK;
}

void FlushFramebuffer()
{
    __asm__ __volatile__("sfence" ::: "memory");
}

void SetFlickerFilter(int level)
{
    int filter = level & 0x07;
    if (flickerSet && filter == flickerLevel)
        return;
    AvSendTVEncoderOption(GpuRegisters(), ENCODER_FLICKER_FILTER, filter, nullptr);
    flickerSet = true;
    flickerLevel = filter;
}

void SetSoftenFilter(bool enabled)
{
    if (softenSet && enabled == softenEnabled)
        return;
    AvSendTVEncoderOption(GpuRegisters(), ENCODER_SOFTEN_FILTER, enabled ? TRUE : FALSE, nullptr);
    softenSet = true;
    softenEnabled = enabled;
}

void SetOutputEnabled(bool enabled)
{
    AvSendTVEncoderOption(GpuRegisters(), ENCODER_VIDEO_DISABLE, enabled ? FALSE : TRUE, nullptr);
}

// The DAC's palette takes the whole ramp from its first entry: changing the write address part-way sometimes garbles
// the table, so the whole cached ramp is written each time. The palette works on the pixel clock: written without
// one, the write never completes and the console stops with its interrupts undelivered (debug kit, 2026-12-24), so
// the clock is seen running first, once a mode set.
void SetGammaRamp(size_t first, std::span<const GammaRampEntry> entries)
{
    assert(first + entries.size() <= GAMMA_RAMP_ENTRIES);
    memcpy(&gammaRamp[first], entries.data(), entries.size_bytes());
    if (!pixelClockSeen) {
        pixelClockSeen = PixelClockRuns();
        if (!pixelClockSeen) {
            debug::output::Print("video: no pixel clock from the TV encoder; the gamma ramp is not written\n");
            return;
        }
    }
    Register8(DAC_WRITE_ADDRESS) = 0;
    for (const GammaRampEntry &entry : gammaRamp) {
        Register8(DAC_PALETTE_DATA) = entry.red;
        Register8(DAC_PALETTE_DATA) = entry.green;
        Register8(DAC_PALETTE_DATA) = entry.blue;
    }
}

void WaitForVerticalBlank()
{
    if (!verticalBlankConnected) {
        // Another driver may have the interrupt; then there is nothing to wait on.
        if (!ConnectVerticalBlank())
            return;
        verticalBlankConnected = true;
    }
    Register32(PCRTC_INTERRUPT) = PCRTC_INTERRUPT_VERTICAL_BLANK_RESET;
    Register32(PCRTC_INTERRUPT_ENABLE) = PCRTC_INTERRUPT_ENABLE_VERTICAL_BLANK;
    NtWaitForSingleObject(verticalBlankEvent, FALSE, nullptr);
    Register32(PCRTC_INTERRUPT_ENABLE) = 0;
    Register32(PCRTC_INTERRUPT) = PCRTC_INTERRUPT_VERTICAL_BLANK_RESET;
}

}  // namespace xodk::graphics::video
