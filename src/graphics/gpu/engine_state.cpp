// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2007 Guillaume Lamonoca
// SPDX-FileCopyrightText: 2017 espes
// SPDX-FileCopyrightText: 2017-2020 Jannik Vogel
// SPDX-FileCopyrightText: 2018-2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2019 Lucas Jansson
// SPDX-FileCopyrightText: 2021-2025 Erik Abair
// SPDX-FileCopyrightText: 2026 XODK contributors

// The GPU's engine state in registers and instance memory: loading graphics contexts, switching FIFO channels, the
// framebuffer tiles (address ranges with their own pitch and depth compression, mirrored in PFB, PGRAPH and PGRAPH's
// RDI), and the DMA and graphics objects methods name.

#include "graphics/gpu/driver.h"

#include <iterator>
#include <xodk/debug/output.hpp>

namespace xodk::graphics::gpu {

namespace {

// The RDI select of the tile registers, and an RDI index in it.
constexpr uint32_t TILE_RDI_SELECT = 0xEA;

constexpr uint32_t TileRdiIndex(uint32_t address)
{
    return ((TILE_RDI_SELECT << 16) & NV_PGRAPH_RDI_INDEX_SELECT) | (address & NV_PGRAPH_RDI_INDEX_ADDRESS);
}

void WriteTileRdi(uint32_t address, uint32_t value)
{
    Register32(NV_PGRAPH_RDI_INDEX) = TileRdiIndex(address);
    Register32(NV_PGRAPH_RDI_DATA) = value;
}

// The words of a FIFO channel's record in instance memory, in the order the channel registers are saved.
constexpr uint32_t CHANNEL_RECORD_REGISTERS[] = {
    NV_PFIFO_CACHE1_DMA_PUT,   NV_PFIFO_CACHE1_DMA_GET,   NV_PFIFO_CACHE1_REF,       NV_PFIFO_CACHE1_DMA_INSTANCE, NV_PFIFO_CACHE1_DMA_STATE,
    NV_PFIFO_CACHE1_DMA_FETCH, NV_PFIFO_CACHE1_ENGINE,    NV_PFIFO_CACHE1_PULL1,     NV_PFIFO_CACHE1_ACQUIRE_2,    NV_PFIFO_CACHE1_ACQUIRE_1,
    NV_PFIFO_CACHE1_ACQUIRE_0, NV_PFIFO_CACHE1_SEMAPHORE, NV_PFIFO_CACHE1_DMA_SUBROUTINE,
};

constexpr uint32_t CHANNEL_RECORD_BYTES = 64;

volatile uint32_t *ChannelRecord(uint32_t channel)
{
    return &Register32(driver.channelRecordsOffset + channel * CHANNEL_RECORD_BYTES);
}

// --- The 3D graphics context's initial contents (in instance memory, after a 3D object is created)

// count words from offset on set to value.
struct ContextFill {
    uint32_t offset;
    uint32_t count;
    uint32_t value;
};

constexpr uint32_t WordsFromTo(uint32_t first, uint32_t last)
{
    return (last - first) / 4 + 1;
}

// clang-format off
constexpr ContextFill CONTEXT_FILLS[] = {
    {0x33C, 1, 0xFFFF0000},
    {0x340, WordsFromTo(0x340, 0x39C), 0},
    {0x3A0, 2, 0x0FFF0000},
    {0x3A8, WordsFromTo(0x3A8, 0x478), 0},
    {0x47C, 1, 0x00000101},
    {0x480, WordsFromTo(0x480, 0x48C), 0},
    {0x490, 1, 0x00000111},
    {0x494, WordsFromTo(0x494, 0x4A4), 0},
    {0x4A8, 1, 0x44400000},
    {0x4AC, WordsFromTo(0x4AC, 0x4D0), 0},
    {0x4D4, WordsFromTo(0x4D4, 0x4E0), 0x00030303},
    {0x4E4, WordsFromTo(0x4E4, 0x4F0), 0},
    {0x4F4, WordsFromTo(0x4F4, 0x500), 0x00080000},
    {0x504, WordsFromTo(0x504, 0x508), 0},
    {0x50C, WordsFromTo(0x50C, 0x518), 0x01012000},
    {0x51C, WordsFromTo(0x51C, 0x528), 0x000105B8},
    {0x52C, WordsFromTo(0x52C, 0x538), 0x00080008},
    {0x53C, WordsFromTo(0x53C, 0x558), 0},
    {0x55C, WordsFromTo(0x55C, 0x598), 0x07FF0000},
    {0x59C, WordsFromTo(0x59C, 0x5A0), 0},
    {0x5A4, 1, 0x4B7FFFFF},
    {0x5A8, WordsFromTo(0x5A8, 0x5F8), 0},
    {0x5FC, 1, 0x00000001},
    {0x600, 1, 0},
    {0x604, 1, 0x00004000},
    {0x608, WordsFromTo(0x608, 0x60C), 0},
    {0x610, 1, 0x00000001},
    {0x614, 1, 0},
    {0x618, 1, 0x00040000},
    {0x61C, 1, 0x00010000},
    {0x620, WordsFromTo(0x620, 0x1A98), 0},
};
// clang-format on

// The context's sections after the fills: 136 four-word blocks, then the "common" and "pipe" sections.
constexpr uint32_t CONTEXT_BLOCKS_OFFSET = 0x1A9C;
constexpr uint32_t CONTEXT_BLOCK_COUNT = 0x88;
constexpr uint32_t CONTEXT_COMMON_OFFSET = CONTEXT_BLOCKS_OFFSET + CONTEXT_BLOCK_COUNT * 16;  // 0x231C
constexpr uint32_t CONTEXT_PIPE_OFFSET = CONTEXT_COMMON_OFFSET + 0x300 * 4;                    // 0x2F1C
constexpr uint32_t CONTEXT_FOUR_WORDS_OFFSET = CONTEXT_PIPE_OFFSET + (0x68 + 0xD0) * 4;
constexpr uint32_t CONTEXT_TWENTY_WORDS_OFFSET = CONTEXT_FOUR_WORDS_OFFSET + 4 * 4;
// The end of the zeroed sections (0x369C is their last word).
constexpr uint32_t CONTEXT_END_OFFSET = 0x36A0;

// Words of the common section: the vertex pipeline's constant vectors.
constexpr ContextFill COMMON_WORDS[] = {
    {0x380, 1, 0x3F800000}, {0x3C0, 1, 0x40000000}, {0x3C4, 1, 0x3F800000}, {0x3C8, 1, 0x3F000000},
    {0x3D0, 1, 0x40000000}, {0x3D4, 1, 0x3F800000}, {0x3DC, 1, 0xBF800000}, {0x3E4, 1, 0xBF800000},
    {0x394, 1, 0x3F800000},
};

// Writes the 3D class's initial graphics context into the current channel's context.
void InitializeThreeDContext()
{
    uint32_t context = driver.graphicsContexts[driver.fifoChannel];
    InstanceWord(context, 0x000) |= 1;
    for (const ContextFill &fill : CONTEXT_FILLS) {
        for (uint32_t word = 0; word < fill.count; word++)
            InstanceWord(context, fill.offset + word * 4) = fill.value;
    }
    for (uint32_t block = 0; block < CONTEXT_BLOCK_COUNT; block++) {
        uint32_t offset = CONTEXT_BLOCKS_OFFSET + block * 16;
        InstanceWord(context, offset + 0x0) = 0x10700FF9;
        InstanceWord(context, offset + 0x4) = 0x0436086C;
        InstanceWord(context, offset + 0x8) = 0x000C001B;
        InstanceWord(context, offset + 0xC) = 0;
    }
    for (uint32_t offset = CONTEXT_COMMON_OFFSET; offset < CONTEXT_END_OFFSET; offset += 4)
        InstanceWord(context, offset) = 0;
    for (const ContextFill &fill : COMMON_WORDS)
        InstanceWord(context, CONTEXT_COMMON_OFFSET + fill.offset) = fill.value;
    InstanceWord(context, CONTEXT_PIPE_OFFSET + 0x108) = 0x000FE000;
    InstanceWord(context, CONTEXT_PIPE_OFFSET + 0x184) = 0x000003F8;
    InstanceWord(context, CONTEXT_FOUR_WORDS_OFFSET) = 0x002FE000;
    for (uint32_t offset = 0x10; offset <= 0x2C; offset += 4)
        InstanceWord(context, CONTEXT_TWENTY_WORDS_OFFSET + offset) = 0x001C527C;
}

}  // namespace

void LoadGraphicsContext(int context)
{
    if (Register32(NV_PGRAPH_INTR) != NV_PGRAPH_INTR_NOT_PENDING)
        HandleGraphicsInterrupt();
    uint32_t savedFifoAccess = Register32(NV_PGRAPH_FIFO);
    Register32(NV_PGRAPH_FIFO) = NV_PGRAPH_FIFO_ACCESS_DISABLE;
    WaitForEngineIdle();

    // Saves the outgoing context into its instance. With none loaded there is nothing to save: saving would overwrite
    // the incoming context's new instance with the engine's power-on state.
    if (context != driver.loadedContext && driver.loadedContext != NO_CONTEXT) {
        Register32(NV_PGRAPH_CHANNEL_CTX_POINTER) = driver.graphicsContexts[driver.loadedContext] & NV_PGRAPH_CHANNEL_CTX_POINTER_INST;
        Register32(NV_PGRAPH_CHANNEL_CTX_STATUS) = NV_PGRAPH_CHANNEL_CTX_STATUS_UNLOADED;
        WaitForEngineIdle();
        Register32(NV_PGRAPH_CTX_CONTROL) = NV_PGRAPH_CTX_CONTROL_DEVICE_ENABLED;
    }
    driver.loadedContext = context;

    if (context == NO_CONTEXT) {
        Register32(NV_PGRAPH_CTX_CONTROL) = NV_PGRAPH_CTX_CONTROL_DEVICE_ENABLED | NV_PGRAPH_CTX_CONTROL_TIME_NOT_EXPIRED;
        Register32(NV_PGRAPH_FFINTFC_ST2) = NV_PGRAPH_FFINTFC_ST2_CHID_STATUS_VALID;
        Register32(NV_PGRAPH_FIFO) = savedFifoAccess | NV_PGRAPH_FIFO_ACCESS_ENABLE;
        return;
    }
    if (driver.threeDContexts[context] != 0) {
        Register32(NV_PGRAPH_DEBUG_0) = NV_PGRAPH_DEBUG_0_IDX_STATE_RESET | NV_PGRAPH_DEBUG_0_VTX_STATE_RESET | NV_PGRAPH_DEBUG_0_CAS_STATE_RESET;
        [[maybe_unused]] uint32_t settle = Register32(NV_PGRAPH_DEBUG_0);
        Register32(NV_PGRAPH_DEBUG_0) = NV_PGRAPH_DEBUG_0_NO_RESET;
        settle = Register32(NV_PGRAPH_DEBUG_0);
        Register32(NV_PGRAPH_RDI_INDEX) = ((0x3D << 16) & NV_PGRAPH_RDI_INDEX_SELECT) | (0x00 & NV_PGRAPH_RDI_INDEX_ADDRESS);
        for (int word = 0; word < 15; word++)
            Register32(NV_PGRAPH_RDI_DATA) = 0;
    }
    Register32(NV_PGRAPH_DEBUG_1) |= NV_PGRAPH_DEBUG_1_CACHE_INVALIDATE;
    uint32_t channelBits = (static_cast<uint32_t>(context) << 24) & NV_PGRAPH_CTX_USER_CHID;
    Register32(NV_PGRAPH_CTX_USER) = channelBits;
    Register32(NV_PGRAPH_CHANNEL_CTX_POINTER) = driver.graphicsContexts[context] & NV_PGRAPH_CHANNEL_CTX_POINTER_INST;
    Register32(NV_PGRAPH_CHANNEL_CTX_STATUS) = NV_PGRAPH_CHANNEL_CTX_STATUS_LOADED;
    WaitForEngineIdle();
    Register32(NV_PGRAPH_CTX_USER) = (Register32(NV_PGRAPH_CTX_USER) & ~NV_PGRAPH_CTX_USER_CHID) | channelBits;
    Register32(NV_PGRAPH_CTX_CONTROL) = NV_PGRAPH_CTX_CONTROL_TIME_NOT_EXPIRED | NV_PGRAPH_CTX_CONTROL_CHID_VALID | NV_PGRAPH_CTX_CONTROL_DEVICE_ENABLED;
    Register32(NV_PGRAPH_FFINTFC_ST2) &= NV_PGRAPH_FFINTFC_ST2_CHSWITCH_CLEAR & NV_PGRAPH_FFINTFC_ST2_FIFOHOLD_CLEAR;
}

void SetFifoChannel(uint32_t channel)
{
    uint32_t savedCaches = Register32(NV_PFIFO_CACHES);
    uint32_t savedPush = Register32(NV_PFIFO_CACHE1_PUSH0);
    uint32_t savedPull = Register32(NV_PFIFO_CACHE1_PULL0);
    Register32(NV_PFIFO_CACHES) = NV_PFIFO_CACHES_ALL_DISABLE;
    Register32(NV_PFIFO_CACHE1_PUSH0) = NV_PFIFO_CACHE1_PUSH0_ACCESS_DISABLE;
    Register32(NV_PFIFO_CACHE1_PULL0) = NV_PFIFO_CACHE1_PULL0_ACCESS_DISABLE;

    uint32_t oldChannel = Register32(NV_PFIFO_CACHE1_PUSH1) & NV_PFIFO_CACHE1_PUSH1_CHID;
    volatile uint32_t *record = ChannelRecord(oldChannel);
    for (size_t index = 0; index < std::size(CHANNEL_RECORD_REGISTERS); index++)
        record[index] = Register32(CHANNEL_RECORD_REGISTERS[index]);
    if ((Register32(NV_PFIFO_CACHE1_PUSH1) & NV_PFIFO_CACHE1_PUSH1_MODE_DMA) != 0) {
        // Marks the old channel as having DMA work pending when its put and get differ.
        uint32_t pending = Register32(NV_PFIFO_DMA) & ~(1u << oldChannel);
        if (Register32(NV_PFIFO_CACHE1_DMA_PUT) != Register32(NV_PFIFO_CACHE1_DMA_GET))
            pending |= 1u << oldChannel;
        Register32(NV_PFIFO_DMA) = pending;
    }

    bool dmaMode = channel != 1 && (driver.fifoChannelModes & (1u << channel)) != 0;
    Register32(NV_PFIFO_CACHE1_PUSH1) = channel & NV_PFIFO_CACHE1_PUSH1_CHID;
    if (dmaMode)
        Register32(NV_PFIFO_CACHE1_PUSH1) |= NV_PFIFO_CACHE1_PUSH1_MODE_DMA;
    record = ChannelRecord(channel);
    for (size_t index = 0; index < std::size(CHANNEL_RECORD_REGISTERS); index++)
        Register32(CHANNEL_RECORD_REGISTERS[index]) = record[index];
    if (dmaMode)
        Register32(NV_PFIFO_CACHE1_DMA_PUSH) = NV_PFIFO_CACHE1_DMA_PUSH_ACCESS_ENABLE;
    Register32(NV_PFIFO_TIMESLICE) = NV_PFIFO_TIMESLICE_TIMER_EXPIRED;

    Register32(NV_PFIFO_CACHE1_PULL0) = savedPull;
    Register32(NV_PFIFO_CACHE1_PUSH0) = savedPush;
    Register32(NV_PFIFO_CACHES) = savedCaches;
}

uint32_t StopFifoForTiles()
{
    constexpr uint32_t DRAIN_TIMEOUT_TICKS = 2000;
    uint32_t started = KeTickCount;
    while ((Register8(NV_PFIFO_CACHE1_STATUS) & NV_PFIFO_CACHE1_STATUS_LOW_MARK_EMPTY) == 0
           || (Register8(NV_PFIFO_RUNOUT_STATUS) & NV_PFIFO_RUNOUT_STATUS_LOW_MARK_EMPTY) == 0
           || (Register8(NV_PFIFO_CACHE1_DMA_PUSH) & NV_PFIFO_CACHE1_DMA_PUSH_STATE_BUSY) != 0) {
        if (KeTickCount - started > DRAIN_TIMEOUT_TICKS) {
            debug::output::Print("GPU: the FIFO did not drain in %u ms for a tile change\n", static_cast<unsigned>(DRAIN_TIMEOUT_TICKS));
            break;
        }
        HandleFifoInterrupt();
        if (Register32(NV_PGRAPH_INTR) != NV_PGRAPH_INTR_NOT_PENDING)
            HandleGraphicsInterrupt();
        if ((Register32(NV_PMC_INTR_0) & NV_PMC_INTR_0_PCRTC_PENDING) != 0)
            HandleVerticalBlank();
    }
    uint32_t savedDmaPush = Register32(NV_PFIFO_CACHE1_DMA_PUSH);
    Register32(NV_PFIFO_CACHE1_DMA_PUSH) = NV_PFIFO_CACHE1_DMA_PUSH_ACCESS_DISABLE;
    started = KeTickCount;
    while ((Register8(NV_PFIFO_CACHE1_DMA_PUSH) & NV_PFIFO_CACHE1_DMA_PUSH_STATE_BUSY) != 0 && KeTickCount - started <= DRAIN_TIMEOUT_TICKS) {
        // Waits for the DMA pusher to stop.
    }
    return savedDmaPush;
}

// --- Tiles

void CopyTilesToGraphics()
{
    // Each tile's address, limit and pitch (16 bytes apart in PFB and PGRAPH).
    for (uint32_t tile = 0; tile < 8; tile++) {
        uint32_t address = Register32(NV_PFB_TILE + tile * 16);
        uint32_t limit = Register32(NV_PFB_TLIMIT + tile * 16);
        uint32_t pitch = Register32(NV_PFB_TSIZE + tile * 16);
        Register32(NV_PGRAPH_TILE_XBOX + tile * 16 + 0) = address;
        WriteTileRdi(0x10 + tile * 4, address);
        Register32(NV_PGRAPH_TILE_XBOX + tile * 16 + 4) = limit;
        WriteTileRdi(0x30 + tile * 4, limit);
        Register32(NV_PGRAPH_TILE_XBOX + tile * 16 + 8) = pitch;
        WriteTileRdi(0x50 + tile * 4, pitch);
    }
    // Each tile's depth compression (4 bytes apart; the RDI has room for 32).
    for (uint32_t tile = 0; tile < 32; tile++) {
        uint32_t compression = Register32(NV_PFB_ZCOMP + tile * 4);
        Register32(NV_PGRAPH_ZCOMP_XBOX + tile * 4) = compression;
        WriteTileRdi(0x90 + tile * 4, compression);
    }
    uint32_t zOffset = Register32(NV_PFB_ZCOMP_OFFSET);
    Register32(NV_PGRAPH_ZCOMP_OFFSET_XBOX) = zOffset;
    WriteTileRdi(0x0C, zOffset);
    uint32_t config0 = Register32(NV_PFB_CFG0);
    Register32(NV_PGRAPH_CFG0_XBOX) = config0;
    WriteTileRdi(0x00, config0);
    uint32_t config1 = Register32(NV_PFB_CFG1);
    Register32(NV_PGRAPH_CFG1_XBOX) = config1;
    WriteTileRdi(0x04, config1);
}

// A tile's registers are written until their PFB and PGRAPH copies read back the same; this many tries at most.
constexpr int TILE_WRITE_TRIES = 100;

// flags: bit 0 a depth buffer's tile, bit 31 depth compression on (tags from zStartTag, a multiple of 256), bit 26 for
// 32-bit depth. The limit and pitch go in before the address; each group of registers after the 3D engine is idle,
// repeated until the copies agree (the order and checks of the hardware's own driver). The address's bit 0 makes the
// tile valid and bit 1 makes it a depth tile: a colour buffer's tile is 1, a depth buffer's 3.
bool AssignTile(int index, uint32_t address, uint32_t bytes, uint32_t pitch, uint32_t zStartTag, uint32_t zOffset, uint32_t flags)
{
    uint32_t savedDmaPush = StopFifoForTiles();
    uint32_t tile = static_cast<uint32_t>(index);
    uint32_t start = address | 1 | ((flags & TILE_DEPTH) << 1);
    uint32_t last = address + bytes - 1;
    volatile uint32_t *framebufferTile = &Register32(NV_PFB_TILE + tile * 16);
    volatile uint32_t *graphicsTile = &Register32(NV_PGRAPH_TILE_XBOX + tile * 16);
    bool agreed = false;
    for (int attempt = 0; attempt < TILE_WRITE_TRIES && !agreed; attempt++) {
        WaitForEngineIdle();
        framebufferTile[1] = last;
        framebufferTile[2] = pitch;
        graphicsTile[1] = last;
        graphicsTile[2] = pitch;
        graphicsTile[0] = start;
        framebufferTile[0] = start;
        WriteTileRdi(0x10 + tile * 4, start);
        WriteTileRdi(0x30 + tile * 4, last);
        WriteTileRdi(0x50 + tile * 4, pitch);
        agreed = framebufferTile[0] == graphicsTile[0] && framebufferTile[2] == graphicsTile[2]
                 && (framebufferTile[1] & 0xFFFFC000) == (graphicsTile[1] & 0xFFFFC000);
    }

    if (agreed && (flags & 0x80000000) != 0) {
        uint32_t compression = (zStartTag >> 2) | 0x80000000 | (flags & 0x04000000);
        volatile uint32_t &framebufferCompression = Register32(NV_PFB_ZCOMP + tile * 4);
        volatile uint32_t &graphicsCompression = Register32(NV_PGRAPH_ZCOMP_XBOX + tile * 4);
        agreed = false;
        for (int attempt = 0; attempt < TILE_WRITE_TRIES && !agreed; attempt++) {
            WaitForEngineIdle();
            framebufferCompression = compression;
            graphicsCompression = compression;
            WriteTileRdi(0x90 + tile * 4, compression);
            agreed = framebufferCompression == graphicsCompression;
        }
        if (agreed && zOffset != 0) {
            uint32_t encodedOffset = zOffset | tile | 0x80000000;
            agreed = false;
            for (int attempt = 0; attempt < TILE_WRITE_TRIES && !agreed; attempt++) {
                WaitForEngineIdle();
                Register32(NV_PFB_ZCOMP_OFFSET) = encodedOffset;
                Register32(NV_PGRAPH_ZCOMP_OFFSET_XBOX) = encodedOffset;
                agreed = Register32(NV_PFB_ZCOMP_OFFSET) == Register32(NV_PGRAPH_ZCOMP_OFFSET_XBOX);
            }
        }
    }
    Register32(NV_PFIFO_CACHE1_DMA_PUSH) = savedDmaPush;
    if (!agreed)
        debug::output::Print("GPU: tile %u's registers did not take their values\n", static_cast<unsigned>(tile));
    return agreed;
}

void ReleaseTile(int index, bool clearZOffset)
{
    uint32_t savedDmaPush = StopFifoForTiles();
    uint32_t tile = static_cast<uint32_t>(index);
    volatile uint32_t &framebufferTile = Register32(NV_PFB_TILE + tile * 16);
    volatile uint32_t &graphicsTile = Register32(NV_PGRAPH_TILE_XBOX + tile * 16);
    bool agreed = false;
    for (int attempt = 0; attempt < TILE_WRITE_TRIES && !agreed; attempt++) {
        WaitForEngineIdle();
        framebufferTile = 0;
        graphicsTile = 0;
        WriteTileRdi(0x10 + tile * 4, 0);
        agreed = framebufferTile == graphicsTile;
    }
    Register32(NV_PFB_ZCOMP + tile * 4) = 0;
    Register32(NV_PGRAPH_ZCOMP_XBOX + tile * 4) = 0;
    WriteTileRdi(0x90 + tile * 4, 0);
    if (clearZOffset) {
        Register32(NV_PFB_ZCOMP_OFFSET) = 0;
        Register32(NV_PGRAPH_ZCOMP_OFFSET_XBOX) = 0;
    }
    Register32(NV_PFIFO_CACHE1_DMA_PUSH) = savedDmaPush;
}

// The tiles outlive a quick reboot: a title that left without its exit steps hands them over valid. The GPU reads and
// writes every address inside a valid tile in the tile's layout, whatever the memory holds now, so a push buffer
// allocated inside the leaving title's colour tile was read as other words of that tile: the pusher stopped at its
// first block with a protection error, or ran on with methods in another order and no object bound (debug kit,
// 2026-12-24).
void ReleaseInheritedTiles()
{
    for (uint32_t tile = 0; tile < static_cast<uint32_t>(TILE_COUNT); tile++) {
        volatile uint32_t &address = Register32(NV_PFB_TILE + tile * 16);
        for (int attempt = 0; attempt < TILE_WRITE_TRIES && address != 0; attempt++)
            address = 0;
        Register32(NV_PFB_ZCOMP + tile * 4) = 0;
    }
    Register32(NV_PFB_ZCOMP_OFFSET) = 0;
}

// --- Objects

DmaObject CreateDmaObject(uint32_t handle, uint32_t objectClass, uint32_t base, uint32_t limit)
{
    // Contiguous memory (0x8xxxxxxx) is system memory at its physical address; anything else is framebuffer memory.
    bool systemMemory = (base & 0xF0000000) == 0x80000000;
    uint32_t address = systemMemory ? (base & PHYSICAL_ADDRESS_MASK) : base;
    uint32_t flags = objectClass | 0x00003000 | 0x00008000;
    if (systemMemory)
        flags |= 0x00020000;
    uint32_t instance = driver.freeInstance++;
    InstanceWord(instance, 0x08) = address | 3;
    InstanceWord(instance, 0x0C) = address | 3;
    InstanceWord(instance, 0x00) = flags;
    InstanceWord(instance, 0x04) = limit;
    return DmaObject{handle, instance, objectClass, 0};
}

// The hash table entry is a function of the handle; its second word marks it valid and names the channel, whether the
// object is a graphics object, and its instance.
void BindObject(const DmaObject &object)
{
    uint32_t entry = (((object.handle >> 11) ^ object.handle) >> 11) ^ object.handle;
    volatile uint32_t *slot = &Register32(driver.hashTableOffset + entry * 8);
    slot[0] = object.handle;
    slot[1] = 0x80000000 | (driver.fifoChannel << 24) | (object.isGraphics << 16) | (object.instance & 0xFFFF);
}

// A graphics object's instance is 16 bytes, except the 3D class's, which is 816 and starts the channel's 3D context.
DmaObject CreateGraphicsObject(uint32_t handle, uint32_t objectClass)
{
    uint32_t flags = objectClass & 0xFF;
    uint32_t threeDFlags = 0;
    uint32_t bytes = 16;
    if (objectClass == 0x97) {
        bytes = 0x330;
        threeDFlags = 0x00000A00;
    } else if (objectClass == 0x39) {
        flags |= 0x01000000;
    }
    uint32_t instance = driver.freeInstance;
    driver.freeInstance += bytes >> 4;
    if (threeDFlags != 0) {
        driver.threeDContexts[driver.fifoChannel] = instance;
        InitializeThreeDContext();
    }
    InstanceWord(instance, 0x00) = flags;
    InstanceWord(instance, 0x04) = threeDFlags;
    InstanceWord(instance, 0x08) = 0;
    InstanceWord(instance, 0x0C) = 0;
    return DmaObject{handle, instance, objectClass, 1};
}

}  // namespace xodk::graphics::gpu
