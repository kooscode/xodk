// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Render targets' buffers in the GPU's five spare tiles (<xodk/graphics/gpu.hpp>: AllocateDepthBuffer,
// AllocateColorBuffer). A tile lays its memory out so the GPU reads and writes a surface in blocks of its own, and the 3D
// engine's early depth rejection (Z-cull) works on a depth buffer only while the buffer lies in a depth tile: on a 1.6
// sixteen full-screen layers drawn front to back took 6.3 ms in the tiled window depth buffer and 71 ms in an untiled
// one, the same as back to front (tests/gl_depth_culling, 2026-12-06). A depth tile with compression tags also stores
// its depth compressed; the tags left after the window's depth buffer (DriverState::depthTagsEnd) are shared out in
// non-overlapping ranges. A 24-bit depth buffer without tags left still gets a tile (it is culled uncompressed); a
// 16-bit one only with tags, as nothing culls 16-bit depth (the OpenGL engine turns depth culling off for it: it rejects
// pixels of equal depth). A colour buffer gets a colour tile (no tags) unless SetColorTilesEnabled turned them off. The
// tiles go first come, first served.
//
// Changing a tile while the GPU draws is not safe, so both giving out and taking back a tile wait for the GPU to go idle
// first: render targets are made and freed between scenes, not every frame.

#include "graphics/gpu/driver.h"

#include <array>
#include <xodk/debug/output.hpp>
#include <mutex>

namespace xodk::graphics::gpu {

namespace {

// How long freeing a tiled depth buffer waits for its fence.
constexpr uint32_t FENCE_TIMEOUT_MILLISECONDS = 2000;

// A spare tile's depth buffer (its address, 0 when the tile is free) and its compression tags (count 0: none).
struct TiledBuffer {
    uintptr_t address = 0;
    uint32_t firstTag = 0;
    uint32_t tagCount = 0;
};

// The spare tiles, and the lock over them.
std::array<TiledBuffer, TILE_COUNT - FIRST_SPARE_TILE> tiledBuffers{};
std::mutex tilesLock;
// Whether colour buffers are tiled (SetColorTilesEnabled).
bool colorTilesEnabled = true;

// The tile holding the buffer at address, or -1.
int TileOf(uintptr_t address)
{
    for (size_t slot = 0; slot < tiledBuffers.size(); slot++) {
        if (tiledBuffers[slot].address == address)
            return static_cast<int>(slot) + FIRST_SPARE_TILE;
    }
    return -1;
}

// The first tag of a free range of count tags after the window's, or COMPRESSION_TAGS when there is none.
uint32_t FindTags(uint32_t count)
{
    uint32_t candidate = driver.depthTagsEnd;
    bool moved = true;
    while (moved) {
        moved = false;
        for (const TiledBuffer &buffer : tiledBuffers) {
            bool overlaps = buffer.tagCount != 0 && candidate < buffer.firstTag + buffer.tagCount && buffer.firstTag < candidate + count;
            if (overlaps) {
                candidate = buffer.firstTag + buffer.tagCount;
                moved = true;
            }
        }
    }
    return candidate + count <= COMPRESSION_TAGS ? candidate : COMPRESSION_TAGS;
}

// Memory of bytes in a free spare tile of pitch; null when no tile is free or the tile would not take its values. A
// depth buffer's (depthFlags: TILE_DEPTH, with TILE_DEPTH_32_BITS for 32-bit depth) gets compression tags when enough
// are left, and none at all without them when tagsRequired; a colour buffer's (depthFlags 0) none.
void *AllocateInSpareTile(uint32_t bytes, uint32_t pitch, uint32_t depthFlags, bool tagsRequired)
{
    // Memory a tile would not take, freed once the lock is let go (freeing looks for a tile under it).
    void *refused = nullptr;
    {
        std::lock_guard guard(tilesLock);
        int tile = TileOf(0);
        uint32_t tagCount = CompressionTagsFor(bytes);
        uint32_t firstTag = depthFlags != 0 ? FindTags(tagCount) : COMPRESSION_TAGS;
        bool compressed = firstTag < COMPRESSION_TAGS;
        if ((depthFlags == 0 && !colorTilesEnabled) || tile < 0 || (tagsRequired && !compressed))
            return nullptr;
        void *memory = AllocateMemory(bytes, TILE_ALIGNMENT);
        if (memory == nullptr)
            return nullptr;
        uint32_t flags = compressed ? depthFlags | TILE_COMPRESSED : depthFlags & TILE_DEPTH;
        WaitForIdle();
        if (AssignTile(tile, PhysicalAddressOf(memory), bytes, pitch, compressed ? firstTag : 0, 0, flags)) {
            tiledBuffers[static_cast<size_t>(tile - FIRST_SPARE_TILE)] = TiledBuffer{reinterpret_cast<uintptr_t>(memory), firstTag, compressed ? tagCount : 0};
            return memory;
        }
        ReleaseTile(tile, false);
        refused = memory;
    }
    FreeMemory(refused);
    return nullptr;
}

// Untiled memory for height lines of lineBytes, at a pitch of lineBytes rounded up to 64.
SurfaceMemory AllocateUntiled(uint32_t lineBytes, uint32_t height)
{
    uint32_t pitch = (lineBytes + 0x3F) & ~0x3Fu;
    void *memory = AllocateMemory(size_t{pitch} * height, 128);
    if (memory == nullptr)
        return SurfaceMemory{};
    return SurfaceMemory{memory, pitch, false};
}

}  // namespace

SurfaceMemory AllocateDepthBuffer(uint32_t depthFormat, uint32_t width, uint32_t height)
{
    bool depth16 = depthFormat == NV097_SET_SURFACE_FORMAT_ZETA_Z16;
    uint32_t lineBytes = width * (depth16 ? 2 : 4);
    SurfaceLayout layout = LayoutFor(lineBytes);
    if (layout.tiled && height > 0) {
        uint32_t depthFlags = TILE_DEPTH | (depth16 ? 0 : TILE_DEPTH_32_BITS);
        void *memory = AllocateInSpareTile(TileAligned(layout.pitch * height), layout.pitch, depthFlags, depth16);
        if (memory != nullptr)
            return SurfaceMemory{memory, layout.pitch, true};
    }
    return AllocateUntiled(lineBytes, height);
}

SurfaceMemory AllocateColorBuffer(uint32_t colorFormat, uint32_t width, uint32_t height)
{
    uint32_t lineBytes = width * ColorBytesPerPixel(colorFormat);
    SurfaceLayout layout = LayoutFor(lineBytes);
    if (layout.tiled && height > 0) {
        void *memory = AllocateInSpareTile(TileAligned(layout.pitch * height), layout.pitch, 0, false);
        if (memory != nullptr)
            return SurfaceMemory{memory, layout.pitch, true};
    }
    return AllocateUntiled(lineBytes, height);
}

BufferTile DescribeBufferTile(const void *memory)
{
    BufferTile result;
    if (memory == nullptr)
        return result;
    uint32_t physical = PhysicalAddressOf(memory);
    for (uint32_t tile = 0; tile < TILE_COUNT; tile++) {
        uint32_t start = Register32(NV_PFB_TILE + tile * 16);
        uint32_t limit = Register32(NV_PFB_TLIMIT + tile * 16);
        constexpr uint32_t TILE_VALID = 1;
        constexpr uint32_t TILE_ADDRESS_MASK = ~(TILE_ALIGNMENT - 1);
        if ((start & TILE_VALID) == 0 || physical < (start & TILE_ADDRESS_MASK) || physical > limit)
            continue;
        result.tiled = true;
        result.index = static_cast<uint8_t>(tile);
        result.depth = (start & 2) != 0;
        uint32_t compression = Register32(NV_PFB_ZCOMP + tile * 4);
        if ((compression & 0x80000000u) != 0) {
            result.compressed = true;
            result.firstTag = (compression & 0x03FFFFFCu) << 2;
        }
        break;
    }
    return result;
}

void *LinearViewOf(const void *memory)
{
    constexpr uint32_t FRAME_BUFFER_WINDOW = 0xF0000000;
    constexpr uint32_t TILE_VALID = 1;
    constexpr uint32_t TILE_ADDRESS_MASK = ~(TILE_ALIGNMENT - 1);
    if (memory == nullptr)
        return nullptr;
    uint32_t physical = PhysicalAddressOf(memory);
    for (uint32_t tile = 0; tile < TILE_COUNT; tile++) {
        uint32_t start = Register32(NV_PFB_TILE + tile * 16);
        uint32_t limit = Register32(NV_PFB_TLIMIT + tile * 16);
        if ((start & TILE_VALID) != 0 && physical >= (start & TILE_ADDRESS_MASK) && physical <= limit)
            return reinterpret_cast<void *>(static_cast<uintptr_t>(FRAME_BUFFER_WINDOW | physical));
    }
    return const_cast<void *>(memory);
}

void SetColorTilesEnabled(bool enabled)
{
    std::lock_guard guard(tilesLock);
    colorTilesEnabled = enabled;
}

bool ColorTilesEnabled()
{
    std::lock_guard guard(tilesLock);
    return colorTilesEnabled;
}

bool ReleaseSpareTile(const void *memory, uint32_t fence)
{
    std::lock_guard guard(tilesLock);
    int tile = TileOf(reinterpret_cast<uintptr_t>(memory));
    if (tile < 0)
        return false;
    if (fence != 0 && !WaitForFence(fence, FENCE_TIMEOUT_MILLISECONDS))
        debug::output::Print("GPU: a tiled buffer's fence did not pass; its tile is released anyway\n");
    WaitForIdle();
    ReleaseTile(tile, false);
    tiledBuffers[static_cast<size_t>(tile - FIRST_SPARE_TILE)] = TiledBuffer{};
    return true;
}

void ForgetSpareTiles()
{
    std::lock_guard guard(tilesLock);
    tiledBuffers.fill(TiledBuffer{});
}

}  // namespace xodk::graphics::gpu
