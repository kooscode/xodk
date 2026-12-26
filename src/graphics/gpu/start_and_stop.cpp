// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2007 Guillaume Lamonoca
// SPDX-FileCopyrightText: 2017 espes
// SPDX-FileCopyrightText: 2017-2020 Jannik Vogel
// SPDX-FileCopyrightText: 2018-2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2019 Lucas Jansson
// SPDX-FileCopyrightText: 2021-2025 Erik Abair
// SPDX-FileCopyrightText: 2026 XODK contributors

// Starting the GPU (the engines, the FIFO's DMA channel 0, the objects, the push buffer, the framebuffers and the 3D
// engine's default state) and giving it back to the kernel's state.

#include "graphics/gpu/driver.h"
#include "graphics/gpu/engine_stop.h"
#include "graphics/gpu/nv20_shader.h"

#include <cassert>
#include <cstring>
#include <utility>
#include <xodk/graphics/video.hpp>
#include <xodk/profile/profile.hpp>
#include "graphics/video/video_private.h"
#include <xodk/debug/screen.hpp>

namespace xodk::graphics::gpu {

DriverState driver;

namespace {

using debug::screen::Print;

// The instance memory the driver lays out, below the block the kernel reserves.
constexpr uint32_t INSTANCE_MEMORY_BYTES = 0x5000;

// The block of the 3D graphics context and everything after it, in 16-byte blocks.
constexpr uint32_t GRAPHICS_CONTEXT_BLOCKS = 0x37F;

// The DMA pusher's fetch: trigger at 128 bytes, fetch 128 bytes, up to 8 requests.
constexpr uint32_t DMA_FETCH_TRIGGER = 128;
constexpr uint32_t DMA_FETCH_SIZE = 128;
constexpr uint32_t DMA_FETCH_MAX_REQUESTS = 8;

// The crystal the GPU's PLL multiplies, in Hz, and the rate PTIMER counts at.
constexpr uint32_t CRYSTAL_HZ = 16666666;
constexpr uint32_t TIMER_HZ = 31250000;

// Contiguous memory the GPU reaches: below 64 MB less the kernel's top pages.
constexpr ULONG GPU_MEMORY_LIMIT = 0x03FFB000;

// The constants the fixed-function vertex programs read at c[-36] to c[-34].
constexpr float FIXED_PIPELINE_CONSTANTS[12] = {0.0f, 0.5f, 1.0f, 2.0f, -1.0f, 0.0f, 1.0f, 2.0f, 0.0f, 0.0f, -1.0f, 0.0f};

constexpr float IDENTITY_MATRIX[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

// The address the pusher's first jump is written to; writing it there starts the pusher.
constexpr uintptr_t PUSHER_START_ADDRESS = 0x80000000;

// The handles of the objects the driver creates (the channel's DMA objects, then the graphics objects on subchannels
// 3D, 2, 3 and 4).
enum ObjectHandle : uint32_t {
    HANDLE_BUFFER_2 = 2,
    HANDLE_ALL_MEMORY_3D = 3,
    HANDLE_ALL_MEMORY_3 = 4,
    HANDLE_ALL_MEMORY_2 = 5,
    HANDLE_PUSH_BUFFER = 6,
    HANDLE_BUFFER_7 = 7,
    HANDLE_BUFFER_8 = 8,
    HANDLE_COLOR_TARGET = COLOR_TARGET_HANDLE,
    HANDLE_DEPTH_TARGET = DEPTH_TARGET_HANDLE,
    HANDLE_BLIT_TARGET = 11,
    HANDLE_TRIGGER = 12,
    HANDLE_THREE_D = 13,
    HANDLE_MEMORY_COPY = 14,
    HANDLE_IMAGE_BLIT = 16,
    HANDLE_SURFACES_2D = 17,
    HANDLE_REPORTS = REPORT_HANDLE,
};

// The PTIMER fraction (TIMER_HZ / gpuHz) scaled into 16-bit numerator and denominator.
void TimerFraction(uint32_t gpuHz, uint32_t *numerator, uint32_t *denominator)
{
    uint32_t top = gpuHz;
    uint32_t bottom = TIMER_HZ;
    constexpr uint32_t LIMIT = 1 << 16;
    uint32_t scale = (top + LIMIT - 1) / LIMIT;
    uint32_t bottomScale = (bottom + LIMIT - 1) / LIMIT;
    if (bottomScale > scale)
        scale = bottomScale;
    if (scale > 1) {
        top = (top + scale - 1) / scale;
        bottom = (bottom + scale - 1) / scale;
    }
    *numerator = top;
    *denominator = bottom;
}

// The pitches the tiles take; a tiled surface's pitch is one of them.
constexpr uint32_t TILE_PITCHES[] = {0x0200, 0x0400, 0x0600, 0x0800, 0x0A00, 0x0C00, 0x0E00, 0x1000,
                                     0x1400, 0x1800, 0x1C00, 0x2800, 0x3000, 0x3800, 0x5000, 0x7000};

}  // namespace

SurfaceLayout LayoutFor(uint32_t bytesPerLine)
{
    uint32_t linePitch = (bytesPerLine + 0x3F) & 0xFFFFFFC0;
    for (uint32_t tilePitch : TILE_PITCHES) {
        if (tilePitch >= linePitch) {
            if (tilePitch - linePitch <= linePitch / 8)
                return SurfaceLayout{tilePitch, true};
            break;
        }
    }
    return SurfaceLayout{linePitch, false};
}

uint32_t TileAligned(uint32_t bytes)
{
    return (bytes + TILE_ALIGNMENT - 1) & ~(TILE_ALIGNMENT - 1);
}

namespace {

uint32_t AllocateGpuMemory(uint32_t bytes)
{
    void *memory = MmAllocateContiguousMemoryEx(bytes, 0, GPU_MEMORY_LIMIT, TILE_ALIGNMENT, PAGE_READWRITE | PAGE_WRITECOMBINE);
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(memory));
}

// protection: PAGE_READWRITE, or with PAGE_NOCACHE for a buffer the CPU reads after the GPU writes it.
uint32_t *AllocateSmallBuffer(ULONG protection = PAGE_READWRITE)
{
    auto *buffer = static_cast<uint32_t *>(MmAllocateContiguousMemoryEx(32, 0, ALL_MEMORY_LIMIT, 0, protection));
    if (buffer != nullptr)
        memset(buffer, 0, 32);
    return buffer;
}

void FreeIfAllocated(uint32_t address)
{
    if (address != 0)
        MmFreeContiguousMemory(reinterpret_cast<PVOID>(address));
}

void FreeIfAllocated(void *memory)
{
    if (memory != nullptr)
        MmFreeContiguousMemory(memory);
}

// Bits per pixel of the colour format, which must match the video mode's depth.
int ColorBitsPerPixel(uint32_t format, int videoBitsPerPixel)
{
    switch (format) {
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5:
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_O1R5G5B5:
        assert(videoBitsPerPixel == 15);
        return 16;
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5:
        assert(videoBitsPerPixel == 16);
        return 16;
    default:
        assert(videoBitsPerPixel == 32);
        return 32;
    }
}

VOID NTAPI ShutdownAtReboot(PHAL_SHUTDOWN_REGISTRATION)
{
    driver.savePictureAtShutdown = true;
    Shutdown();
}

// The PVIDEO overlay and CRTC settings the driver starts from.
void SetDisplayEngineDefaults()
{
    Register8(NV_PRMCIO_CRX__COLOR) = 31;
    uint8_t lockValue = Register8(NV_PRMCIO_CR__COLOR);
    Register8(NV_PRMCIO_CRX__COLOR) = 31;
    Register8(NV_PRMCIO_CR__COLOR) = 87;
    Register8(NV_PRMCIO_CRX__COLOR) = 82;
    uint8_t value82 = Register8(NV_PRMCIO_CR__COLOR);
    Register8(NV_PRMCIO_CRX__COLOR) = 82;
    Register8(NV_PRMCIO_CR__COLOR) = value82 + 4;

    Register32(NV_PVIDEO_DEBUG_2) = (Register32(NV_PVIDEO_DEBUG_2) & NV_PVIDEO_DEBUG_2_BURST1_CLEAR) | NV_PVIDEO_DEBUG_2_BURST1_INIT;
    Register32(NV_PVIDEO_DEBUG_2) = (Register32(NV_PVIDEO_DEBUG_2) & NV_PVIDEO_DEBUG_2_BURST2_CLEAR) | NV_PVIDEO_DEBUG_2_BURST2_INIT;
    Register32(NV_PVIDEO_DEBUG_3) = (Register32(NV_PVIDEO_DEBUG_3) & NV_PVIDEO_DEBUG_3_WATER_MARK1_CLEAR) | NV_PVIDEO_DEBUG_3_WATER_MARK1_INIT;
    Register32(NV_PVIDEO_DEBUG_3) = (Register32(NV_PVIDEO_DEBUG_3) & NV_PVIDEO_DEBUG_3_WATER_MARK2_CLEAR) | NV_PVIDEO_DEBUG_3_WATER_MARK2_INIT;

    Register8(NV_PRMCIO_CRX__COLOR) = 32;
    Register8(NV_PRMCIO_CR__COLOR) = 41;
    Register8(NV_PRMCIO_CRX__COLOR) = 27;
    Register8(NV_PRMCIO_CR__COLOR) = 5;
    if (lockValue == 0) {
        Register8(NV_PRMCIO_CRX__COLOR) = 31;
        Register8(NV_PRMCIO_CR__COLOR) = 153;
    }
    Register32(NV_PCRTC_CONFIG) = (Register32(NV_PCRTC_CONFIG) & ~NV_PCRTC_CONFIG_START_ADDRESS) | NV_PCRTC_CONFIG_START_ADDRESS_HSYNC;

    for (uint32_t overlay = 0; overlay < 2; overlay++) {
        uint32_t step = overlay * 4;
        Register32(NV_PVIDEO_LUMINANCE_0 + step) = NV_PVIDEO_LUMINANCE_CONTRAST_UNITY | NV_PVIDEO_LUMINANCE_BRIGHTNESS_UNITY;
        Register32(NV_PVIDEO_CHROMINANCE_0 + step) = NV_PVIDEO_CHROMINANCE_SAT_COS_UNITY | NV_PVIDEO_CHROMINANCE_SAT_SIN_UNITY;
        Register32(NV_PVIDEO_SIZE_IN_0 + step) = NV_PVIDEO_SIZE_IN_UNKNOWN_WIDTH | NV_PVIDEO_SIZE_IN_UNKNOWN_HEIGHT;
        Register32(NV_PVIDEO_POINT_IN_0 + step) = NV_PVIDEO_POINT_IN_S_ORIGIN | NV_PVIDEO_POINT_IN_T_ORIGIN;
        Register32(NV_PVIDEO_DS_DX_0 + step) = NV_PVIDEO_DS_DX_RATIO_UNITY;
        Register32(NV_PVIDEO_DT_DY_0 + step) = NV_PVIDEO_DT_DY_RATIO_UNITY;
    }
}

// Resets PGRAPH through the master enable, with its FIFO access off: whatever method the kernel or the title before
// left it in, a flip stall or an interrupt nobody serves, ends here.
void ResetGraphicsEngine()
{
    Register32(NV_PGRAPH_FIFO) = NV_PGRAPH_FIFO_ACCESS_DISABLE;
    Register32(NV_PMC_ENABLE) = Register32(NV_PMC_ENABLE) & NV_PMC_ENABLE_PGRAPH_DISABLED;
    Register32(NV_PMC_ENABLE) = Register32(NV_PMC_ENABLE) | NV_PMC_ENABLE_PGRAPH_ENABLED;
}

// PGRAPH's debug settings after its reset (ResetGraphicsEngine), the tiles, and no graphics context loaded.
void StartGraphicsEngine()
{
    uint32_t agpCommand = Register32(NV_PBUS_PCI_NV_19);
    Register32(NV_PBUS_PCI_NV_19) = agpCommand & NV_PBUS_PCI_NV_19_AGP_COMMAND_SBA_ENABLE_OFF & NV_PBUS_PCI_NV_19_AGP_COMMAND_AGP_ENABLE_OFF;
    Register32(NV_PBUS_PCI_NV_19) = agpCommand;
    Register32(PCRTC_INTR) = PCRTC_INTR_VBLANK_RESET;
    Register32(PCRTC_INTR_EN) = PCRTC_INTR_EN_VBLANK_ENABLED;

    Register32(NV_PGRAPH_DEBUG_0) = NV_PGRAPH_DEBUG_0_NO_RESET;
    Register32(NV_PGRAPH_DEBUG_1) = NV_PGRAPH_DEBUG_1_VTX_PTE_ENABLED | NV_PGRAPH_DEBUG_1_VTX_CACHE_ENABLED | NV_PGRAPH_DEBUG_1_VTX_FILE_ENABLED
                                    | NV_PGRAPH_DEBUG_1_DRAWDIR_Y_INCR | NV_PGRAPH_DEBUG_1_INSTANCE_ENABLED | NV_PGRAPH_DEBUG_1_CTX_ENABLED;
    Register32(NV_PGRAPH_DEBUG_7) = NV_PGRAPH_DEBUG_7_UNKNOWN_OPTIONS;
    Register32(NV_PGRAPH_DEBUG_3) =
        NV_PGRAPH_DEBUG_3_FLUSHING_ENABLED | NV_PGRAPH_DEBUG_3_SYNC_TO_CRTC_ENABLED | NV_PGRAPH_DEBUG_3_FAST_DATA_STRTCH_ENABLED
        | NV_PGRAPH_DEBUG_3_FAST_3D_SHADOW_DATA_ENABLED | NV_PGRAPH_DEBUG_3_FAST_DMA_READ_ENABLED | NV_PGRAPH_DEBUG_3_IDLE_FILTER_ENABLED
        | NV_PGRAPH_DEBUG_3_SINGLE_CYCLE_LOAD_ENABLED | NV_PGRAPH_DEBUG_3_BILINEAR_3D_ENABLED | NV_PGRAPH_DEBUG_3_VOLATILE_RESET_ENABLED
        | NV_PGRAPH_DEBUG_3_DATA_CHECK_ENABLED | NV_PGRAPH_DEBUG_3_FORMAT_CHECK_ENABLED | NV_PGRAPH_DEBUG_3_DMA_CHECK_ENABLED
        | NV_PGRAPH_DEBUG_3_STATE_CHECK_ENABLED | NV_PGRAPH_DEBUG_3_IMAGE_64BIT_ENABLED | NV_PGRAPH_DEBUG_3_XFMODE_COALESCE_ENABLED
        | NV_PGRAPH_DEBUG_3_CTX_METHODS_ENABLED | NV_PGRAPH_DEBUG_3_OP_METHODS_ENABLED | NV_PGRAPH_DEBUG_3_IGNORE_PATCHVALID_ENABLED;
    Register32(NV_PGRAPH_DEBUG_4) = NV_PGRAPH_DEBUG_4_ALL_DISABLE;
    Register32(NV_PGRAPH_DEBUG_5) = NV_PGRAPH_DEBUG_5_ZCULL_SPARE2_ENABLED;
    bool laterRevision = (Register32(NV_PBUS_ROM_VERSION) & NV_PBUS_ROM_VERSION_MASK) != 0;
    Register32(NV_PGRAPH_UNKNOWN_400B80) = laterRevision ? 0x45EAD10F : 0x45EAD10E;
    Register32(NV_PGRAPH_UNKNOWN_400B84) = 0;
    Register32(NV_PGRAPH_UNKNOWN_400B88) = 0;
    Register32(NV_PGRAPH_UNKNOWN_400098) = 0x78;
    Register32(NV_PGRAPH_UNKNOWN_40009C) = 0x40;
    Register32(NV_PGRAPH_CHANNEL_CTX_TABLE) = driver.graphicsContextTable & NV_PGRAPH_CHANNEL_CTX_TABLE_INST;
    WaitForEngineIdle();
    CopyTilesToGraphics();
    Register32(NV_PGRAPH_CTX_SWITCH1) = NV_PGRAPH_CTX_SWITCH1_ALL_DISABLE;
    Register32(NV_PGRAPH_CTX_SWITCH2) = NV_PGRAPH_CTX_SWITCH2_ALL_DISABLE;
    Register32(NV_PGRAPH_CTX_SWITCH3) = NV_PGRAPH_CTX_SWITCH3_ALL_DISABLE;
    Register32(NV_PGRAPH_CTX_SWITCH4) = NV_PGRAPH_CTX_SWITCH4_ALL_DISABLE;
    Register32(NV_PGRAPH_CTX_CONTROL) = NV_PGRAPH_CTX_CONTROL_DEVICE_ENABLED;
    Register32(NV_PGRAPH_FFINTFC_ST2) = NV_PGRAPH_FFINTFC_ST2_CHID_STATUS_VALID;
    LoadGraphicsContext(driver.loadedContext);
    Register32(NV_PGRAPH_INTR) = NV_PGRAPH_INTR_ALL_ENABLE;
    Register32(NV_PGRAPH_INTR_EN) = NV_PGRAPH_INTR_EN_ALL_ENABLE;
}

// The FIFO, which Initialize stopped (StopFifo) before anything else: channel 1 (PIO) current, its interrupts on.
void StartFifo()
{
    Register32(NV_PFIFO_CACHE1_DMA_FETCH) =
        NV_PFIFO_CACHE1_DMA_FETCH_TRIG_128_BYTES | NV_PFIFO_CACHE1_DMA_FETCH_SIZE_32_BYTES | NV_PFIFO_CACHE1_DMA_FETCH_MAX_REQS_15;
    Register32(NV_PFIFO_DMA_TIMESLICE) = NV_PFIFO_DMA_TIMESLICE_SELECT_128K | NV_PFIFO_DMA_TIMESLICE_TIMEOUT_ENABLED;
    Register32(NV_PFIFO_DELAY_0) = 255 & NV_PFIFO_DELAY_0_WAIT_RETRY;
    SetFifoChannel(1);
    Register32(NV_PFIFO_CACHE1_PUT) = 0;
    Register32(NV_PFIFO_CACHE1_GET) = 0;
    Register32(NV_PFIFO_CACHE1_PULL0) = NV_PFIFO_CACHE1_PULL0_ACCESS_ENABLE;
    Register32(NV_PFIFO_CACHE1_PUSH0) = NV_PFIFO_CACHE1_PUSH0_ACCESS_ENABLE;
    Register32(NV_PFIFO_CACHES) = NV_PFIFO_CACHES_REASSIGN_ENABLED;
    Register32(NV_PFIFO_CACHES) = NV_PFIFO_CACHES_ALL_DISABLE;
    Register32(NV_PFIFO_INTR_0) = NV_PFIFO_INTR_0_ALL_RESET;
    Register32(NV_PFIFO_INTR_EN_0) = NV_PFIFO_INTR_EN_0_ALL_ENABLE;
}

// Makes DMA channel 0 current: its graphics context, its record (DMA instance and fetch settings), DMA mode on.
void StartDmaChannel(uint32_t pushBufferInstance)
{
    uint32_t channel = driver.fifoChannel;
    uint32_t contexts = driver.freeInstance;
    driver.freeInstance += GRAPHICS_CONTEXT_BLOCKS;
    [[maybe_unused]] uint32_t settle = Register32(NV_PFIFO_CACHES);
    Register32(NV_PFIFO_CACHES) = NV_PFIFO_CACHES_ALL_DISABLE;
    for (uint32_t word = 0; word < GRAPHICS_CONTEXT_BLOCKS * 4; word++)
        InstanceWord(contexts, word * 4) = 0;
    InstanceWord(driver.graphicsContextTable, channel * 4) = contexts;
    driver.graphicsContexts[channel] = contexts;

    volatile uint32_t *record = &Register32(driver.channelRecordsOffset + channel * 64);
    for (int word = 0; word < 16; word++)
        record[word] = 0;
    record[3] = pushBufferInstance;
    uint32_t trigger = (DMA_FETCH_TRIGGER >> 3) - 1;
    uint32_t size = (DMA_FETCH_SIZE >> 5) - 1;
    record[5] = ((trigger << 3) & NV_PFIFO_CACHE1_DMA_FETCH_TRIG) | ((size << 13) & NV_PFIFO_CACHE1_DMA_FETCH_SIZE)
                | ((DMA_FETCH_MAX_REQUESTS << 16) & NV_PFIFO_CACHE1_DMA_FETCH_MAX_REQS);

    driver.fifoChannelModes |= 1u << channel;
    Register32(NV_PFIFO_MODE) = driver.fifoChannelModes;
    Register32(NV_PFIFO_CACHE1_PUSH0) = NV_PFIFO_CACHE1_PUSH0_ACCESS_DISABLE;
    Register32(NV_PFIFO_CACHE1_PULL0) = NV_PFIFO_CACHE1_PULL0_ACCESS_DISABLE;
    Register32(NV_PFIFO_CACHE1_PUSH1) = channel & NV_PFIFO_CACHE1_PUSH1_CHID;
    Register32(NV_PFIFO_CACHE1_PUSH1) |= NV_PFIFO_CACHE1_PUSH1_MODE_DMA;
    Register32(NV_PFIFO_CACHE1_DMA_PUT) = 0;
    Register32(NV_PFIFO_CACHE1_DMA_GET) = 0;
    Register32(NV_PFIFO_CACHE1_DMA_INSTANCE) = record[3];
    Register32(NV_PFIFO_CACHE1_DMA_CTL) = NV_PFIFO_CACHE1_DMA_CTL_ALL_DISABLE;
    Register32(NV_PFIFO_CACHE1_DMA_STATE) = NV_PFIFO_CACHE1_DMA_STATE_METHOD_COUNT_0;
    Register32(NV_PFIFO_CACHE1_ENGINE) = NV_PFIFO_CACHE1_ENGINE_ALL_SW;
    Register32(NV_PFIFO_CACHE1_DMA_FETCH) = record[5];
    Register32(NV_PFIFO_CACHE1_DMA_PUSH) = NV_PFIFO_CACHE1_DMA_PUSH_ACCESS_ENABLE;
    Register32(NV_PFIFO_CACHE1_PULL0) = NV_PFIFO_CACHE1_PULL0_ACCESS_ENABLE;
    Register32(NV_PFIFO_CACHE1_PUSH0) = NV_PFIFO_CACHE1_PUSH0_ACCESS_ENABLE;
    Register32(NV_PFIFO_CACHES) = NV_PFIFO_CACHES_REASSIGN_ENABLED;
    driver.fifoChannelsReady |= 1u << channel;
}

// Creates and binds the DMA and graphics objects; returns the push buffer's DMA object's instance.
uint32_t CreateObjects()
{
    DmaObject allMemory3D = CreateDmaObject(HANDLE_ALL_MEMORY_3D, DMA_CLASS_3D, 0, ALL_MEMORY_LIMIT);
    DmaObject allMemory2 = CreateDmaObject(HANDLE_ALL_MEMORY_2, DMA_CLASS_2, 0, ALL_MEMORY_LIMIT);
    DmaObject allMemory3 = CreateDmaObject(HANDLE_ALL_MEMORY_3, DMA_CLASS_3, 0, ALL_MEMORY_LIMIT);
    DmaObject colorTarget = CreateDmaObject(HANDLE_COLOR_TARGET, DMA_CLASS_3D, 0, ALL_MEMORY_LIMIT);
    DmaObject depthTarget = CreateDmaObject(HANDLE_DEPTH_TARGET, DMA_CLASS_3D, 0, ALL_MEMORY_LIMIT);
    DmaObject blitTarget = CreateDmaObject(HANDLE_BLIT_TARGET, DMA_CLASS_3D, 0, ALL_MEMORY_LIMIT);
    driver.colorTargetInstance = colorTarget.instance;
    driver.depthTargetInstance = depthTarget.instance;
    driver.blitTargetInstance = blitTarget.instance;
    DmaObject buffer2 = CreateDmaObject(HANDLE_BUFFER_2, DMA_CLASS_3, reinterpret_cast<uintptr_t>(driver.dmaBuffer2), 0x1F);
    DmaObject buffer7 = CreateDmaObject(HANDLE_BUFFER_7, DMA_CLASS_3D, reinterpret_cast<uintptr_t>(driver.dmaBuffer7), 0x1F);
    // Writes through this object to 0x80000000 are what start the pusher.
    DmaObject trigger = CreateDmaObject(HANDLE_TRIGGER, DMA_CLASS_3D, PUSHER_START_ADDRESS, 0x10000000);
    DmaObject buffer8 = CreateDmaObject(HANDLE_BUFFER_8, DMA_CLASS_3D, reinterpret_cast<uintptr_t>(driver.dmaBuffer8), 0x20);
    DmaObject pushBuffer = CreateDmaObject(HANDLE_PUSH_BUFFER, DMA_CLASS_2, 0, ALL_MEMORY_LIMIT);
    // The report slots: GET_REPORT's offset is 24 bits, so the object starts at the slots.
    DmaObject reports = CreateDmaObject(HANDLE_REPORTS, DMA_CLASS_3D, reinterpret_cast<uintptr_t>(driver.reportBuffer), REPORT_BUFFER_BYTES - 1);

    driver.fifoChannel = 0;
    driver.fifoChannelModes = NV_PFIFO_MODE_ALL_PIO;
    StartDmaChannel(pushBuffer.instance);

    for (const DmaObject *object : {&pushBuffer, &trigger, &buffer2, &buffer7, &allMemory3, &allMemory2, &allMemory3D, &colorTarget, &depthTarget,
                                    &blitTarget, &buffer8, &reports})
        BindObject(*object);
    DmaObject threeD = CreateGraphicsObject(HANDLE_THREE_D, 0x97);
    DmaObject memoryCopy = CreateGraphicsObject(HANDLE_MEMORY_COPY, 0x39);
    DmaObject imageBlit = CreateGraphicsObject(HANDLE_IMAGE_BLIT, 0x9F);
    DmaObject surfaces2D = CreateGraphicsObject(HANDLE_SURFACES_2D, 0x62);
    for (const DmaObject *object : {&threeD, &memoryCopy, &imageBlit, &surfaces2D})
        BindObject(*object);
    return pushBuffer.instance;
}

// Points the pusher at the push buffer and waits until it has caught up with put.
InitializeResult StartPusher()
{
    driver.userArea = &Register32(NV_USER + (driver.fifoChannel << 16));
    *reinterpret_cast<volatile uint32_t *>(PUSHER_START_ADDRESS) = (reinterpret_cast<uintptr_t>(driver.head) & 0x0FFFFFFF) + 1;
    __asm__ __volatile__("wbinvd" ::: "memory");
    StartPushBuffer();
    profile::SetPushBufferPosition(GetPushBufferBase(), GetPushBufferSize(), &GetPushBufferOffset);
    uint32_t started = KeTickCount;
    for (;;) {
        uint32_t get = ReadPusherGet();
        if (get > 0x04000000) {
            Print("GPU: the push buffer engine reads from a wrong address\n");
            return InitializeResult::DMA_NOT_RESPONDING;
        }
        if (((get ^ reinterpret_cast<uintptr_t>(driver.put)) & 0x0FFFFFFF) == 0)
            break;
        if (KeTickCount - started > ENGINE_TIMEOUT_TICKS) {
            Print("GPU: the push buffer engine did not start in time\n");
            return InitializeResult::DMA_TIMEOUT;
        }
    }
    *reinterpret_cast<volatile uint32_t *>(PUSHER_START_ADDRESS) = 0xFFFFFFFF;
    return InitializeResult::SUCCESS;
}

// Binds the graphics objects to the subchannels, the DMA objects to the 3D class, and loads the fixed-function constants.
void BindSubchannelsAndConstants()
{
    PushBuffer push = BeginPush();
    push.MethodOn(Subchannel::MEMORY_COPY, NV20_TCL_PRIMITIVE_SET_MAIN_OBJECT, HANDLE_MEMORY_COPY)
        .MethodOn(Subchannel::IMAGE_BLIT, NV20_TCL_PRIMITIVE_SET_MAIN_OBJECT, HANDLE_IMAGE_BLIT)
        .MethodOn(Subchannel::SURFACES_2D, NV20_TCL_PRIMITIVE_SET_MAIN_OBJECT, HANDLE_SURFACES_2D)
        .MethodOn(Subchannel::THREE_D, NV20_TCL_PRIMITIVE_SET_MAIN_OBJECT, HANDLE_THREE_D)
        .MethodOn(Subchannel::MEMORY_COPY, NV20_TCL_PRIMITIVE_3D_SET_OBJECT0, HANDLE_BUFFER_7)
        .MethodOn(Subchannel::IMAGE_BLIT, NV20_TCL_PRIMITIVE_3D_SET_OBJECT5, HANDLE_SURFACES_2D)
        .MethodOn(Subchannel::IMAGE_BLIT, NV20_TCL_PRIMITIVE_3D_SET_OBJECT_UNKNOWN, HANDLE_ALL_MEMORY_3D)
        .MethodOn(Subchannel::SURFACES_2D, NV20_TCL_PRIMITIVE_3D_SET_OBJECT1, {HANDLE_ALL_MEMORY_3D, HANDLE_BLIT_TARGET});
    EndPush(push);

    push = BeginPush();
    push.Method(NV20_TCL_PRIMITIVE_3D_SET_OBJECT0, {HANDLE_BUFFER_2, HANDLE_ALL_MEMORY_3D, HANDLE_ALL_MEMORY_3D})
        .Method(NV20_TCL_PRIMITIVE_3D_SET_OBJECT2A, {HANDLE_ALL_MEMORY_3, HANDLE_COLOR_TARGET, HANDLE_DEPTH_TARGET, HANDLE_ALL_MEMORY_3D,
                                                     HANDLE_ALL_MEMORY_3D, HANDLE_BUFFER_8})
        .Method(NV20_TCL_PRIMITIVE_3D_SET_OBJECT8, HANDLE_REPORTS)
        .Method(NV20_TCL_PRIMITIVE_3D_ACTIVATE_COLORS, 0);
    EndPush(push);

    push = BeginPush();
    push.Method(NV097_SET_FLAT_SHADE_OP, 1)
        .MethodFloats(NV097_SET_EYE_POSITION, {0.0f, 0.0f, 0.0f, 1.0f})
        .Method(NV20_TCL_PRIMITIVE_3D_EDGE_FLAG, 1)
        .Method(NV20_TCL_PRIMITIVE_3D_TX_SHADER_OP, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_TX_SHADER_PREVIOUS, 0x00210000)
        .Method(NV097_SET_COMPRESS_ZBUFFER_EN, 1)
        .Method(NV097_SET_SHADOW_ZSLOPE_THRESHOLD, 0x7F800000)
        .Method(NV097_SET_ZMIN_MAX_CONTROL, 1);
    EndPush(push);

    push = BeginPush();
    for (int plane = 0; plane < 16; plane += 4)
        push.Matrix4x4Transposed(NV20_TCL_PRIMITIVE_3D_CLIP_PLANE_A(plane), IDENTITY_MATRIX);
    push.MethodFloats(NV097_SET_FOG_PLANE, {0.0f, 0.0f, 1.0f, 0.0f}).Method(NV20_TCL_PRIMITIVE_3D_VP_UPLOAD_CONST_ID, 0x3C);
    push.Header(NV20_TCL_PRIMITIVE_3D_VP_UPLOAD_CONST_X, 12);
    for (float constant : FIXED_PIPELINE_CONSTANTS)
        push.Float(constant);
    EndPush(push);
}

// The colour buffers (tile 0), the depth-stencil buffer when there is one (tile 1, with compression tags from 0), and the
// extra buffers (tile 2); each in its tile only when LayoutFor tiles it, the colour ones only while colour tiles are on.
InitializeResult CreateFramebuffers(const video::VideoMode &mode)
{
    int colorBits = ColorBitsPerPixel(driver.colorFormat, mode.bitsPerPixel);
    bool depth16 = driver.depthFormat == NV097_SET_SURFACE_FORMAT_ZETA_Z16;
    uint32_t depthBits = depth16 ? 16 : 32;
    driver.depthScale = static_cast<float>(depth16 ? 0xFFFF : 0xFFFFFF);
    driver.surfaceFormat = 0x100 | (driver.depthFormat << 4) | driver.colorFormat;
    driver.width = mode.width;
    driver.height = mode.height;
    // No render target until TargetBackBuffer: the first viewport is cut to this mode's screen, not to a target of the
    // mode the GPU ran at before.
    driver.renderTarget = RenderTarget{};

    SurfaceLayout color = LayoutFor((colorBits * driver.width) >> 3);
    driver.pitch = color.pitch;
    driver.framebufferBytes = color.pitch * driver.height;
    driver.framebufferMemoryBytes = TileAligned(driver.framebufferBytes * static_cast<uint32_t>(driver.framebufferCount));
    driver.framebufferMemory = AllocateGpuMemory(driver.framebufferMemoryBytes);
    if (driver.framebufferMemory == 0)
        return InitializeResult::OUT_OF_MEMORY;
    for (int index = 0; index < MAX_FRAMEBUFFERS; index++)
        driver.framebuffers[index] = index < driver.framebufferCount ? driver.framebufferMemory + index * driver.framebufferBytes : 0;
    if (color.tiled && ColorTilesEnabled())
        AssignTile(0, driver.framebufferMemory & PHYSICAL_ADDRESS_MASK, driver.framebufferMemoryBytes, color.pitch, 0, 0, 0);

    driver.depthStencil = 0;
    driver.depthStencilPitch = 0;
    driver.depthStencilBytes = 0;
    driver.depthStencilMemoryBytes = 0;
    driver.depthTagsEnd = 0;
    if (driver.depthBufferEnabled) {
        SurfaceLayout depth = LayoutFor((depthBits * driver.width) >> 3);
        driver.depthStencilPitch = depth.pitch;
        driver.depthStencilBytes = depth.pitch * driver.height;
        driver.depthStencilMemoryBytes = TileAligned(driver.depthStencilBytes);
        driver.depthStencil = AllocateGpuMemory(driver.depthStencilMemoryBytes);
        if (driver.depthStencil == 0)
            return InitializeResult::OUT_OF_MEMORY;
        // A depth tile with compression tags from 0 when they cover it (every mode up to 1280 x 960 at 32 bits; 1920 x
        // 1080 Z16 too), for 16-bit depth without the 32-bit flag.
        if (depth.tiled) {
            uint32_t tags = CompressionTagsFor(driver.depthStencilMemoryBytes);
            uint32_t flags = TILE_DEPTH;
            if (tags <= COMPRESSION_TAGS) {
                flags |= TILE_COMPRESSED | (depth16 ? 0 : TILE_DEPTH_32_BITS);
                driver.depthTagsEnd = tags;
            }
            AssignTile(1, driver.depthStencil & PHYSICAL_ADDRESS_MASK, driver.depthStencilMemoryBytes, depth.pitch, 0, 0, flags);
        }
    }

    driver.extraMemoryBytes = 0;
    if (driver.extraBufferCount > 0) {
        driver.extraMemoryBytes = TileAligned(driver.framebufferBytes * static_cast<uint32_t>(driver.extraBufferCount));
        uint32_t extraMemory = AllocateGpuMemory(driver.extraMemoryBytes);
        if (extraMemory == 0)
            return InitializeResult::OUT_OF_MEMORY;
        for (int index = 0; index < driver.extraBufferCount; index++)
            driver.extraBuffers[index] = extraMemory + index * driver.framebufferBytes;
        if (color.tiled && ColorTilesEnabled())
            AssignTile(2, extraMemory & PHYSICAL_ADDRESS_MASK, driver.extraMemoryBytes, color.pitch, 0, 0, 0);
    }
    return InitializeResult::SUCCESS;
}

// The 3D engine's default render state (the Direct3D defaults, as the dashboard leaves them).
void SetDefaultRenderState(const video::VideoMode &mode)
{
    // The flip counters: the GPU shows (reads) buffer 0 and draws (writes) buffer 1 of framebufferCount; with one buffer
    // it draws the one it shows, and FinishFrame never flips.
    auto count = static_cast<uint32_t>(driver.framebufferCount);
    PushBuffer push = BeginPush();
    push.Method(NV097_SET_FLIP_READ, {0, count > 1 ? 1u : 0u, count});
    EndPush(push);
    SetViewport(0, 0, mode.width, mode.height, 0.0f, 1.0f);
    push = BeginPush();
    push.Method(NV20_TCL_PRIMITIVE_3D_SHADER_TYPE, SHADER_TYPE_INTERNAL);
    EndPush(push);

    // No scissoring: eight rectangles over the whole screen, pixels inside their union accepted.
    push = BeginPush();
    push.Method(NV20_TCL_PRIMITIVE_3D_VIEWPORT_CLIP_MODE, 0);
    for (int rectangle = 0; rectangle < 8; rectangle++) {
        push.Method(NV20_TCL_PRIMITIVE_3D_VIEWPORT_CLIP_HORIZ(rectangle), static_cast<uint32_t>(mode.width - 1) << 16)
            .Method(NV20_TCL_PRIMITIVE_3D_VIEWPORT_CLIP_VERT(rectangle), static_cast<uint32_t>(mode.height - 1) << 16);
    }
    EndPush(push);

    // Comparison functions: 0x200 never, 0x201 less, 0x203 less or equal, 0x207 always. Blend factors 0 and 1.
    push = BeginPush();
    push.Method(NV20_TCL_PRIMITIVE_3D_DEPTH_FUNC, 0x203)
        .Method(NV20_TCL_PRIMITIVE_3D_ALPHA_FUNC_FUNC, 0x207)
        .Method(NV20_TCL_PRIMITIVE_3D_BLEND_FUNC_ENABLE, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_ALPHA_FUNC_ENABLE, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_ALPHA_FUNC_REF, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_BLEND_FUNC_SRC, 1)
        .Method(NV20_TCL_PRIMITIVE_3D_BLEND_FUNC_DST, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_DEPTH_WRITE_ENABLE, 1)
        .Method(NV20_TCL_PRIMITIVE_3D_DITHER_ENABLE, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_SHADE_MODEL, 0x1D01)
        .Method(NV20_TCL_PRIMITIVE_3D_COLOR_MASK, 0x01010101)
        .Method(NV20_TCL_PRIMITIVE_3D_STENCIL_OP_ZFAIL, 0x1E00)
        .Method(NV20_TCL_PRIMITIVE_3D_STENCIL_OP_ZPASS, 0x1E00)
        .Method(NV20_TCL_PRIMITIVE_3D_STENCIL_FUNC_FUNC, 0x207)
        .Method(NV20_TCL_PRIMITIVE_3D_STENCIL_FUNC_REF, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_STENCIL_FUNC_MASK, 0xFFFFFFFF)
        .Method(NV20_TCL_PRIMITIVE_3D_STENCIL_MASK, 0xFFFFFFFF)
        .Method(NV20_TCL_PRIMITIVE_3D_BLEND_EQUATION, 0x8006)
        .Method(NV20_TCL_PRIMITIVE_3D_BLEND_COLOR, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_SWATHWIDTH, 4)
        .Method(NV20_TCL_PRIMITIVE_3D_POLYGON_OFFSET_FACTOR, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_POLYGON_OFFSET_UNITS, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_POLYGON_OFFSET_POINT_ENABLE, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_POLYGON_OFFSET_LINE_ENABLE, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_POLYGON_OFFSET_FILL_ENABLE, 0)
        // The depth test on, and the stencil test when the depth buffer has stencil (as the driver always left them).
        .Method(NV20_TCL_PRIMITIVE_3D_DEPTH_TEST_ENABLE, 1)
        .Method(NV20_TCL_PRIMITIVE_3D_STENCIL_ENABLE, driver.depthFormat == NV097_SET_SURFACE_FORMAT_ZETA_Z24S8 ? 1 : 0);
    EndPush(push);

    // The ROP's "always read Z" bits (20, 27 and 28) off: with them on the GPU culls no hidden pixels early (measured on a
    // 1.6, 2026-12-06). Method 0x1D84 = 3 turns the culling by depth and by stencil on.
    bool laterRevision = (Register32(NV_PBUS_ROM_VERSION) & NV_PBUS_ROM_VERSION_MASK) != 0;
    uint32_t ropSettings = (laterRevision ? 0x45EAD10F : 0x45EAD10E) & ~0x18100000u;
    push = BeginPush();
    push.Method(NV20_TCL_PRIMITIVE_3D_VERTEX_BLEND_ENABLE, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_FOG_ENABLE, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_FOG_COLOR, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_POLYGON_MODE_FRONT, {0x1B02, 0x1B02})
        .Method(NV20_TCL_PRIMITIVE_3D_NORMALIZE_ENABLE, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_STENCIL_OP_FAIL, 0x1E00)
        .Method(NV20_TCL_PRIMITIVE_3D_FRONT_FACE, 0x900)
        .Method(NV20_TCL_PRIMITIVE_3D_CULL_FACE_ENABLE, 1)
        .Method(NV20_TCL_PRIMITIVE_3D_CULL_FACE, 0x405)
        .Method(NV20_TCL_PRIMITIVE_3D_COLOR_LOGIC_OP_ENABLE, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_LINE_SMOOTH_ENABLE, {0, 0})
        .Method(NV20_TCL_PRIMITIVE_3D_MULTISAMPLE, 0xFFFF0001)
        .Method(NV20_TCL_PRIMITIVE_3D_SHADOW_FUNC_FUNC, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_LINE_WIDTH, static_cast<uint32_t>(1.0f * 8.0f * driver.globalScale + 0.5f))
        .Method(NV20_TCL_PRIMITIVE_3D_WAIT_MAKESPACE, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_PARAMETER_A, 1)
        .Method(NV20_TCL_PRIMITIVE_3D_FIRE_INTERRUPT, SOFTWARE_SET_DXT1_NOISE)
        .Method(NV20_TCL_PRIMITIVE_3D_CULL_ENABLE, 3)
        .Method(NV20_TCL_PRIMITIVE_3D_WAIT_MAKESPACE, 0);
    PushRegisterWrite(push, NV_PGRAPH_DEBUG_5, NV_PGRAPH_DEBUG_5_ZCULL_SPARE2_ENABLED);
    PushRegisterWrite(push, NV_PGRAPH_UNKNOWN_400B80, ropSettings);
    EndPush(push);

    // The texture stages off, their bump-mapping matrices, border and colour-key colours zero, and coordinates
    // passed through.
    push = BeginPush();
    for (uint32_t stage = 0; stage < 4; stage++)
        push.Method(NV20_TCL_PRIMITIVE_3D_TX_ENABLE(stage), 0);
    for (uint32_t stage = 0; stage < 4; stage++) {
        if (stage < 3) {
            uint32_t bump = 0x1B68 + stage * 0x40;
            for (uint32_t word = 0; word < 6; word++)
                push.Method(bump + word * 4, 0);
        }
        push.Method(0x03C0 + stage * 0x10, {0, 0, 0})
            .Method(0x1B24 + stage * 0x40, 0)
            .Method(0x0AE0 + stage * 4, 0);
    }
    EndPush(push);
}

}  // namespace

const char *DescribeInitializeResult(InitializeResult result)
{
    switch (result) {
    case InitializeResult::SUCCESS:
        return "started";
    case InitializeResult::ALREADY_RUNNING:
        return "the GPU is already started";
    case InitializeResult::OUT_OF_MEMORY:
        return "not enough contiguous memory for the push buffer or framebuffers";
    case InitializeResult::INTERRUPT_TAKEN:
        return "another driver has the GPU's interrupt";
    case InitializeResult::CLOCK_NOT_SET_UP:
        return "the GPU's clock is not set up";
    case InitializeResult::UNEXPECTED_MEMORY_LAYOUT:
        return "the framebuffer memory is not configured as expected";
    case InitializeResult::NO_INSTANCE_MEMORY:
        return "the kernel gave no GPU instance memory";
    case InitializeResult::DMA_NOT_RESPONDING:
        return "the push buffer engine reads from a wrong address";
    case InitializeResult::DMA_TIMEOUT:
        return "the push buffer engine did not start in time";
    }
    return "unknown result";
}

bool SetPushBufferSize(size_t bytes)
{
    if (driver.running || bytes < 64 * 1024 || (bytes & (bytes - 1)) != 0)
        return false;
    driver.pushBufferBytes = bytes;
    return true;
}

bool SetExtraBufferCount(int count)
{
    if (driver.running || count < 0 || count > MAX_EXTRA_BUFFERS)
        return false;
    driver.extraBufferCount = count;
    return true;
}

bool SetFramebufferCount(int count)
{
    if (driver.running || count < 1 || count > MAX_FRAMEBUFFERS)
        return false;
    driver.framebufferCount = count;
    return true;
}

int GetFramebufferCount()
{
    return driver.framebufferCount;
}

bool SetDepthBufferEnabled(bool enabled)
{
    if (driver.running)
        return false;
    driver.depthBufferEnabled = enabled;
    return true;
}

bool IsDepthBufferEnabled()
{
    return driver.depthBufferEnabled;
}

size_t GetFramebufferBytes()
{
    if (!driver.running || driver.framebufferMemory == 0)
        return 0;
    return size_t{driver.framebufferMemoryBytes} + driver.depthStencilMemoryBytes + driver.extraMemoryBytes;
}

void SetColorFormat(uint32_t format)
{
    driver.colorFormat = format;
}

bool SetDepthFormat(uint32_t format)
{
    if (driver.running || (format != NV097_SET_SURFACE_FORMAT_ZETA_Z16 && format != NV097_SET_SURFACE_FORMAT_ZETA_Z24S8))
        return false;
    driver.depthFormat = format;
    return true;
}

uint32_t GetColorFormat()
{
    return driver.colorFormat;
}

uint32_t GetDepthFormat()
{
    return driver.depthFormat;
}

InitializeResult Acquire()
{
    if (driver.ownerCount > 0) {
        driver.ownerCount++;
        return InitializeResult::SUCCESS;
    }
    InitializeResult result = Initialize();
    if (result == InitializeResult::SUCCESS)
        driver.ownerCount = 1;
    return result;
}

bool IsAcquired()
{
    return driver.ownerCount > 0;
}

void Release()
{
    if (driver.ownerCount == 0)
        return;
    driver.ownerCount--;
    if (driver.ownerCount == 0)
        Shutdown();
}

bool ClaimState(const StateOwner &owner)
{
    if (driver.stateOwner == &owner)
        return false;
    driver.stateOwner = &owner;
    return true;
}

void InvalidateState()
{
    driver.stateOwner = nullptr;
}

void SetFrameResolveStep(FrameResolveStep step, void *data)
{
    driver.frameResolveStep = step;
    driver.frameResolveData = data;
}

void ResolveFrame()
{
    if (driver.frameResolveStep != nullptr)
        driver.frameResolveStep(driver.frameResolveData);
}

InitializeResult Initialize()
{
    if (driver.running)
        return InitializeResult::ALREADY_RUNNING;
    driver.keepingPicture = false;
    driver.stoppingThread = nullptr;
    driver.pushStatistics = PushBufferStatistics{};
    driver.threeDContexts[0] = 0;
    driver.threeDContexts[1] = 0;
    driver.fifoChannelsReady = 0;
    driver.fifoChannelModes = NV_PFIFO_MODE_ALL_PIO;
    driver.fifoChannel = 0;
    video::GammaRampEntry linear[video::GAMMA_RAMP_ENTRIES];
    for (size_t index = 0; index < video::GAMMA_RAMP_ENTRIES; index++) {
        auto value = static_cast<uint8_t>(index);
        linear[index] = video::GammaRampEntry{value, value, value};
    }
    video::SetGammaRamp(0, linear);
    driver.nextQueued = 0;
    driver.nextShown = 0;
    driver.framesFinished = 0;
    driver.framesShown = 0;
    for (volatile int &ready : driver.queuedReady)
        ready = 0;
    driver.framebufferMemory = 0;
    driver.depthStencil = 0;
    driver.stateOwner = nullptr;

    // Before the driver allocates anything or connects its interrupt, the FIFO stops and PGRAPH is reset: a title that
    // left through a quick reboot hands the GPU over as it ran, its pusher reading a push buffer and its 3D engine
    // drawing into buffers that are free memory now, and with interrupts pending that would reach a handler whose state
    // is not set up yet. The FIFO's interrupts stay off until StartFifo. Its framebuffer tiles go too, before the push
    // buffer is allocated where one of them may lie.
    driver.savedMasterEnable = Register32(NV_PMC_ENABLE);
    static_cast<void>(StopFifo());
    Register32(NV_PFIFO_INTR_EN_0) = NV_PFIFO_INTR_EN_0_ALL_DISABLE;
    ResetGraphicsEngine();
    ReleaseInheritedTiles();

    // The fence word: the GPU writes it, the CPU reads it, so it is uncached. It starts at the last fence inserted
    // before (fences keep counting across restarts).
    driver.dmaBuffer8 = AllocateSmallBuffer(PAGE_READWRITE | PAGE_NOCACHE);
    if (driver.dmaBuffer8 != nullptr)
        *driver.dmaBuffer8 = driver.lastFence;
    driver.dmaBuffer2 = AllocateSmallBuffer();
    driver.dmaBuffer7 = AllocateSmallBuffer();
    driver.reportBuffer = static_cast<uint32_t *>(MmAllocateContiguousMemoryEx(REPORT_BUFFER_BYTES, 0, ALL_MEMORY_LIMIT, 0, PAGE_READWRITE | PAGE_NOCACHE));
    if (driver.reportBuffer != nullptr)
        memset(driver.reportBuffer, 0, REPORT_BUFFER_BYTES);
    if (driver.dmaBuffer8 == nullptr || driver.dmaBuffer2 == nullptr || driver.dmaBuffer7 == nullptr || driver.reportBuffer == nullptr)
        return InitializeResult::OUT_OF_MEMORY;
    size_t pushBytes = driver.pushBufferBytes + 8 * 1024;
    driver.head = static_cast<uint32_t *>(MmAllocateContiguousMemoryEx(pushBytes, 0, ALL_MEMORY_LIMIT, 0, PAGE_READWRITE | PAGE_WRITECOMBINE));
    if (driver.head == nullptr)
        return InitializeResult::OUT_OF_MEMORY;
    memset(driver.head, 0, pushBytes);
    driver.tail = driver.head + driver.pushBufferBytes / 4;
    driver.put = driver.head;
    driver.lastGet = nullptr;

    NtCreateEvent(&driver.verticalBlankEvent, nullptr, NotificationEvent, FALSE);
    Register32(NV_PBUS_PCI_NV_1) |= NV_PBUS_PCI_NV_1_BUS_MASTER_ENABLED;
    Register32(PCRTC_INTR_EN) = PCRTC_INTR_EN_VBLANK_DISABLED;
    Register32(NV_PTIMER_INTR_EN_0) = NV_PTIMER_INTR_EN_0_ALARM_DISABLED;
    if (!ConnectInterrupt()) {
        FreeIfAllocated(driver.dmaBuffer8);
        FreeIfAllocated(driver.dmaBuffer2);
        FreeIfAllocated(driver.dmaBuffer7);
        FreeIfAllocated(driver.reportBuffer);
        FreeIfAllocated(driver.head);
        driver.dmaBuffer8 = driver.dmaBuffer2 = driver.dmaBuffer7 = driver.reportBuffer = nullptr;
        driver.head = driver.put = nullptr;
        NtClose(driver.verticalBlankEvent);
        return InitializeResult::INTERRUPT_TAKEN;
    }

    driver.savedFramebufferConfig0 = Register32(NV_PFB_CFG0);
    driver.savedFramebufferConfig1 = Register32(NV_PFB_CFG1);
    driver.savedScanoutStart = reinterpret_cast<uintptr_t>(video::GetFramebuffer()) & PHYSICAL_ADDRESS_MASK;
    driver.savedScanoutPitch = GetScanoutPitch();
    Register32(NV_PBUS_PCI_NV_12) = NV_PBUS_PCI_NV_12_ROM_DECODE_DISABLED;
    Register32(NV_PBUS_PCI_NV_3) = NV_PBUS_PCI_NV_3_LATENCY_TIMER_248_CLOCKS;
    Register32(NV_PMC_ENABLE) = NV_PMC_ENABLE_ALL_ENABLE;
    Register32(NV_PMC_INTR_EN_0) = NV_PMC_INTR_EN_0_INTA_HARDWARE;

    // PTIMER counts at TIMER_HZ, from the GPU clock the PLL makes.
    uint32_t pll = Register32(NV_PRAMDAC_NVPLL_COEFF);
    uint32_t mDivider = pll & NV_PRAMDAC_NVPLL_COEFF_MDIV;
    uint32_t nMultiplier = (pll & NV_PRAMDAC_NVPLL_COEFF_NDIV) >> 8;
    uint32_t pDivider = (pll & NV_PRAMDAC_NVPLL_COEFF_PDIV) >> 16;
    if (mDivider == 0) {
        Shutdown();
        return InitializeResult::CLOCK_NOT_SET_UP;
    }
    uint32_t numerator;
    uint32_t denominator;
    TimerFraction(((CRYSTAL_HZ * nMultiplier) / (1u << pDivider)) / mDivider, &numerator, &denominator);
    Register32(NV_PTIMER_NUMERATOR) = numerator - 1;
    Register32(NV_PTIMER_DENOMINATOR) = denominator - 1;
    Register32(NV_PTIMER_ALARM_0) = 0xFFFFFFFF;

    if ((Register32(NV_PFB_CFG0) & NV_PFB_CFG0_PART_3) != 3) {
        Shutdown();
        return InitializeResult::UNEXPECTED_MEMORY_LAYOUT;
    }
    SIZE_T reservedOffset;
    if (MmClaimGpuInstanceMemory(0xFFFFFFFF, &reservedOffset) == nullptr) {
        Shutdown();
        return InitializeResult::NO_INSTANCE_MEMORY;
    }

    // Instance memory: the hash table at the kernel's offset, the channel records 4 KB after it, then 0x20 bytes, then
    // the objects.
    driver.hashTableOffset = reservedOffset + NV_PRAMIN;
    Register32(NV_PFIFO_RAMHT) = ((reservedOffset >> 8) & NV_PFIFO_RAMHT_BASE_ADDRESS) | NV_PFIFO_RAMHT_SEARCH_128;
    driver.channelRecordsOffset = reservedOffset + NV_PRAMIN + 0x1000;
    uint32_t unknownOffset = reservedOffset + NV_PRAMIN + 0x1080;
    uint32_t recordsFlag = ((driver.channelRecordsOffset + 0x80) & 0x1FC00) | 0x200;
    Register32(NV_PFIFO_RAMFC) = (recordsFlag << 7) | ((driver.channelRecordsOffset >> 8) & NV_PFIFO_RAMFC_BASE_ADDRESS);
    driver.freeInstance = (unknownOffset - NV_PRAMIN + 0x20) >> 4;
    Register32(NV_PFB_NVM) = Register32(NV_PFB_NVM) & NV_PFB_NVM_MODE_DISABLE;
    for (uint32_t offset = 0; offset < INSTANCE_MEMORY_BYTES; offset += 4)
        Register32(NV_PRAMIN + reservedOffset + offset) = 0;
    driver.graphicsContextTable = driver.freeInstance;
    driver.freeInstance += 8;

    SetDisplayEngineDefaults();
    driver.loadedContext = NO_CONTEXT;
    Register32(NV_PGRAPH_CHANNEL_CTX_TABLE) = driver.graphicsContextTable & NV_PGRAPH_CHANNEL_CTX_TABLE_INST;
    InstanceWord(driver.graphicsContextTable, 0) = 0;
    InstanceWord(driver.graphicsContextTable, 4) = 0;

    Register32(NV_PFIFO_CACHE1_PUT) = 0;
    Register32(NV_PFIFO_CACHE1_GET) = 0;
    Register32(NV_PFIFO_CACHE1_DMA_PUT) = 0;
    Register32(NV_PFIFO_CACHE1_DMA_GET) = 0;
    Register32(NV_PFIFO_CACHE0_HASH) = 0;
    Register32(NV_PFIFO_CACHE1_HASH) = 0;
    Register32(NV_PFIFO_MODE) = NV_PFIFO_MODE_ALL_PIO;
    Register32(NV_PFIFO_DMA) = NV_PFIFO_DMA_NOT_PENDING;
    Register32(NV_PFIFO_SIZE) = 0;
    Register32(NV_PFIFO_CACHE1_DMA_STATE) = 0;
    Register32(NV_PFIFO_RUNOUT_PUT) = 0;
    Register32(NV_PFIFO_RUNOUT_GET) = 0;
    driver.running = true;

    StartGraphicsEngine();
    StartFifo();
    CreateObjects();
    InitializeResult started = StartPusher();
    if (started != InitializeResult::SUCCESS) {
        Shutdown();
        return started;
    }
    BindSubchannelsAndConstants();

    video::VideoMode mode = video::GetMode();
    InitializeResult created = CreateFramebuffers(mode);
    if (created != InitializeResult::SUCCESS) {
        Shutdown();
        return created;
    }
    driver.globalScale = 1.0f;
    SetDefaultRenderState(mode);

    memset(reinterpret_cast<void *>(driver.framebuffers[0]), 0, driver.framebufferBytes);
    if (driver.depthStencil != 0)
        memset(reinterpret_cast<void *>(driver.depthStencil), 0, driver.depthStencilBytes);
    driver.backIndex = driver.framebufferCount > 1 ? 1 : 0;
    TargetBackBuffer();
    driver.frontIndex = 0;
    // The picture on screen (the previous title's last frame, a splash, or the video mode's black framebuffer) stays
    // there until the first frame is queued, as stock titles leave it.
    driver.keptPicturePitch = driver.savedScanoutPitch;
    driver.showingOtherScreen = true;
    driver.keepingPicture = true;

    driver.shutdownRegistration.NotificationRoutine = ShutdownAtReboot;
    driver.shutdownRegistration.Priority = 0;
    HalRegisterShutdownNotification(&driver.shutdownRegistration, TRUE);
    return InitializeResult::SUCCESS;
}

void ShutdownWithoutWaiting()
{
    __asm__ __volatile__("cli" ::: "memory");
    Register32(PCRTC_INTR) = PCRTC_INTR_VBLANK_RESET;
    Register32(PCRTC_INTR_EN) = PCRTC_INTR_EN_VBLANK_DISABLED;
    Register32(NV_PMC_INTR_EN_0) = NV_PMC_INTR_EN_0_INTA_DISABLED;
    driver.running = false;
    DisconnectInterrupt();
    KeRemoveQueueDpc(&driver.dpc);
    HalRegisterShutdownNotification(&driver.shutdownRegistration, FALSE);
    __asm__ __volatile__("sti" ::: "memory");
}

void Shutdown()
{
    // From here the title's other threads stop at the push buffer (driver.h).
    driver.stoppingThread = KeGetCurrentThread();
    HalRegisterShutdownNotification(&driver.shutdownRegistration, FALSE);
    if (driver.put != nullptr && driver.userArea != nullptr) {
        // Lets the GPU finish, then sends the pusher back to the head and waits until it is there.
        StartPushBuffer();
        WaitForIdle();
        *driver.put = (reinterpret_cast<uintptr_t>(driver.head) & 0x0FFFFFFF) + 1;
        driver.put = driver.head;
        StartPushBuffer();
        uint32_t started = KeTickCount;
        for (;;) {
            uint32_t get = ReadPusherGet();
            if (get > 0x04000000) {
                Print("GPU: wrong get address at shutdown\n");
                break;
            }
            if ((get & 0x0FFFFFFF) == (reinterpret_cast<uintptr_t>(driver.head) & 0x0FFFFFFF))
                break;
            if (KeTickCount - started > ENGINE_TIMEOUT_TICKS) {
                Print("GPU: the push buffer engine stayed busy at shutdown\n");
                break;
            }
        }
    }
    while (driver.queuedReady[driver.nextQueued] != 0) {
        // Waits for a queued flip to happen.
    }
    // At a reboot into another title, the frame on screen is copied for it, unless the screen shows something else
    // (a kept picture, the depth buffer).
    // The copy is shown at once, before the framebuffers and their tiles go.
    const uint8_t *savedPicture = nullptr;
    if (std::exchange(driver.savePictureAtShutdown, false) && !driver.showingOtherScreen) {
        const auto *front = reinterpret_cast<const uint8_t *>(GetFrontBuffer());
        if (front != nullptr)
            savedPicture = video::SavePictureForNextTitle(front, driver.pitch);
    }
    driver.running = false;
    DisconnectInterrupt();
    KeRemoveQueueDpc(&driver.dpc);
    // The GPU reads nothing any more.
    ReleaseDeferredMemory();
    driver.ownerCount = 0;
    driver.stateOwner = nullptr;

    if (driver.extraBufferCount > 0)
        FreeIfAllocated(driver.extraBuffers[0]);
    FreeIfAllocated(driver.depthStencil);
    FreeIfAllocated(driver.framebufferMemory);
    FreeIfAllocated(driver.dmaBuffer8);
    FreeIfAllocated(driver.dmaBuffer2);
    FreeIfAllocated(driver.dmaBuffer7);
    FreeIfAllocated(driver.reportBuffer);
    FreeIfAllocated(driver.head);
    driver.extraBuffers[0] = 0;
    driver.depthStencil = 0;
    driver.framebufferMemory = 0;
    for (uint32_t &framebuffer : driver.framebuffers)
        framebuffer = 0;
    driver.dmaBuffer8 = driver.dmaBuffer2 = driver.dmaBuffer7 = driver.reportBuffer = nullptr;
    driver.head = driver.put = nullptr;
    profile::SetPushBufferPosition(0, 0, nullptr);
    // The FIFO goes to channel 1 below: channel 0's user area is not read again.
    driver.userArea = nullptr;
    if (AvGetSavedDataAddress() == nullptr)
        video::SetOutputEnabled(false);

    // The FIFO and the graphics engine as the kernel left them.
    for (int tile = 0; tile < TILE_COUNT; tile++)
        ReleaseTile(tile, true);
    ForgetSpareTiles();
    Register32(NV_PFIFO_DMA_TIMESLICE) = NV_PFIFO_DMA_TIMESLICE_ALL_DISABLE;
    // Drains the FIFO and leaves the DMA pusher stopped.
    StopFifoForTiles();
    Register32(NV_PFIFO_CACHES) = NV_PFIFO_CACHES_ALL_DISABLE;
    Register32(NV_PFIFO_CACHE0_PUSH0) = NV_PFIFO_CACHE0_PUSH0_ACCESS_DISABLE;
    Register32(NV_PFIFO_CACHE0_PULL0) = NV_PFIFO_CACHE0_PULL0_ACCESS_DISABLE;
    Register32(NV_PFIFO_CACHE1_PUSH0) = NV_PFIFO_CACHE1_PUSH0_ACCESS_DISABLE;
    Register32(NV_PFIFO_CACHE1_PULL0) = NV_PFIFO_CACHE1_PULL0_ACCESS_DISABLE;
    SetFifoChannel(1);
    Register32(NV_PFIFO_CACHE1_PUT) = 0;
    Register32(NV_PFIFO_CACHE1_GET) = 0;
    uint32_t savedCaches = Register32(NV_PFIFO_CACHES);
    uint32_t savedPush = Register32(NV_PFIFO_CACHE1_PUSH0);
    uint32_t savedPull = Register32(NV_PFIFO_CACHE1_PULL0);
    Register32(NV_PFIFO_CACHES) = NV_PFIFO_CACHES_ALL_DISABLE;
    Register32(NV_PFIFO_CACHE1_PUSH0) = NV_PFIFO_CACHE1_PUSH0_ACCESS_DISABLE;
    Register32(NV_PFIFO_CACHE1_PULL0) = NV_PFIFO_CACHE1_PULL0_ACCESS_DISABLE;
    // Channels 0 and 1 with nothing left to read: get = put, no method in progress.
    if (driver.fifoChannelsReady != 0) {
        for (uint32_t channel = 0; channel < 2; channel++) {
            volatile uint32_t *record = &Register32(driver.channelRecordsOffset + channel * 64);
            record[1] = record[0];
            record[4] = 0;
        }
    }
    Register32(NV_PFIFO_CACHE1_PULL0) = savedPull;
    Register32(NV_PFIFO_CACHE1_PUSH0) = savedPush;
    Register32(NV_PFIFO_CACHES) = savedCaches;
    Register32(NV_PFIFO_DMA) = NV_PFIFO_DMA_NOT_PENDING;
    Register32(NV_PFIFO_INTR_EN_0) = NV_PFIFO_INTR_EN_0_ALL_DISABLE;
    LoadGraphicsContext(NO_CONTEXT);

    Register32(NV_PFB_CFG0) = driver.savedFramebufferConfig0;
    Register32(NV_PFB_CFG1) = driver.savedFramebufferConfig1;
    Register32(NV_PMC_ENABLE) = driver.savedMasterEnable;
    // The interrupt is disconnected; the vertical blank interrupt stays off so it is not left pending for the next title.
    Register32(PCRTC_INTR) = PCRTC_INTR_VBLANK_RESET;
    Register32(PCRTC_INTR_EN) = PCRTC_INTR_EN_VBLANK_DISABLED;
    Register32(NV_PMC_INTR_EN_0) = NV_PMC_INTR_EN_0_INTA_DISABLED;
    if (savedPicture != nullptr) {
        NtClose(driver.verticalBlankEvent);
        return;
    }
    SetScanoutPitch(driver.savedScanoutPitch);
    // The video mode's framebuffer again, made anew when an OpenGL context released it.
    uint8_t *screen = video::GetFramebuffer();
    Register32(PCRTC_START) = screen != nullptr ? reinterpret_cast<uintptr_t>(screen) & PHYSICAL_ADDRESS_MASK : driver.savedScanoutStart;
    NtClose(driver.verticalBlankEvent);
}

}  // namespace xodk::graphics::gpu
