// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2007 Guillaume Lamonoca
// SPDX-FileCopyrightText: 2017 espes
// SPDX-FileCopyrightText: 2017-2020 Jannik Vogel
// SPDX-FileCopyrightText: 2018-2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2019 Lucas Jansson
// SPDX-FileCopyrightText: 2021-2025 Erik Abair
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the GPU driver's files share: the register accessors, the driver's state, and the functions one file uses from
// another. The driver is <xodk/graphics/gpu.hpp>'s implementation.
//
// The GPU's instance memory (PRAMIN) holds the FIFO's hash table and channel records, the DMA and graphics objects, and
// the graphics context; the driver lays it out from the kernel's reserved block on (Initialize) and keeps the next free
// 16-byte block in freeInstance. Some state changes must happen in order with the methods around them: the push buffer
// fires a software interrupt (method 0x100) that the driver's DPC answers (RunSoftwareMethod).

#pragma once

#include "graphics/gpu/engine_registers.h"
#include "graphics/gpu/nv20_methods.h"

#include <cstdint>
#include <xodk/graphics/gpu.hpp>
#include "runtime/kernel/kernel.h"

namespace xodk::graphics::gpu {

// --- Registers

inline constexpr uintptr_t GPU_REGISTERS = 0xFD000000;

inline volatile uint32_t &Register32(uint32_t offset)
{
    return *reinterpret_cast<volatile uint32_t *>(GPU_REGISTERS + offset);
}

inline volatile uint8_t &Register8(uint32_t offset)
{
    return *reinterpret_cast<volatile uint8_t *>(GPU_REGISTERS + offset);
}

// A word of instance memory, at its 16-byte block plus a byte offset.
inline volatile uint32_t &InstanceWord(uint32_t block, uint32_t offset)
{
    return Register32(NV_PRAMIN + (block << 4) + offset);
}

// The GPU sees memory at physical addresses; contiguous memory is mapped at 0x80000000 and up.
inline constexpr uint32_t PHYSICAL_ADDRESS_MASK = 0x03FFFFFF;

template <typename Type>
uint32_t PhysicalAddressOf(Type *pointer)
{
    return reinterpret_cast<uintptr_t>(pointer) & PHYSICAL_ADDRESS_MASK;
}

// --- Software methods: the push buffer sets PARAMETER_A (and _B) and fires one of these

inline constexpr uint32_t SOFTWARE_SET_REGISTER = 0xB2A;    // register A = B
inline constexpr uint32_t SOFTWARE_SET_DXT1_NOISE = 0xBAA;  // the DXT1 noise flag = A
inline constexpr uint32_t SOFTWARE_FRAME_FINISHED = 0xFAB;  // back buffer A is ready to show

// --- State

inline constexpr int MAX_EXTRA_BUFFERS = 8;
inline constexpr int MAX_FRAMEBUFFERS = 3;
inline constexpr int NO_CONTEXT = -1;
// Kernel ticks (ms) the driver waits for the push buffer engine before it reports a fault.
inline constexpr uint32_t ENGINE_TIMEOUT_TICKS = 100;
// A report slot: a 64-bit time stamp, the count, a word the GPU writes 0 into (nxdk_pgraph_tests' zpass tests).
inline constexpr uint32_t REPORT_SLOT_BYTES = 16;
inline constexpr uint32_t REPORT_BUFFER_BYTES = (REPORT_SLOTS + PROFILE_REPORT_SLOTS) * REPORT_SLOT_BYTES;

struct DriverState {
    bool running = false;
    uint32_t colorFormat = NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8;
    uint32_t depthFormat = NV097_SET_SURFACE_FORMAT_ZETA_Z24S8;
    size_t pushBufferBytes = 512 * 1024;
    int extraBufferCount = 0;
    // The colour buffers (1 to MAX_FRAMEBUFFERS) and whether there is a depth-stencil buffer (SetFramebufferCount,
    // SetDepthBufferEnabled).
    int framebufferCount = MAX_FRAMEBUFFERS;
    bool depthBufferEnabled = true;
    // Waits after each block until the GPU has read it, so a GPU error points at the last block (slow; for debugging).
    bool traceMode = false;

    // The interrupt and the event vertical blank waiters wait on.
    KINTERRUPT interrupt;
    KDPC dpc;
    HANDLE verticalBlankEvent;
    volatile uint32_t verticalBlankCount = 0;
    HAL_SHUTDOWN_REGISTRATION shutdownRegistration;

    // What Shutdown restores.
    uint32_t savedMasterEnable;
    uint32_t savedFramebufferConfig0;
    uint32_t savedFramebufferConfig1;
    uint32_t savedScanoutStart;
    uint32_t savedScanoutPitch;

    // Small buffers some DMA objects point at.
    uint32_t *dmaBuffer2 = nullptr;
    uint32_t *dmaBuffer7 = nullptr;
    uint32_t *dmaBuffer8 = nullptr;
    // The report slots NV097_GET_REPORT writes (the report DMA object; uncached, the CPU reads them).
    uint32_t *reportBuffer = nullptr;

    // The push buffer, a ring from head to tail: the next block at put, which may write up to reservedEnd; the engine's
    // put and get registers in the user area.
    uint32_t *head = nullptr;
    uint32_t *tail = nullptr;
    uint32_t *put = nullptr;
    // put as the GPU was last told it (StartPushBuffer): blocks after it wait for the next start (EndPushBatched).
    uint32_t *startedPut = nullptr;
    uint32_t pushStarts = 0;  // the times the GPU was started on the push buffer (detail::CountPushStarts)
    uint32_t *reservedEnd = nullptr;
    volatile uint32_t *userArea = nullptr;
    // Where the block being written started, and what the push buffer has carried since the GPU started
    // (GetPushBufferStatistics).
    uint32_t *blockStart = nullptr;
    // Where the pusher was when its get register was last read (null: not known since put last moved back to the
    // head): it only moves on from there, so room it shows is there (Reserve reads the register only when it is not).
    uint32_t *lastGet = nullptr;
    PushBufferStatistics pushStatistics{};
    // The thread running Shutdown (from Shutdown's start until the next Initialize). At a reboot that is the thread
    // that called HalReturnToFirmware, while the title's other threads still run: one that reaches the push buffer
    // then stops for good instead of reading the user area of a channel that is no longer current or a freed ring.
    PKTHREAD stoppingThread = nullptr;

    // Fences: the last value inserted, and the uncached word the GPU writes each value to once the rendering before it
    // is done (the semaphore DMA object, dmaBuffer8).
    uint32_t lastFence = 0;

    // Who started the GPU (Acquire counts them), and the client whose state the 3D engine holds (ClaimState).
    int ownerCount = 0;
    const StateOwner *stateOwner = nullptr;
    // The step that copies a client's frame into the back buffer before another draws over it (SetFrameResolveStep).
    FrameResolveStep frameResolveStep = nullptr;
    void *frameResolveData = nullptr;

    // Instance memory: the FIFO's hash table and channel records (byte offsets from GPU_REGISTERS), the graphics
    // context table and contexts, and the next free block.
    uint32_t hashTableOffset;
    uint32_t channelRecordsOffset;
    uint32_t graphicsContextTable;
    uint32_t graphicsContexts[2] = {0, 0};
    uint32_t threeDContexts[2] = {0, 0};
    uint32_t freeInstance;
    int loadedContext = NO_CONTEXT;

    uint32_t fifoChannelsReady = 0;
    uint32_t fifoChannelModes = 0;
    uint32_t fifoChannel = 0;

    // The DMA objects the render targets go through: 9 colour, 10 depth-stencil, 11 blits.
    uint32_t colorTargetInstance;
    uint32_t depthTargetInstance;
    uint32_t blitTargetInstance;

    // Framebuffers: the size, pitch and bytes of one colour buffer; the memory allocated for the colour buffers, the
    // depth-stencil buffer (0 when there is none) and the extra buffers.
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t pitch = 0;
    uint32_t framebufferBytes = 0;
    uint32_t framebufferMemory = 0;
    uint32_t framebufferMemoryBytes = 0;
    uint32_t framebuffers[MAX_FRAMEBUFFERS] = {};
    uint32_t surfaceFormat = 0;
    uint32_t extraBuffers[MAX_EXTRA_BUFFERS] = {};
    uint32_t extraMemoryBytes = 0;
    uint32_t depthStencil = 0;
    uint32_t depthStencilPitch = 0;
    uint32_t depthStencilBytes = 0;
    uint32_t depthStencilMemoryBytes = 0;
    // The compression tags the window's depth buffer takes from 0 (0 when it has none).
    uint32_t depthTagsEnd = 0;
    // Whether the render target set last has a depth-stencil buffer (ClearDepthStencil and FillDepthStencil skip it
    // otherwise, since the colour buffer stands in for it).
    bool targetHasDepthStencil = true;
    // The render target set last (GetRenderTarget).
    RenderTarget renderTarget;
    float depthScale = 0;
    float globalScale = 1;
    int frontIndex = 0;
    int backIndex = 1;
    bool showingOtherScreen = false;
    // The picture kept on screen until a frame is queued (from Initialize, or KeepPictureUntilNextFrame), and the
    // display's pitch for it (the vertical blank sets the framebuffers' when it shows the frame).
    volatile bool keepingPicture = false;
    uint32_t keptPicturePitch = 0;
    // Set by the reboot into another title: Shutdown leaves the picture on screen for it (video::SavePictureForNextTitle).
    bool savePictureAtShutdown = false;

    // The frames queued for the vertical blank: the next slot FinishFrame fills and the next one the vertical blank
    // shows, each slot's framebuffer index and whether it is ready.
    int nextQueued = 0;
    int nextShown = 0;
    int queuedIndex[MAX_FRAMEBUFFERS] = {};
    volatile int queuedReady[MAX_FRAMEBUFFERS] = {};
    // Frames FinishFrame queued, and frames the vertical blank has shown, since Initialize.
    volatile uint32_t framesFinished = 0;
    volatile uint32_t framesShown = 0;
};

extern DriverState driver;

// --- Across the driver's files

// The vertical blank, graphics and FIFO interrupt work, also polled while the driver waits.
void HandleVerticalBlank();
uint32_t HandleGraphicsInterrupt();
uint32_t HandleFifoInterrupt();
bool ConnectInterrupt();
void DisconnectInterrupt();

// Loads graphics context (or NO_CONTEXT), saving the loaded one.
void LoadGraphicsContext(int context);

// Makes channel the FIFO's current channel, saving the current one's record.
void SetFifoChannel(uint32_t channel);

// Waits until the FIFO has nothing queued for the tiles, then stops its DMA; returns the DMA push state to restore.
uint32_t StopFifoForTiles();

// Tiles: eight address ranges with their own pitch, through which every access to the memory goes, laid out so the GPU
// reads and writes a surface in its own blocks. The 3D engine's early depth rejection (Z-cull) works only on a depth
// buffer inside one (tests/gl_depth_culling, a 1.6, 2026-12-06). Tiles 0 to 2 hold the framebuffers (start_and_stop.cpp),
// the rest, the spare tiles, render targets' buffers (tiled_buffers.cpp).
inline constexpr uint32_t TILE_ALIGNMENT = 0x4000;
inline constexpr int TILE_COUNT = 8;
inline constexpr int FIRST_SPARE_TILE = 3;

// Depth compression: one tag a 64-byte packet of a depth tile, 76,800 in all, handed out in groups of 256 (a tile's
// first tag is a multiple of 256). The window's depth buffer takes them from 0 (DriverState::depthTagsEnd).
inline constexpr uint32_t COMPRESSION_TAGS = 76800;
inline constexpr uint32_t COMPRESSION_TAG_GROUP = 256;
inline constexpr uint32_t BYTES_PER_COMPRESSION_TAG = 64;
// AssignTile's flags: a depth buffer's tile (without it, a colour buffer's), with compression, and for 32-bit depth.
inline constexpr uint32_t TILE_DEPTH = 0x00000001;
inline constexpr uint32_t TILE_COMPRESSED = 0x80000000;
inline constexpr uint32_t TILE_DEPTH_32_BITS = 0x04000000;

// The compression tags a depth tile of bytes takes, rounded up to whole groups.
[[nodiscard]] constexpr uint32_t CompressionTagsFor(uint32_t bytes)
{
    uint32_t tags = (bytes + BYTES_PER_COMPRESSION_TAG - 1) / BYTES_PER_COMPRESSION_TAG;
    return (tags + COMPRESSION_TAG_GROUP - 1) / COMPRESSION_TAG_GROUP * COMPRESSION_TAG_GROUP;
}

// A surface's pitch, and whether it is tiled.
struct SurfaceLayout {
    uint32_t pitch;
    bool tiled;
};

// The layout of a surface of bytesPerLine: tiled at the smallest tile pitch that holds a line when that wastes at most
// an eighth of each line (640, 720 and 1280 pixels wide), else untiled at bytesPerLine aligned to 64 (1920 pixels wide at
// 32 bits, whose tile pitch would take a third more memory). The surface methods and the CRTC use the same pitch, which
// must match the tile's: the 3D engine addresses a tiled surface by the tile's pitch.
[[nodiscard]] SurfaceLayout LayoutFor(uint32_t bytesPerLine);

// bytes rounded up to the tiles' alignment.
[[nodiscard]] uint32_t TileAligned(uint32_t bytes);

// When memory is a buffer in a spare tile (AllocateDepthBuffer, AllocateColorBuffer): waits for fence (0: none) and for
// the GPU to go idle, gives the tile (and its compression tags) back and returns true (memory.cpp then frees the
// memory). False for any other memory.
bool ReleaseSpareTile(const void *memory, uint32_t fence);

// Whether colour buffers are tiled (SetColorTilesEnabled; on by default).
[[nodiscard]] bool ColorTilesEnabled();

// Forgets what the spare tiles held (at shutdown, which releases every tile; the GPU has stopped).
void ForgetSpareTiles();

// Copies the framebuffer tiles the kernel set up into PGRAPH, and sets or releases one.
void CopyTilesToGraphics();
bool AssignTile(int index, uint32_t address, uint32_t bytes, uint32_t pitch, uint32_t zStartTag, uint32_t zOffset, uint32_t flags);
void ReleaseTile(int index, bool clearZOffset);

// Makes every framebuffer tile the title before left invalid, in PFB (CopyTilesToGraphics then carries that into
// PGRAPH). For a driver start, with the FIFO stopped and PGRAPH reset.
void ReleaseInheritedTiles();

// A graphics object of objectClass with handle, in new instance memory.
[[nodiscard]] DmaObject CreateGraphicsObject(uint32_t handle, uint32_t objectClass);

// Makes the engine read the push buffer up to put.
void StartPushBuffer();

// Starts the GPU on blocks EndPushBatched left waiting, before anything waits for the GPU.
void StartPendingBlocks();

// The pusher's get register (where it reads next). A thread other than the one shutting the GPU down stops here for
// good; once the GPU is shut down, the push buffer reads as fully read (get = put).
uint32_t ReadPusherGet();

// Waits until the 3D engine is idle (not for the push buffer): for the driver's context switches and tile changes. After
// 2 s it reports the engine's status and returns.
void WaitForEngineIdle();

// Whether the pusher has read everything up to put.
[[nodiscard]] bool HasReadPushBuffer();

// Frees the GPU memory whose fences have passed (heap.cpp), and all of it at shutdown.
void CollectFreedMemory();
void ReleaseDeferredMemory();

// Writes value to a GPU register in order with the push buffer (software method SET_REGISTER).
PushBuffer &PushRegisterWrite(PushBuffer &push, uint32_t offset, uint32_t value);

// The bytes from one line to the next the CRTC scans out with (CR13, CR19 and CR25), and setting it (a multiple of 8).
[[nodiscard]] uint32_t GetScanoutPitch();
void SetScanoutPitch(uint32_t bytes);


}  // namespace xodk::graphics::gpu
