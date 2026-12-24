// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2025 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// SDL's 2D renderer on the NV2A (<xodk/graphics/gpu.hpp>): textures in GPU memory (swizzled when static and a power of
// two, or paletted; linear otherwise), render targets through gpu::SetRenderTarget, and SDL's command queue turned into
// push buffer blocks of fixed-function draws from a vertex arena the GPU reads directly. Memory the GPU may still read is
// guarded by fences: the arena grows in blocks that are reused once their fence has passed, and a texture written by the
// CPU waits for (or, when streamed whole, replaces) the memory of the batches still drawing with it. It takes the place
// of SDL's GPU renderer (GPU_RenderDriver), so SDL's source stays unchanged. The GPU handles it publishes for titles
// that mix SDL with xodk::graphics are listed in src/engines/sdl3/README.md.

extern "C" {
#include "SDL_internal.h"
#include <../src/render/SDL_sysrender.h>
}

#include <algorithm>
#include <array>
#include <cassert>
#include <cglm/cglm.h>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <xodk/graphics/gpu.hpp>
#include <xodk/graphics/swizzle.hpp>
#include <xodk/graphics/video.hpp>
#include <xodk/profile/profile.hpp>
#include <vector>

#include "video/sdl_video.h"

#ifdef SDL_VIDEO_RENDER_NV2A

// Shows the frame rate in the top left corner (a build option for measuring).
#ifndef XODK_SDL_RENDER_SHOW_FPS
#define XODK_SDL_RENDER_SHOW_FPS 0
#endif

namespace xodk::graphics::sdl {

namespace {

// The vertex arena grows in blocks of this size (a draw larger than a block gets a block of its own), and keeps at most
// this many spare blocks for reuse; more are given back to the GPU heap.
constexpr size_t VERTEX_BLOCK_BYTES = 128 * 1024;
constexpr size_t MAXIMUM_SPARE_VERTEX_BLOCKS = 8;
// Vertices are never written into a page of memory that draws the GPU was started on read (AllocateVertices).
constexpr size_t VERTEX_PAGE_BYTES = 4096;
static_assert(VERTEX_BLOCK_BYTES % VERTEX_PAGE_BYTES == 0);

// A block of methods is ended (and the GPU started on it) past this many words, so the GPU starts drawing early.
constexpr ptrdiff_t BLOCK_KICK_WORDS = 80;

// The most vertical blanks RenderPresent waits for a free back buffer, and for the new one to be on screen. On hardware
// a flip comes within a frame or two; xemu can stall one for good, and an unbounded wait would hang the title.
constexpr int MAXIMUM_FLIP_WAIT = 3;

// The longest swap interval SetVSync takes (vertical blanks between frames).
constexpr int MAXIMUM_SWAP_INTERVAL = 8;

// How long the CPU waits for the GPU to finish with memory before it writes it anyway.
constexpr uint32_t FENCE_WAIT_MILLISECONDS = 2000;

// The NV2A samples pixels at integer coordinates, SDL at their centres: points and lines move half a pixel.
constexpr float PIXEL_CENTRE = 0.5f;

// The vertex cache invalidation methods.
constexpr uint32_t INVALIDATE_VERTEX_CACHE_FILE = 0x00001710;
constexpr uint32_t INVALIDATE_VERTEX_FILE = 0x00001714;

// The most vertices one draw takes: its indices stay below gpu::VERTEX_INDEX_LIMIT, and a multiple of
// 3 and 4 keeps whole triangles and quads in each part of a longer one.
constexpr int DRAW_PART_VERTICES = 65532;

// The texture formats SDL may create, and the largest texture.
constexpr SDL_PixelFormat SUPPORTED_FORMATS[] = {
    SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_XRGB8888, SDL_PIXELFORMAT_RGBA8888, SDL_PIXELFORMAT_ABGR8888, SDL_PIXELFORMAT_BGRA8888,
    SDL_PIXELFORMAT_RGB565,   SDL_PIXELFORMAT_ARGB4444, SDL_PIXELFORMAT_ARGB1555, SDL_PIXELFORMAT_XRGB1555, SDL_PIXELFORMAT_INDEX8,
    SDL_PIXELFORMAT_YUY2,     SDL_PIXELFORMAT_UYVY};
constexpr int MAXIMUM_TEXTURE_SIZE = 4096;

// A palette: 256 A8R8G8B8 colours in GPU memory.
constexpr int PALETTE_ENTRIES = 256;
constexpr size_t PALETTE_BYTES = PALETTE_ENTRIES * sizeof(uint32_t);

// The names of the GPU handles the renderer publishes (src/engines/sdl3/README.md).
constexpr const char *RENDERER_STATE_OWNER_PROPERTY = "XODK.renderer.gpu_state_owner";
constexpr const char *RENDERER_SURFACE_FORMAT_PROPERTY = "XODK.renderer.gpu_surface_format";
constexpr const char *TEXTURE_MEMORY_PROPERTY = "XODK.texture.gpu_memory";
constexpr const char *TEXTURE_ADDRESS_PROPERTY = "XODK.texture.gpu_address";
constexpr const char *TEXTURE_FORMAT_PROPERTY = "XODK.texture.gpu_format";
constexpr const char *TEXTURE_PITCH_PROPERTY = "XODK.texture.gpu_pitch";
constexpr const char *TEXTURE_SWIZZLED_PROPERTY = "XODK.texture.gpu_swizzled";
constexpr const char *TEXTURE_SURFACE_FORMAT_PROPERTY = "XODK.texture.gpu_surface_format";
constexpr const char *TEXTURE_PALETTE_ADDRESS_PROPERTY = "XODK.texture.gpu_palette_address";

// The renderer as a client of the 3D engine's state: another client may change the state between two command queues.
constexpr gpu::StateOwner STATE_OWNER{"SDL NV2A renderer"};

// The hints that choose the GPU's framebuffers when the renderer starts it (src/engines/sdl3/README.md): the number of
// colour buffers ("1" to "3") and whether there is a depth-stencil buffer ("0" or "1"). The renderer draws no depth.
constexpr const char *FRAMEBUFFERS_HINT = "XODK_FRAMEBUFFERS";
constexpr const char *DEPTH_BUFFER_HINT = "XODK_DEPTH_BUFFER";

// Without the hints: three colour buffers and no depth-stencil buffer (the renderer draws no depth: one would cost
// 1.2 MiB at 640 x 480 and 3.5 MiB at 720p for nothing); at 1080i, where three take 23.7 MiB, two (15.8 MiB).
constexpr int DEFAULT_FRAMEBUFFERS = 3;
constexpr int HIGH_DEFINITION_INTERLACED_FRAMEBUFFERS = 2;
constexpr int HIGH_DEFINITION_INTERLACED_HEIGHT = 1080;

// Memory the GPU reads, and the fence after the last batch that used it (0: none).
struct GpuBlock {
    uint8_t *memory = nullptr;
    uint32_t physicalAddress = 0;
    size_t bytes = 0;
    uint32_t fence = 0;
};

struct Palette {
    GpuBlock colors;
    // The batch that last drew with it (its fence is set when that batch ends).
    uint32_t lastBatch = 0;
};

struct Texture {
    // SDL's size, and the size of the texels in memory (padded for swizzling or row alignment).
    int width = 0;
    int height = 0;
    int dataWidth = 0;
    int dataHeight = 0;
    int bytesPerPixel = 0;
    int pitch = 0;
    bool swizzled = false;
    bool paletted = false;
    bool streaming = false;
    // YUV in a colour space the GPU does not convert: the CPU converts it into X8R8G8B8 texels.
    bool convertedYUV = false;
    // YUY2 or UYVY texels the GPU converts while it samples them (CONTROL0's YCbCr conversion on).
    bool sampledAsYCbCr = false;
    // Linear textures take texel coordinates; swizzled ones normalised coordinates (scaled when padded).
    float uScale = 1.0f;
    float vScale = 1.0f;
    gpu::TextureFormat format = gpu::TextureFormat::A8R8G8B8;
    // Render targets: the surface format they are drawn with, and whether their SDL format keeps alpha (an XRGB8888
    // target is drawn as A8R8G8B8 too, but its alpha is never read).
    std::optional<uint32_t> surfaceFormat;
    bool keepsAlpha = false;
    // The sampling state last sent for this texture (cleared when it is bound again).
    std::optional<gpu::TextureFilter> filter;
    std::optional<gpu::TextureAddress> addressU;
    std::optional<gpu::TextureAddress> addressV;
    GpuBlock texels;
    uint32_t lastBatch = 0;
    // A locked rectangle of a swizzled or converted texture, in SDL's format: written into the texels at unlock.
    uint8_t *staging = nullptr;
    int stagingPitch = 0;
    SDL_Rect lockedRectangle{};
};

// The channels a draw writes: all of them, or, for a blend mode whose alpha factors differ from its colour factors on a
// target that keeps alpha, the colour channels and then alpha in a second pass (the NV2A has one factor pair and one
// equation for all four channels).
enum class BlendPass : uint8_t {
    ALL_CHANNELS,
    COLOR_CHANNELS,
    ALPHA_CHANNEL,
};

// The blend state as sent to the engine.
struct BlendState {
    bool enabled = false;
    gpu::BlendFactor source = gpu::BlendFactor::ONE;
    gpu::BlendFactor destination = gpu::BlendFactor::ZERO;
    gpu::BlendEquation equation = gpu::BlendEquation::ADD;
    uint32_t colorMask = 0;

    bool operator==(const BlendState &) const = default;
};

// The vertex arena's records: points, coloured vertices, and coloured textured vertices.
struct PointVertex {
    float position[2];
};

struct ColorVertex {
    float position[2];
    uint32_t color;
};

struct TexturedVertex {
    float position[2];
    uint32_t color;
    float textureCoordinates[2];
};

enum class VertexLayout : uint8_t {
    UNKNOWN,
    POINT,
    COLOR,
    TEXTURED,
    // Textured, with the texture coordinates on stages 0 and 1 (pixel art).
    TEXTURED_TWO_STAGES,
};

// How a draw is shaded: the diffuse colour alone, times texture 0, or times texture 1 sampled through stage 0's pixel-art
// correction.
enum class Shading : uint8_t {
    COLOR,
    TEXTURED,
    PIXEL_ART,
};

// Pixel art (SDL_SCALEMODE_PIXELART, as SDL's shaders do it): a magnified texture is sampled linearly at texel centres,
// except within one screen pixel of a texel edge, where it blends to the next texel; edges stay sharp and do not shimmer.
// The NV2A has no fragment arithmetic before a texture read, so stage 0 reads a correction table (a periodic function of
// the texel coordinate's fraction, one period per texel) and stage 1 samples the texture at its coordinate plus the
// correction (texture shader BUMPENVMAP). The table depends on the screen pixel's size in texels (per axis), so the
// renderer keeps a few tables for the sizes drawn last.
constexpr int PIXEL_ART_TABLE_SIZE = 64;
constexpr size_t PIXEL_ART_TABLES = 8;
// The correction lies within half a texel either way: stored plus half a texel, as 0 to 127 (the GPU reads it as a
// signed byte; positive values filter without a sign wrap), turned into stage 1's units by the bump matrix, and the half
// texel taken off again by stage 1's texture matrix.
constexpr float PIXEL_ART_CORRECTION_BIAS = 0.5f;
// The screen pixel's size in texels is rounded to steps of an eighth of a power of two.
constexpr float PIXEL_ART_STEPS_PER_OCTAVE = 8.0f;

struct PixelArtTable {
    GpuBlock texels;
    uint32_t lastBatch = 0;
    // The rounded pixel sizes it was made for (log2 times PIXEL_ART_STEPS_PER_OCTAVE), and when it was last used.
    int keyX = 0;
    int keyY = 0;
    uint32_t lastUse = 0;
};

struct RenderData {
    // How draws are shaded, the colour output's shift, and whether YUY2 and UYVY textures are converted to RGB as they
    // are sampled (unknown until set).
    std::optional<Shading> shading;
    std::optional<uint32_t> colorShift;
    std::optional<bool> convertingYCbCr;
    VertexLayout vertexLayout = VertexLayout::UNKNOWN;
    uint32_t vertexBase = 0;
    // The textures bound to stages 0 and 1, the palette, and the pixel-art table on stage 0.
    std::array<const Texture *, 2> activeTextures{};
    const Palette *activePalette = nullptr;
    const PixelArtTable *activePixelArtTable = nullptr;
    std::array<PixelArtTable, PIXEL_ART_TABLES> pixelArtTables{};
    uint32_t pixelArtUses = 0;
    Texture *activeRenderTarget = nullptr;
    uint32_t surfaceFormat = 0;
    SDL_Rect viewport{};
    SDL_Rect clipRectangle{};
    bool viewportDirty = false;
    bool clipRectangleEnabled = false;
    bool scissorEmpty = false;
    // The blend state last sent (unknown until set).
    std::optional<BlendState> blendState;

    // The vertex arena: the block being filled, full blocks waiting for the fence of the batch that draws their last
    // vertices, and fenced blocks to reuse once the fence has passed.
    GpuBlock vertexBlock;
    size_t vertexBlockUsed = 0;
    // A batch that read the arena's last page was sent to the GPU, and its fence: the next vertices go to the page
    // after it unless the fence has passed.
    bool arenaPageSent = false;
    uint32_t arenaFence = 0;
    std::vector<GpuBlock> retiredVertexBlocks;
    std::vector<GpuBlock> spareVertexBlocks;

    // Batches (one per RunCommandQueue): the one being run, and the fences of what it uses, set when it ends.
    uint32_t batch = 0;
    std::vector<uint32_t *> batchFences;

    // Vertical blanks between frames (0: none waited for), whether SDL's reported setting must be corrected (adaptive
    // runs as 1), and the vertical blank count when the last frame went on screen.
    int swapInterval = 0;
    bool correctReportedVSync = false;
    uint32_t lastShownBlank = 0;

    // The video driver's frame overlays (the on-screen keyboard, a toast) as linear textures, and the generations they
    // hold.
    std::array<Texture, FRAME_OVERLAY_LAYERS> overlays;
    std::array<std::optional<uint32_t>, FRAME_OVERLAY_LAYERS> overlayGenerations;
};

// The block being written; RunCommandQueue and the state setters share it.
gpu::PushBuffer push(nullptr);

RenderData *RenderDataOf(SDL_Renderer *renderer)
{
    return static_cast<RenderData *>(renderer->internal);
}

Texture *TextureOf(SDL_Texture *texture)
{
    return static_cast<Texture *>(texture->internal);
}

// --- GPU memory and fences

// bytes of GPU memory aligned to alignment, or an empty block when there is none.
GpuBlock AllocateBlock(size_t bytes, size_t alignment)
{
    GpuBlock block;
    block.memory = static_cast<uint8_t *>(gpu::AllocateMemory(bytes, alignment));
    if (block.memory == nullptr)
        return block;
    block.physicalAddress = gpu::PhysicalAddressOf(block.memory);
    block.bytes = bytes;
    return block;
}

// Gives block back to the GPU heap once the GPU is done with it.
void FreeBlock(GpuBlock *block)
{
    if (block->memory == nullptr)
        return;
    if (block->fence != 0)
        gpu::FreeMemoryAfter(block->memory, block->fence);
    else
        gpu::FreeMemory(block->memory);
    *block = GpuBlock{};
}

// Waits until the GPU has finished with block, so the CPU can write it.
void WaitForBlock(const GpuBlock &block)
{
    if (block.fence == 0 || gpu::HasPassed(block.fence))
        return;
    if (!gpu::WaitForFence(block.fence, FENCE_WAIT_MILLISECONDS))
        SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "[XODK renderer] The GPU did not finish with a texture in time");
}

// Records that the batch being run uses something whose fence is at fence (once per batch, through lastBatch).
void UseInBatch(RenderData *renderData, uint32_t *fence, uint32_t *lastBatch)
{
    if (*lastBatch == renderData->batch)
        return;
    *lastBatch = renderData->batch;
    renderData->batchFences.push_back(fence);
}

// Ends the batch: one fence after its methods covers everything it used, and the vertex blocks it filled.
void FenceBatch(RenderData *renderData)
{
    uint32_t fence = gpu::InsertFence();
    for (uint32_t *used : renderData->batchFences)
        *used = fence;
    renderData->batchFences.clear();
    renderData->vertexBlock.fence = fence;
    renderData->arenaPageSent = true;
    renderData->arenaFence = fence;
    for (GpuBlock &block : renderData->retiredVertexBlocks) {
        block.fence = fence;
        if (block.bytes == VERTEX_BLOCK_BYTES && renderData->spareVertexBlocks.size() < MAXIMUM_SPARE_VERTEX_BLOCKS)
            renderData->spareVertexBlocks.push_back(block);
        else
            FreeBlock(&block);
    }
    renderData->retiredVertexBlocks.clear();
}

// --- The vertex arena

// A block for at least bytes of vertices: a spare one the GPU is done with, or a new one.
bool TakeVertexBlock(RenderData *renderData, size_t bytes)
{
    if (bytes <= VERTEX_BLOCK_BYTES) {
        auto &spares = renderData->spareVertexBlocks;
        auto passed = std::find_if(spares.begin(), spares.end(), [](const GpuBlock &block) {
            return gpu::HasPassed(block.fence);
        });
        if (passed != spares.end()) {
            renderData->vertexBlock = *passed;
            spares.erase(passed);
            return true;
        }
    }
    // Whole pages of its own: nothing else is written into a page the GPU reads vertices from.
    size_t pages = (std::max(bytes, VERTEX_BLOCK_BYTES) + VERTEX_PAGE_BYTES - 1) / VERTEX_PAGE_BYTES;
    GpuBlock block = AllocateBlock(pages * VERTEX_PAGE_BYTES, VERTEX_PAGE_BYTES);
    if (block.memory == nullptr && !renderData->spareVertexBlocks.empty() && bytes <= VERTEX_BLOCK_BYTES) {
        // The heap is full: the oldest spare block comes free first.
        block = renderData->spareVertexBlocks.front();
        renderData->spareVertexBlocks.erase(renderData->spareVertexBlocks.begin());
        WaitForBlock(block);
    }
    if (block.memory == nullptr)
        return false;
    renderData->vertexBlock = block;
    return true;
}

// Room for count records of recordBytes in the vertex arena, aligned to recordBytes from the block's start so that
// consecutive records of one size stay contiguous; *address is the first record's physical address (a multiple of 4).
//
// The vertices that follow a batch sent to the GPU begin on a new page unless the batch's fence has passed, as the
// canvas's do (AllocateVertices in src/graphics/canvas/canvas.cpp says why): xemu 0.8.136 can miss a write to a vertex
// page it is copying for draws already sent. The page after a record that ends within a record of its page's end
// counts as read too.
void *AllocateVertices(RenderData *renderData, size_t count, size_t recordBytes, size_t *address)
{
    size_t bytes = count * recordBytes;
    if (renderData->arenaPageSent) {
        if (!gpu::HasPassed(renderData->arenaFence)) {
            size_t read = renderData->vertexBlockUsed + sizeof(TexturedVertex);
            renderData->vertexBlockUsed = (read + VERTEX_PAGE_BYTES - 1) / VERTEX_PAGE_BYTES * VERTEX_PAGE_BYTES;
        }
        renderData->arenaPageSent = false;
    }
    size_t remainder = renderData->vertexBlockUsed % recordBytes;
    size_t aligned = renderData->vertexBlockUsed + (remainder != 0 ? recordBytes - remainder : 0);
    if (renderData->vertexBlock.memory == nullptr || aligned + bytes + sizeof(TexturedVertex) > renderData->vertexBlock.bytes) {
        if (renderData->vertexBlock.memory != nullptr)
            renderData->retiredVertexBlocks.push_back(renderData->vertexBlock);
        renderData->vertexBlock = GpuBlock{};
        renderData->vertexBlockUsed = 0;
        if (!TakeVertexBlock(renderData, bytes + sizeof(TexturedVertex)))
            return nullptr;
        aligned = 0;
    }
    *address = renderData->vertexBlock.physicalAddress + aligned;
    renderData->vertexBlockUsed = aligned + bytes;
    return renderData->vertexBlock.memory + aligned;
}

void FreeVertexArena(RenderData *renderData)
{
    FreeBlock(&renderData->vertexBlock);
    for (GpuBlock &block : renderData->retiredVertexBlocks)
        FreeBlock(&block);
    for (GpuBlock &block : renderData->spareVertexBlocks)
        FreeBlock(&block);
    renderData->retiredVertexBlocks.clear();
    renderData->spareVertexBlocks.clear();
}

// --- Render targets, viewport and scissor

void GetTargetSize(const RenderData *renderData, int *width, int *height)
{
    if (renderData->activeRenderTarget != nullptr) {
        *width = renderData->activeRenderTarget->width;
        *height = renderData->activeRenderTarget->height;
    } else {
        *width = static_cast<int>(gpu::GetFramebufferWidth());
        *height = static_cast<int>(gpu::GetFramebufferHeight());
    }
}

// The scissor rectangle; the window clip's maximum is inclusive. width and height are at least 1.
void PushScissor(int x, int y, int width, int height)
{
    push.Method(NV097_SET_WINDOW_CLIP_TYPE, 0)
        .Method(NV097_SET_WINDOW_CLIP_HORIZONTAL, (static_cast<uint32_t>(x + width - 1) << 16) | static_cast<uint32_t>(x))
        .Method(NV097_SET_WINDOW_CLIP_VERTICAL, (static_cast<uint32_t>(y + height - 1) << 16) | static_cast<uint32_t>(y));
}

// The viewport cut by the clip rectangle and the target. The hardware has no empty scissor, so draws are skipped while
// the region is empty.
void PushCurrentScissor(RenderData *renderData)
{
    SDL_Rect rectangle = renderData->viewport;
    if (renderData->clipRectangleEnabled) {
        SDL_Rect clip = renderData->clipRectangle;
        clip.x += renderData->viewport.x;
        clip.y += renderData->viewport.y;
        if (!SDL_GetRectIntersection(&clip, &renderData->viewport, &rectangle))
            rectangle = SDL_Rect{0, 0, 0, 0};
    }
    int targetWidth;
    int targetHeight;
    GetTargetSize(renderData, &targetWidth, &targetHeight);
    rectangle.x = SDL_clamp(rectangle.x, 0, targetWidth);
    rectangle.y = SDL_clamp(rectangle.y, 0, targetHeight);
    rectangle.w = SDL_clamp(rectangle.w, 0, targetWidth - rectangle.x);
    rectangle.h = SDL_clamp(rectangle.h, 0, targetHeight - rectangle.y);
    renderData->scissorEmpty = rectangle.w <= 0 || rectangle.h <= 0;
    if (!renderData->scissorEmpty)
        PushScissor(rectangle.x, rectangle.y, rectangle.w, rectangle.h);
}

// Sends the render target (the back buffer, or a texture) with its full viewport and no clipping, in order with the
// drawing before it: the GPU finishes that first, so the old target can be sampled as a texture afterwards.
void PushRenderTarget(RenderData *renderData)
{
    const Texture *target = renderData->activeRenderTarget;
    gpu::RenderTarget surface = gpu::GetBackBufferTarget();
    if (target != nullptr) {
        surface = gpu::RenderTarget{};
        surface.color = target->texels.memory;
        surface.colorFormat = target->surfaceFormat.value_or(NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8);
        surface.width = static_cast<uint32_t>(target->width);
        surface.height = static_cast<uint32_t>(target->height);
        surface.colorPitch = static_cast<uint32_t>(target->pitch);
    }
    renderData->surfaceFormat = surface.colorFormat;
    // The target may be sampled later: the next draw binds its texture again, which flushes the texture cache.
    renderData->activeTextures.fill(nullptr);
    renderData->viewport = SDL_Rect{0, 0, static_cast<int>(surface.width), static_cast<int>(surface.height)};
    renderData->clipRectangle = renderData->viewport;
    renderData->viewportDirty = false;
    renderData->clipRectangleEnabled = false;
    renderData->scissorEmpty = false;

    push = gpu::BeginPush();
    push.Method(NV097_WAIT_FOR_IDLE, 0);
    gpu::EndPush(push);
    // A render target change turns CONTROL0's YCbCr conversion off.
    renderData->convertingYCbCr = false;
    if (!gpu::SetRenderTarget(surface)) {
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "[XODK renderer] The GPU cannot draw into this render target");
        renderData->convertingYCbCr.reset();
    }
    push = gpu::BeginPush();
    push.SetViewportOffset(0.0f, 0.0f, 0.0f, 0.0f);
    PushScissor(0, 0, static_cast<int>(surface.width), static_cast<int>(surface.height));
    gpu::EndPush(push);
}

void SetViewport(RenderData *renderData, const SDL_Rect &viewport)
{
    if (!renderData->viewportDirty && memcmp(&viewport, &renderData->viewport, sizeof(SDL_Rect)) == 0)
        return;
    renderData->viewport = viewport;
    renderData->viewportDirty = false;
    push.SetViewportOffset(static_cast<float>(viewport.x), static_cast<float>(viewport.y), 0.0f, 0.0f);
    PushCurrentScissor(renderData);
}

void SetClipRectangle(RenderData *renderData, bool enabled, const SDL_Rect &clipRectangle)
{
    bool unchanged = renderData->clipRectangleEnabled == enabled
                     && (!enabled || memcmp(&clipRectangle, &renderData->clipRectangle, sizeof(SDL_Rect)) == 0);
    if (unchanged)
        return;
    renderData->clipRectangleEnabled = enabled;
    if (enabled)
        renderData->clipRectangle = clipRectangle;
    PushCurrentScissor(renderData);
}

#if XODK_SDL_RENDER_SHOW_FPS
// The frame rate, averaged over 60 frames, drawn with the GPU's text overlay.
constexpr int FPS_AVERAGE_FRAMES = 60;
uint64_t frameStart = 0;
uint64_t averagedTime = 0;
int averagedFrames = 0;
float framesPerSecond = 0.0f;

void StartFrameTiming()
{
    frameStart = SDL_GetTicksNS();
}

void ShowFrameRate()
{
    averagedTime += SDL_GetTicksNS() - frameStart;
    if (++averagedFrames == FPS_AVERAGE_FRAMES) {
        framesPerSecond = 1e9f * FPS_AVERAGE_FRAMES / static_cast<float>(averagedTime);
        averagedFrames = 0;
        averagedTime = 0;
    }
    push = gpu::BeginPush();
    PushScissor(0, 0, static_cast<int>(gpu::GetFramebufferWidth()), static_cast<int>(gpu::GetFramebufferHeight()));
    gpu::EndPush(push);
    char text[16];
    int length = SDL_snprintf(text, sizeof(text), "FPS: %.02f", static_cast<double>(framesPerSecond));
    gpu::ClearOverlay();
    gpu::Fill(20, 25, length * 10, 20, 0xFF000000);
    gpu::PrintOverlay("%s", text);
    gpu::DrawOverlay();
}
#else
void StartFrameTiming()
{
    // Frame timing is off.
}
#endif

// --- Formats

// The NV2A surface format of a render target's SDL format.
std::optional<uint32_t> SurfaceFormatOf(SDL_PixelFormat format)
{
    switch (format) {
    case SDL_PIXELFORMAT_RGB565:
        return NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5;
    case SDL_PIXELFORMAT_XRGB8888:
    case SDL_PIXELFORMAT_ARGB8888:
        return NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8;
    default:
        return std::nullopt;
    }
}

// The NV2A texture format of an SDL format, swizzled or linear (YUV is linear only, paletted swizzled only).
std::optional<gpu::TextureFormat> TextureFormatOf(SDL_PixelFormat format, bool swizzled)
{
    using gpu::TextureFormat;
    switch (format) {
    case SDL_PIXELFORMAT_ARGB1555:
        return swizzled ? TextureFormat::A1R5G5B5_SWIZZLED : TextureFormat::A1R5G5B5;
    case SDL_PIXELFORMAT_XRGB1555:
        return swizzled ? TextureFormat::X1R5G5B5_SWIZZLED : TextureFormat::X1R5G5B5;
    case SDL_PIXELFORMAT_RGB565:
        return swizzled ? TextureFormat::R5G6B5_SWIZZLED : TextureFormat::R5G6B5;
    case SDL_PIXELFORMAT_ARGB4444:
        return swizzled ? TextureFormat::A4R4G4B4_SWIZZLED : TextureFormat::A4R4G4B4;
    case SDL_PIXELFORMAT_ARGB8888:
        return swizzled ? TextureFormat::A8R8G8B8_SWIZZLED : TextureFormat::A8R8G8B8;
    case SDL_PIXELFORMAT_XRGB8888:
        return swizzled ? TextureFormat::X8R8G8B8_SWIZZLED : TextureFormat::X8R8G8B8;
    case SDL_PIXELFORMAT_RGBA8888:
        return swizzled ? TextureFormat::R8G8B8A8_SWIZZLED : TextureFormat::R8G8B8A8;
    case SDL_PIXELFORMAT_ABGR8888:
        return swizzled ? TextureFormat::A8B8G8R8_SWIZZLED : TextureFormat::A8B8G8R8;
    case SDL_PIXELFORMAT_BGRA8888:
        return swizzled ? TextureFormat::B8G8R8A8_SWIZZLED : TextureFormat::B8G8R8A8;
    case SDL_PIXELFORMAT_INDEX8:
        return swizzled ? std::optional(TextureFormat::I8_A8R8G8B8_SWIZZLED) : std::nullopt;
    case SDL_PIXELFORMAT_YUY2:
        return swizzled ? std::nullopt : std::optional(TextureFormat::YUY2);
    case SDL_PIXELFORMAT_UYVY:
        return swizzled ? std::nullopt : std::optional(TextureFormat::UYVY);
    default:
        return std::nullopt;
    }
}

bool IsPowerOfTwo(int value)
{
    return value > 0 && (value & (value - 1)) == 0;
}

// The smallest power of two of at least value and minimum.
int PowerOfTwoAtLeast(int value, int minimum)
{
    int size = minimum;
    while (size < value)
        size <<= 1;
    return size;
}

// --- Swizzled uploads

// The bits of a swizzled address that belong to x and to y, for a texture of width x height (powers of two).
void SwizzleMasks(int width, int height, uint32_t *maskX, uint32_t *maskY)
{
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t bit = 1;
    for (int size = 1; size < width || size < height; size <<= 1) {
        if (size < width) {
            x |= bit;
            bit <<= 1;
        }
        if (size < height) {
            y |= bit;
            bit <<= 1;
        }
    }
    *maskX = x;
    *maskY = y;
}

// value's bits spread over mask's set bits, lowest first.
uint32_t SpreadBits(int value, uint32_t mask)
{
    uint32_t result = 0;
    for (int bit = 1; value != 0 && mask != 0; bit <<= 1) {
        uint32_t lowest = mask & (~mask + 1u);
        if ((value & bit) != 0)
            result |= lowest;
        mask &= ~lowest;
    }
    return result;
}

// Writes rectangle of a linear image (source, sourcePitch) into a swizzled texture. Stepping a masked coordinate
// with (offset - mask) & mask moves to the next texel along that axis.
template <typename Texel>
void SwizzleRectangleTexels(const uint8_t *source, int sourcePitch, uint8_t *texture, uint32_t maskX, uint32_t maskY, const SDL_Rect &rectangle)
{
    auto *texels = reinterpret_cast<Texel *>(texture);
    uint32_t startX = SpreadBits(rectangle.x, maskX);
    uint32_t offsetY = SpreadBits(rectangle.y, maskY);
    for (int row = 0; row < rectangle.h; row++) {
        auto *sourceRow = reinterpret_cast<const Texel *>(source + row * sourcePitch);
        uint32_t offsetX = startX;
        for (int column = 0; column < rectangle.w; column++) {
            texels[offsetX | offsetY] = sourceRow[column];
            offsetX = (offsetX - maskX) & maskX;
        }
        offsetY = (offsetY - maskY) & maskY;
    }
}

void SwizzleSubRectangle(const uint8_t *source, int sourcePitch, const Texture &texture, const SDL_Rect &rectangle)
{
    uint32_t maskX;
    uint32_t maskY;
    SwizzleMasks(texture.dataWidth, texture.dataHeight, &maskX, &maskY);
    if (texture.bytesPerPixel == 4)
        SwizzleRectangleTexels<uint32_t>(source, sourcePitch, texture.texels.memory, maskX, maskY, rectangle);
    else if (texture.bytesPerPixel == 2)
        SwizzleRectangleTexels<uint16_t>(source, sourcePitch, texture.texels.memory, maskX, maskY, rectangle);
    else
        SwizzleRectangleTexels<uint8_t>(source, sourcePitch, texture.texels.memory, maskX, maskY, rectangle);
}

// Writes rectangle into a swizzled texture; a texture padded to a power of two also gets its last column and row
// repeated into the padding, so linear filtering at the edge does not blend in the padding.
void WriteSwizzled(const Texture &texture, const SDL_Rect &rectangle, const uint8_t *source, int pitch)
{
    bool whole = rectangle.x == 0 && rectangle.y == 0 && rectangle.w == texture.dataWidth && rectangle.h == texture.dataHeight;
    if (whole) {
        gpu::SwizzleRectangle(source, static_cast<unsigned>(texture.dataWidth), static_cast<unsigned>(texture.dataHeight), texture.texels.memory,
                              static_cast<unsigned>(pitch), static_cast<unsigned>(texture.bytesPerPixel));
        return;
    }
    SwizzleSubRectangle(source, pitch, texture, rectangle);
    bool rightEdge = rectangle.x + rectangle.w == texture.width && texture.width < texture.dataWidth;
    bool bottomEdge = rectangle.y + rectangle.h == texture.height && texture.height < texture.dataHeight;
    const uint8_t *lastColumn = source + (rectangle.w - 1) * texture.bytesPerPixel;
    const uint8_t *lastRow = source + (rectangle.h - 1) * pitch;
    if (rightEdge)
        SwizzleSubRectangle(lastColumn, pitch, texture, SDL_Rect{texture.width, rectangle.y, 1, rectangle.h});
    if (bottomEdge)
        SwizzleSubRectangle(lastRow, pitch, texture, SDL_Rect{rectangle.x, texture.height, rectangle.w, 1});
    if (rightEdge && bottomEdge)
        SwizzleSubRectangle(lastRow + (rectangle.w - 1) * texture.bytesPerPixel, pitch, texture, SDL_Rect{texture.width, texture.height, 1, 1});
}

// --- Textures

// Makes the next draw with texture bind it again (which flushes the GPU's texture cache).
void ForgetTexture(RenderData *renderData, const Texture *texture)
{
    for (const Texture *&active : renderData->activeTextures) {
        if (active == texture)
            active = nullptr;
    }
}

// Publishes the texture's GPU handles (src/engines/sdl3/README.md).
void PublishTextureProperties(SDL_Texture *texture, const Texture &created)
{
    SDL_PropertiesID properties = SDL_GetTextureProperties(texture);
    SDL_SetPointerProperty(properties, TEXTURE_MEMORY_PROPERTY, created.texels.memory);
    SDL_SetNumberProperty(properties, TEXTURE_ADDRESS_PROPERTY, created.texels.physicalAddress);
    SDL_SetNumberProperty(properties, TEXTURE_FORMAT_PROPERTY, static_cast<Sint64>(created.format));
    SDL_SetNumberProperty(properties, TEXTURE_PITCH_PROPERTY, created.pitch);
    SDL_SetBooleanProperty(properties, TEXTURE_SWIZZLED_PROPERTY, created.swizzled);
    if (created.surfaceFormat)
        SDL_SetNumberProperty(properties, TEXTURE_SURFACE_FORMAT_PROPERTY, *created.surfaceFormat);
}

// Before the CPU writes to texture: waits for the GPU if it may still read it, and makes the next draw bind it again
// (which flushes the GPU's texture cache).
void WaitForTextureIdle(RenderData *renderData, Texture *texture)
{
    WaitForBlock(texture->texels);
    ForgetTexture(renderData, texture);
}

// Before a streaming texture is written whole: when the GPU may still read it, it gets new memory (the old is freed
// once the GPU is done), so the CPU does not wait.
void ReplaceTexelsIfBusy(RenderData *renderData, SDL_Texture *texture, Texture *replaced)
{
    if (replaced->texels.fence == 0 || gpu::HasPassed(replaced->texels.fence))
        return;
    GpuBlock fresh = AllocateBlock(replaced->texels.bytes, 64);
    if (fresh.memory == nullptr)
        return;
    FreeBlock(&replaced->texels);
    replaced->texels = fresh;
    ForgetTexture(renderData, replaced);
    PublishTextureProperties(texture, *replaced);
}

void WindowEvent(SDL_Renderer *, const SDL_WindowEvent *)
{
    // The one window never changes.
}

bool GetOutputSize(SDL_Renderer *, int *width, int *height)
{
    if (width != nullptr)
        *width = static_cast<int>(gpu::GetFramebufferWidth());
    if (height != nullptr)
        *height = static_cast<int>(gpu::GetFramebufferHeight());
    return true;
}

// Static power-of-two textures (4 x 4 or larger) are swizzled, for faster sampling and wrapping, and paletted ones
// always (the GPU has no linear paletted format: other sizes are padded to a power of two); the others are linear, their
// rows aligned to 64 bytes for render targets and 8 for textures. YUV in BT.601 limited range stays YUY2 or UYVY, which
// the GPU converts as it samples them (SetYCbCrConversion); in another colour space the CPU converts it into X8R8G8B8.
bool CreateTexture(SDL_Renderer *, SDL_Texture *texture, SDL_PropertiesID)
{
    bool renderTarget = texture->access == SDL_TEXTUREACCESS_TARGET;
    std::optional<uint32_t> surfaceFormat = SurfaceFormatOf(texture->format);
    if (renderTarget && !surfaceFormat)
        return SDL_SetError("[XODK renderer] Unsupported render target format (%s)", SDL_GetPixelFormatName(texture->format));
    bool paletted = texture->format == SDL_PIXELFORMAT_INDEX8;
    bool yuv = texture->format == SDL_PIXELFORMAT_YUY2 || texture->format == SDL_PIXELFORMAT_UYVY;
    bool convertedYUV = yuv && texture->colorspace != SDL_COLORSPACE_BT601_LIMITED;
    bool powerOfTwo = texture->w >= 4 && IsPowerOfTwo(texture->w) && texture->h >= 4 && IsPowerOfTwo(texture->h);
    bool swizzled = paletted || (texture->access == SDL_TEXTUREACCESS_STATIC && powerOfTwo && !yuv);
    std::optional<gpu::TextureFormat> format = convertedYUV ? gpu::TextureFormat::X8R8G8B8 : TextureFormatOf(texture->format, swizzled);
    if (!format)
        return SDL_SetError("[XODK renderer] Unsupported texture format (%s)", SDL_GetPixelFormatName(texture->format));

    auto *created = new (std::nothrow) Texture{};
    if (created == nullptr)
        return SDL_OutOfMemory();
    created->swizzled = swizzled;
    created->paletted = paletted;
    created->streaming = texture->access == SDL_TEXTUREACCESS_STREAMING;
    created->convertedYUV = convertedYUV;
    created->sampledAsYCbCr = yuv && !convertedYUV;
    created->format = *format;
    created->bytesPerPixel = convertedYUV ? 4 : SDL_BYTESPERPIXEL(texture->format);
    created->width = texture->w;
    created->height = texture->h;
    if (renderTarget) {
        created->surfaceFormat = surfaceFormat;
        created->keepsAlpha = SDL_ISPIXELFORMAT_ALPHA(texture->format);
    }
    if (swizzled) {
        created->dataWidth = PowerOfTwoAtLeast(texture->w, 4);
        created->dataHeight = PowerOfTwoAtLeast(texture->h, 4);
        created->uScale = static_cast<float>(texture->w) / static_cast<float>(created->dataWidth);
        created->vScale = static_cast<float>(texture->h) / static_cast<float>(created->dataHeight);
    } else {
        int minimumRows = 8 / created->bytesPerPixel;
        // The NV2A takes a linear texture's rows only at a pitch that is a multiple of 64 bytes (a 4-byte pitch is
        // "invalid data" on a 1.6; xemu takes any), for render targets and textures alike.
        int alignment = 64 / created->bytesPerPixel;
        created->dataWidth = (texture->w + alignment - 1) & ~(alignment - 1);
        created->dataHeight = std::max(texture->h, minimumRows);
        created->uScale = static_cast<float>(texture->w);
        created->vScale = static_cast<float>(texture->h);
    }
    created->pitch = created->dataWidth * created->bytesPerPixel;

    size_t bytes = static_cast<size_t>(created->dataHeight) * static_cast<size_t>(created->pitch);
    created->texels = AllocateBlock(bytes, 64);
    if (created->texels.memory == nullptr) {
        delete created;
        return SDL_OutOfMemory();
    }
    SDL_memset(created->texels.memory, 0, bytes);
    texture->internal = created;
    PublishTextureProperties(texture, *created);
    return true;
}

void DestroyTexture(SDL_Renderer *renderer, SDL_Texture *texture)
{
    RenderData *renderData = RenderDataOf(renderer);
    Texture *destroyed = TextureOf(texture);
    if (destroyed == nullptr)
        return;
    if (renderData->activeRenderTarget == destroyed)
        renderData->activeRenderTarget = nullptr;
    ForgetTexture(renderData, destroyed);
    FreeBlock(&destroyed->texels);
    SDL_free(destroyed->staging);
    delete destroyed;
    texture->internal = nullptr;
}

// Writes rectangle of pixels in SDL's format (YUV converted by the CPU when the texture needs it).
void WriteTexels(Texture *texture, const SDL_Rect &rectangle, const uint8_t *source, int pitch, SDL_Texture *sdlTexture)
{
    if (texture->swizzled) {
        WriteSwizzled(*texture, rectangle, source, pitch);
        return;
    }
    uint8_t *destination = &texture->texels.memory[rectangle.y * texture->pitch + rectangle.x * texture->bytesPerPixel];
    if (texture->convertedYUV) {
        SDL_ConvertPixelsAndColorspace(rectangle.w, rectangle.h, sdlTexture->format, sdlTexture->colorspace, 0, source, pitch,
                                       SDL_PIXELFORMAT_XRGB8888, SDL_COLORSPACE_SRGB, 0, destination, texture->pitch);
        return;
    }
    size_t rowBytes = static_cast<size_t>(rectangle.w) * static_cast<size_t>(texture->bytesPerPixel);
    if (pitch == texture->pitch && rowBytes == static_cast<size_t>(texture->pitch)) {
        SDL_memcpy(destination, source, rowBytes * static_cast<size_t>(rectangle.h));
        return;
    }
    for (int row = 0; row < rectangle.h; row++) {
        SDL_memcpy(destination, source, rowBytes);
        source += pitch;
        destination += texture->pitch;
    }
}

bool UpdateTexture(SDL_Renderer *renderer, SDL_Texture *texture, const SDL_Rect *rectangle, const void *pixels, int pitch)
{
    RenderData *renderData = RenderDataOf(renderer);
    Texture *updated = TextureOf(texture);
    bool whole = rectangle->x == 0 && rectangle->y == 0 && rectangle->w == updated->width && rectangle->h == updated->height;
    if (whole && updated->streaming)
        ReplaceTexelsIfBusy(renderData, texture, updated);
    WaitForTextureIdle(renderData, updated);
    WriteTexels(updated, *rectangle, static_cast<const uint8_t *>(pixels), pitch, texture);
    return true;
}

// Linear textures in SDL's format are locked in place; swizzled and converted ones through a staging copy, written into
// the texels at unlock.
bool LockTexture(SDL_Renderer *renderer, SDL_Texture *texture, const SDL_Rect *rectangle, void **pixels, int *pitch)
{
    RenderData *renderData = RenderDataOf(renderer);
    Texture *locked = TextureOf(texture);
    bool whole = rectangle->x == 0 && rectangle->y == 0 && rectangle->w == locked->width && rectangle->h == locked->height;
    if (!locked->swizzled && !locked->convertedYUV) {
        if (whole)
            ReplaceTexelsIfBusy(renderData, texture, locked);
        WaitForTextureIdle(renderData, locked);
        *pixels = &locked->texels.memory[rectangle->y * locked->pitch + rectangle->x * locked->bytesPerPixel];
        *pitch = locked->pitch;
        return true;
    }
    int sourceBytesPerPixel = SDL_BYTESPERPIXEL(texture->format);
    if (locked->staging == nullptr) {
        locked->stagingPitch = ((locked->width + 1) & ~1) * sourceBytesPerPixel;
        locked->staging = static_cast<uint8_t *>(SDL_calloc(static_cast<size_t>(locked->height), static_cast<size_t>(locked->stagingPitch)));
        if (locked->staging == nullptr)
            return SDL_OutOfMemory();
    }
    locked->lockedRectangle = *rectangle;
    *pixels = &locked->staging[rectangle->y * locked->stagingPitch + rectangle->x * sourceBytesPerPixel];
    *pitch = locked->stagingPitch;
    return true;
}

void UnlockTexture(SDL_Renderer *renderer, SDL_Texture *texture)
{
    Texture *locked = TextureOf(texture);
    if (!locked->swizzled && !locked->convertedYUV)
        return;
    const SDL_Rect &rectangle = locked->lockedRectangle;
    const uint8_t *source = &locked->staging[rectangle.y * locked->stagingPitch + rectangle.x * SDL_BYTESPERPIXEL(texture->format)];
    UpdateTexture(renderer, texture, &rectangle, source, locked->stagingPitch);
}

// --- Palettes

bool CreatePalette(SDL_Renderer *, SDL_TexturePalette *palette)
{
    auto *created = new (std::nothrow) Palette{};
    if (created == nullptr)
        return SDL_OutOfMemory();
    created->colors = AllocateBlock(PALETTE_BYTES, 64);
    if (created->colors.memory == nullptr) {
        delete created;
        return SDL_OutOfMemory();
    }
    SDL_memset(created->colors.memory, 0, PALETTE_BYTES);
    palette->internal = created;
    return true;
}

// The colours go to GPU memory as A8R8G8B8; when the GPU may still read the old ones, the palette moves to new memory.
bool UpdatePalette(SDL_Renderer *renderer, SDL_TexturePalette *palette, int count, SDL_Color *colors)
{
    RenderData *renderData = RenderDataOf(renderer);
    auto *updated = static_cast<Palette *>(palette->internal);
    if (updated->colors.fence != 0 && !gpu::HasPassed(updated->colors.fence)) {
        GpuBlock fresh = AllocateBlock(PALETTE_BYTES, 64);
        if (fresh.memory != nullptr) {
            FreeBlock(&updated->colors);
            updated->colors = fresh;
            SDL_memset(updated->colors.memory, 0, PALETTE_BYTES);
        } else {
            WaitForBlock(updated->colors);
        }
    }
    auto *entries = reinterpret_cast<uint32_t *>(updated->colors.memory);
    for (int index = 0; index < std::min(count, PALETTE_ENTRIES); index++) {
        const SDL_Color &color = colors[index];
        entries[index] = (static_cast<uint32_t>(color.a) << 24) | (static_cast<uint32_t>(color.r) << 16) | (static_cast<uint32_t>(color.g) << 8) | color.b;
    }
    if (renderData->activePalette == updated)
        renderData->activePalette = nullptr;
    return true;
}

void DestroyPalette(SDL_Renderer *renderer, SDL_TexturePalette *palette)
{
    auto *destroyed = static_cast<Palette *>(palette->internal);
    if (destroyed == nullptr)
        return;
    RenderData *renderData = RenderDataOf(renderer);
    if (renderData != nullptr && renderData->activePalette == destroyed)
        renderData->activePalette = nullptr;
    FreeBlock(&destroyed->colors);
    delete destroyed;
    palette->internal = nullptr;
}

// Publishes the palette's address on the texture; the next draw binds it.
bool ChangeTexturePalette(SDL_Renderer *renderer, SDL_Texture *texture)
{
    RenderData *renderData = RenderDataOf(renderer);
    renderData->activePalette = nullptr;
    if (texture->palette != nullptr && texture->palette->internal != nullptr) {
        auto *palette = static_cast<Palette *>(texture->palette->internal);
        SDL_SetNumberProperty(SDL_GetTextureProperties(texture), TEXTURE_PALETTE_ADDRESS_PROPERTY, palette->colors.physicalAddress);
    }
    return true;
}

// --- Blending

std::optional<gpu::BlendFactor> BlendFactorOf(SDL_BlendFactor factor)
{
    using gpu::BlendFactor;
    switch (factor) {
    case SDL_BLENDFACTOR_ZERO:
        return BlendFactor::ZERO;
    case SDL_BLENDFACTOR_ONE:
        return BlendFactor::ONE;
    case SDL_BLENDFACTOR_SRC_COLOR:
        return BlendFactor::SOURCE_COLOR;
    case SDL_BLENDFACTOR_ONE_MINUS_SRC_COLOR:
        return BlendFactor::ONE_MINUS_SOURCE_COLOR;
    case SDL_BLENDFACTOR_SRC_ALPHA:
        return BlendFactor::SOURCE_ALPHA;
    case SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA:
        return BlendFactor::ONE_MINUS_SOURCE_ALPHA;
    case SDL_BLENDFACTOR_DST_COLOR:
        return BlendFactor::DESTINATION_COLOR;
    case SDL_BLENDFACTOR_ONE_MINUS_DST_COLOR:
        return BlendFactor::ONE_MINUS_DESTINATION_COLOR;
    case SDL_BLENDFACTOR_DST_ALPHA:
        return BlendFactor::DESTINATION_ALPHA;
    case SDL_BLENDFACTOR_ONE_MINUS_DST_ALPHA:
        return BlendFactor::ONE_MINUS_DESTINATION_ALPHA;
    default:
        return std::nullopt;
    }
}

std::optional<gpu::BlendEquation> BlendEquationOf(SDL_BlendOperation operation)
{
    using gpu::BlendEquation;
    switch (operation) {
    case SDL_BLENDOPERATION_ADD:
        return BlendEquation::ADD;
    case SDL_BLENDOPERATION_SUBTRACT:
        return BlendEquation::SUBTRACT;
    case SDL_BLENDOPERATION_REV_SUBTRACT:
        return BlendEquation::REVERSE_SUBTRACT;
    case SDL_BLENDOPERATION_MINIMUM:
        return BlendEquation::MIN;
    case SDL_BLENDOPERATION_MAXIMUM:
        return BlendEquation::MAX;
    default:
        return std::nullopt;
    }
}

// Custom blend modes: any factors and operation SDL names, for colour and for alpha.
bool SupportsBlendMode(SDL_Renderer *, SDL_BlendMode blendMode)
{
    return BlendFactorOf(SDL_GetBlendModeSrcColorFactor(blendMode)) && BlendFactorOf(SDL_GetBlendModeDstColorFactor(blendMode))
           && BlendEquationOf(SDL_GetBlendModeColorOperation(blendMode)) && BlendFactorOf(SDL_GetBlendModeSrcAlphaFactor(blendMode))
           && BlendFactorOf(SDL_GetBlendModeDstAlphaFactor(blendMode)) && BlendEquationOf(SDL_GetBlendModeAlphaOperation(blendMode));
}

constexpr uint32_t COLOR_CHANNELS = gpu::COLOR_MASK_RED | gpu::COLOR_MASK_GREEN | gpu::COLOR_MASK_BLUE;
constexpr uint32_t ALL_CHANNELS = COLOR_CHANNELS | gpu::COLOR_MASK_ALPHA;

// The engine's blend state for one pass of a draw in blendMode: the colour factors, or the alpha factors for the alpha
// pass.
BlendState BlendStateOf(SDL_BlendMode blendMode, BlendPass pass)
{
    BlendState state;
    switch (pass) {
    case BlendPass::ALL_CHANNELS:
        state.colorMask = ALL_CHANNELS;
        break;
    case BlendPass::COLOR_CHANNELS:
        state.colorMask = COLOR_CHANNELS;
        break;
    case BlendPass::ALPHA_CHANNEL:
        state.colorMask = gpu::COLOR_MASK_ALPHA;
        break;
    }
    if (blendMode == SDL_BLENDMODE_NONE)
        return state;
    bool alpha = pass == BlendPass::ALPHA_CHANNEL;
    SDL_BlendFactor source = alpha ? SDL_GetBlendModeSrcAlphaFactor(blendMode) : SDL_GetBlendModeSrcColorFactor(blendMode);
    SDL_BlendFactor destination = alpha ? SDL_GetBlendModeDstAlphaFactor(blendMode) : SDL_GetBlendModeDstColorFactor(blendMode);
    SDL_BlendOperation operation = alpha ? SDL_GetBlendModeAlphaOperation(blendMode) : SDL_GetBlendModeColorOperation(blendMode);
    state.enabled = true;
    state.source = BlendFactorOf(source).value_or(gpu::BlendFactor::SOURCE_ALPHA);
    state.destination = BlendFactorOf(destination).value_or(gpu::BlendFactor::ONE_MINUS_SOURCE_ALPHA);
    state.equation = BlendEquationOf(operation).value_or(gpu::BlendEquation::ADD);
    return state;
}

void SetBlendState(RenderData *renderData, const BlendState &state)
{
    if (renderData->blendState == state)
        return;
    renderData->blendState = state;
    push.SetBlendEnabled(state.enabled).SetColorMask(state.colorMask);
    if (state.enabled)
        push.SetBlendSourceFactor(state.source).SetBlendDestinationFactor(state.destination).SetBlendEquation(state.equation);
}

// Whether a draw in blendMode needs a second pass for alpha: the target keeps alpha (a texture with alpha; the back
// buffer's alpha is never shown or read) and the mode blends alpha with other factors or another operation than colour.
bool NeedsAlphaPass(const RenderData *renderData, SDL_BlendMode blendMode)
{
    if (blendMode == SDL_BLENDMODE_NONE || renderData->activeRenderTarget == nullptr || !renderData->activeRenderTarget->keepsAlpha)
        return false;
    return SDL_GetBlendModeSrcColorFactor(blendMode) != SDL_GetBlendModeSrcAlphaFactor(blendMode)
           || SDL_GetBlendModeDstColorFactor(blendMode) != SDL_GetBlendModeDstAlphaFactor(blendMode)
           || SDL_GetBlendModeColorOperation(blendMode) != SDL_GetBlendModeAlphaOperation(blendMode);
}

// Runs draw (which sends the draw methods) in blendMode: once, or for the colour channels and then for alpha.
template <typename Draw>
void DrawBlended(RenderData *renderData, SDL_BlendMode blendMode, Draw draw)
{
    if (!NeedsAlphaPass(renderData, blendMode)) {
        SetBlendState(renderData, BlendStateOf(blendMode, BlendPass::ALL_CHANNELS));
        draw();
        return;
    }
    SetBlendState(renderData, BlendStateOf(blendMode, BlendPass::COLOR_CHANNELS));
    draw();
    SetBlendState(renderData, BlendStateOf(blendMode, BlendPass::ALPHA_CHANNEL));
    draw();
}

// --- Combiners and colours

// One register combiner stage (set by SetShading) writing spare 0, and the final combiner passing it out.
void InitializeCombiners()
{
    push.Method(NV097_SET_SHADER_OTHER_STAGE_INPUT, 0)
        .Method(NV097_SET_COMBINER_ALPHA_OCW,
                gpu::Field(NV097_SET_COMBINER_ALPHA_OCW_AB_DST, 0x4)
                    | gpu::Field(NV097_SET_COMBINER_ALPHA_OCW_OP, NV097_SET_COMBINER_ALPHA_OCW_OP_NOSHIFT))
        .Method(NV097_SET_COMBINER_CONTROL,
                gpu::Field(NV097_SET_COMBINER_CONTROL_FACTOR0, NV097_SET_COMBINER_CONTROL_FACTOR0_SAME_FACTOR_ALL)
                    | gpu::Field(NV097_SET_COMBINER_CONTROL_FACTOR1, NV097_SET_COMBINER_CONTROL_FACTOR1_SAME_FACTOR_ALL)
                    | gpu::Field(NV097_SET_COMBINER_CONTROL_ITERATION_COUNT, 1))
        .Method(NV097_SET_COMBINER_SPECULAR_FOG_CW0, gpu::Field(NV097_SET_COMBINER_SPECULAR_FOG_CW0_D_SOURCE, 0x4))
        .Method(NV097_SET_COMBINER_SPECULAR_FOG_CW1,
                gpu::Field(NV097_SET_COMBINER_SPECULAR_FOG_CW1_G_SOURCE, 0x4) | gpu::Field(NV097_SET_COMBINER_SPECULAR_FOG_CW1_G_ALPHA, 1));
}

// The texture shader stages and the combiner stage: diffuse colour alone (A = diffuse, B = 1), or diffuse times the
// texture (A = texture 0, or texture 1 for pixel art; B = diffuse). Leaving pixel art turns stage 1 and stage 0's
// texture matrix off again.
void SetShading(RenderData *renderData, Shading shading)
{
    if (renderData->shading == shading)
        return;
    if (renderData->shading != Shading::COLOR && renderData->shading != Shading::TEXTURED) {
        push.SetTextureControl0(1, false, 0, 0).SetTextureMatrixEnabled(0, false).SetTextureMatrixEnabled(1, false);
        renderData->activeTextures.fill(nullptr);
        renderData->activePixelArtTable = nullptr;
    }
    if (shading == Shading::PIXEL_ART)
        renderData->activeTextures[0] = nullptr;
    renderData->shading = shading;
    bool textured = shading != Shading::COLOR;
    uint32_t sourceA = shading == Shading::PIXEL_ART ? 0x9 : (textured ? 0x8 : 0x4);
    uint32_t sourceB = textured ? 0x4 : 0x0;
    uint32_t mapB = textured ? 0x6 : 0x1;
    uint32_t stageProgram = 0;
    if (textured)
        stageProgram = gpu::Field(NV097_SET_SHADER_STAGE_PROGRAM_STAGE0, NV097_SET_SHADER_STAGE_PROGRAM_STAGE0_2D_PROJECTIVE);
    if (shading == Shading::PIXEL_ART)
        stageProgram |= gpu::Field(NV097_SET_SHADER_STAGE_PROGRAM_STAGE1, NV097_SET_SHADER_STAGE_PROGRAM_STAGE1_BUMPENVMAP);
    push.Method(NV097_SET_SHADER_STAGE_PROGRAM, stageProgram)
        .Method(NV097_SET_COMBINER_COLOR_ICW,
                gpu::Field(NV097_SET_COMBINER_COLOR_ICW_A_SOURCE, sourceA) | gpu::Field(NV097_SET_COMBINER_COLOR_ICW_A_MAP, 0x6)
                    | gpu::Field(NV097_SET_COMBINER_COLOR_ICW_B_SOURCE, sourceB) | gpu::Field(NV097_SET_COMBINER_COLOR_ICW_B_MAP, mapB))
        .Method(NV097_SET_COMBINER_ALPHA_ICW,
                gpu::Field(NV097_SET_COMBINER_ALPHA_ICW_A_SOURCE, sourceA) | gpu::Field(NV097_SET_COMBINER_ALPHA_ICW_A_ALPHA, 1)
                    | gpu::Field(NV097_SET_COMBINER_ALPHA_ICW_A_MAP, 0x6) | gpu::Field(NV097_SET_COMBINER_ALPHA_ICW_B_SOURCE, sourceB)
                    | gpu::Field(NV097_SET_COMBINER_ALPHA_ICW_B_ALPHA, 1) | gpu::Field(NV097_SET_COMBINER_ALPHA_ICW_B_MAP, mapB)
                    | gpu::Field(NV097_SET_COMBINER_ALPHA_ICW_C_ALPHA, 1) | gpu::Field(NV097_SET_COMBINER_ALPHA_ICW_D_ALPHA, 1));
}

// SDL's colour scale (render colour scale times the SDR white point) brightens RGB by up to 4: the vertex colours carry
// the scale divided by 1, 2 or 4, and the combiner stage shifts its colour output left by that much (it saturates at 1).
uint32_t ColorShiftOf(float colorScale)
{
    if (colorScale > 2.0f)
        return 2;
    if (colorScale > 1.0f)
        return 1;
    return 0;
}

float VertexColorScale(float colorScale)
{
    return std::min(colorScale, 4.0f) / static_cast<float>(1u << ColorShiftOf(colorScale));
}

void SetColorShift(RenderData *renderData, float colorScale)
{
    uint32_t shift = ColorShiftOf(colorScale);
    if (renderData->colorShift == shift)
        return;
    renderData->colorShift = shift;
    static constexpr uint32_t OPERATIONS[] = {NV097_SET_COMBINER_COLOR_OCW_OP_NOSHIFT, NV097_SET_COMBINER_COLOR_OCW_OP_SHIFTLEFTBY1,
                                              NV097_SET_COMBINER_COLOR_OCW_OP_SHIFTLEFTBY2};
    push.Method(NV097_SET_COMBINER_COLOR_OCW,
                gpu::Field(NV097_SET_COMBINER_COLOR_OCW_AB_DST, 0x4) | gpu::Field(NV097_SET_COMBINER_COLOR_OCW_OP, OPERATIONS[shift]));
}

// The NV2A samples YUY2 and UYVY textures as raw Y, Cb and Cr unless CONTROL0 asks it to convert them,
// a setting for the whole draw that converts every texture stage: on for draws of such a texture, off for every other
// draw. The other CONTROL0 settings are what gpu::SetRenderTarget leaves. GPU calls outside the renderer also write
// CONTROL0 (with the conversion off), so only "off" is remembered: "on" is sent for every such draw.
void SetYCbCrConversion(RenderData *renderData, bool convert)
{
    if (!convert && renderData->convertingYCbCr == false)
        return;
    renderData->convertingYCbCr = convert;
    push.SetControl0(true, false, true, true, convert);
}

uint32_t ColorChannel(float value)
{
    return static_cast<uint32_t>(static_cast<int>(SDL_clamp(value, 0.0f, 255.0f) + 0.5f));
}

// An SDL colour as the RGBA bytes the vertex arrays take (red in the lowest byte), its RGB scaled by colorScale.
uint32_t PackColor(const SDL_FColor &color, float colorScale)
{
    return ColorChannel(color.r * colorScale) | (ColorChannel(color.g * colorScale) << 8) | (ColorChannel(color.b * colorScale) << 16)
           | (ColorChannel(color.a * 255.0f) << 24);
}

bool SameColorBits(const SDL_FColor &first, const SDL_FColor &second)
{
    return memcmp(&first, &second, sizeof(SDL_FColor)) == 0;
}

// --- Queueing (SDL's commands into the vertex arena)

int VertexIndex(const void *indices, int indexBytes, int position)
{
    switch (indexBytes) {
    case 1:
        return static_cast<const uint8_t *>(indices)[position];
    case 2:
        return static_cast<const uint16_t *>(indices)[position];
    case 4:
        return static_cast<int>(static_cast<const uint32_t *>(indices)[position]);
    default:
        return position;
    }
}

// Whether indices position to position + 5 are SDL's quad pattern (0, 1, 2, 0, 2, 3) for vertex vertex.
bool IsQuadAt(const void *indices, int indexBytes, int position, int vertex)
{
    static constexpr int QUAD[6] = {0, 1, 2, 0, 2, 3};
    for (int corner = 0; corner < 6; corner++) {
        if (VertexIndex(indices, indexBytes, position + corner) != vertex + QUAD[corner])
            return false;
    }
    return true;
}

// Points go to the arena as positions at pixel centres; the records, or null when the arena is full.
PointVertex *QueuePointVertices(SDL_Renderer *renderer, SDL_RenderCommand *command, const SDL_FPoint *points, int count)
{
    RenderData *renderData = RenderDataOf(renderer);
    void *records = AllocateVertices(renderData, static_cast<size_t>(count), sizeof(PointVertex), &command->data.draw.first);
    if (records == nullptr)
        return nullptr;
    auto *vertices = static_cast<PointVertex *>(records);
    for (int index = 0; index < count; index++) {
        vertices[index].position[0] = points[index].x + PIXEL_CENTRE;
        vertices[index].position[1] = points[index].y + PIXEL_CENTRE;
    }
    command->data.draw.count = static_cast<size_t>(count);
    return vertices;
}

bool QueueDrawPoints(SDL_Renderer *renderer, SDL_RenderCommand *command, const SDL_FPoint *points, int count)
{
    if (QueuePointVertices(renderer, command, points, count) == nullptr)
        return SDL_OutOfMemory();
    return true;
}

// Lines go to the arena as a strip through the pixel centres. Lines are drawn by the diamond-exit rule: a pixel is drawn
// when the line leaves the diamond |x| + |y| < 1/2 around its centre, so each segment leaves out its last pixel, which
// the next segment starts with. As in SDL's own line drawing, the strip's last pixel is drawn too: the last point moves
// 3/4 of a pixel (in |x| + |y|) further along the last segment, out of its pixel's diamond in every direction and not out
// of the next one. (SDL's OpenGL renderer moves every point a quarter pixel along the line, which still leaves a
// diagonal line's last pixel out.)
bool QueueDrawLines(SDL_Renderer *renderer, SDL_RenderCommand *command, const SDL_FPoint *points, int count)
{
    constexpr float END_EXTENSION = 0.75f;
    PointVertex *vertices = QueuePointVertices(renderer, command, points, count);
    if (vertices == nullptr)
        return SDL_OutOfMemory();
    if (count < 2)
        return true;
    PointVertex *last = &vertices[count - 1];
    float deltaX = points[count - 1].x - points[count - 2].x;
    float deltaY = points[count - 1].y - points[count - 2].y;
    float distance = std::fabs(deltaX) + std::fabs(deltaY);
    // A last segment of no length (one pixel) moves along x.
    if (distance == 0.0f) {
        deltaX = 1.0f;
        distance = 1.0f;
    }
    last->position[0] += deltaX * END_EXTENSION / distance;
    last->position[1] += deltaY * END_EXTENSION / distance;
    return true;
}

// Geometry goes to the arena as coloured (and textured) vertices. SDL's quad batches (0, 1, 2, 0, 2, 3 for every four
// vertices) become hardware quads, four vertices each instead of six; bit 0 of the (4-byte aligned) address marks them.
bool QueueGeometry(SDL_Renderer *renderer, SDL_RenderCommand *command, SDL_Texture *texture, const float *positions, int positionStride,
                   const SDL_FColor *colors, int colorStride, const float *textureCoordinates, int coordinateStride, int vertexCount,
                   const void *indices, int indexCount, int indexBytes, float scaleX, float scaleY)
{
    RenderData *renderData = RenderDataOf(renderer);
    if (indices == nullptr)
        indexBytes = 0;
    bool quads = (indexBytes == 2 || indexBytes == 4) && vertexCount > 0 && (vertexCount & 3) == 0 && indexCount == (vertexCount / 4) * 6;
    for (int vertex = 0, index = 0; quads && vertex < vertexCount; vertex += 4, index += 6) {
        if (!IsQuadAt(indices, indexBytes, index, vertex))
            quads = false;
    }
    int count = quads ? vertexCount : (indices != nullptr ? indexCount : vertexCount);
    size_t recordBytes = texture != nullptr ? sizeof(TexturedVertex) : sizeof(ColorVertex);
    auto *records = static_cast<uint8_t *>(AllocateVertices(renderData, static_cast<size_t>(count), recordBytes, &command->data.draw.first));
    if (records == nullptr)
        return SDL_OutOfMemory();
    command->data.draw.count = static_cast<size_t>(count);
    if (quads) {
        command->data.draw.first |= 1u;
        indexBytes = 0;
    }

    // Colours repeat; a vertex with the same colour bits as the last one reuses its packed colour.
    float colorScale = VertexColorScale(command->data.draw.color_scale) * 255.0f;
    const SDL_FColor *lastColor = colors;
    uint32_t packedColor = PackColor(*colors, colorScale);
    const Texture *sampled = texture != nullptr ? TextureOf(texture) : nullptr;
    for (int index = 0; index < count; index++) {
        int vertex = indexBytes != 0 ? VertexIndex(indices, indexBytes, index) : index;
        auto *position = reinterpret_cast<const float *>(reinterpret_cast<const char *>(positions) + vertex * positionStride);
        if (colorStride != 0) {
            auto *color = reinterpret_cast<const SDL_FColor *>(reinterpret_cast<const char *>(colors) + vertex * colorStride);
            if (!SameColorBits(*color, *lastColor)) {
                lastColor = color;
                packedColor = PackColor(*color, colorScale);
            }
        }
        if (sampled == nullptr) {
            auto *out = reinterpret_cast<ColorVertex *>(records) + index;
            out->position[0] = position[0] * scaleX;
            out->position[1] = position[1] * scaleY;
            out->color = packedColor;
            continue;
        }
        auto *coordinates = reinterpret_cast<const float *>(reinterpret_cast<const char *>(textureCoordinates) + vertex * coordinateStride);
        auto *out = reinterpret_cast<TexturedVertex *>(records) + index;
        out->position[0] = position[0] * scaleX;
        out->position[1] = position[1] * scaleY;
        out->color = packedColor;
        out->textureCoordinates[0] = coordinates[0] * sampled->uScale;
        out->textureCoordinates[1] = coordinates[1] * sampled->vScale;
    }
    return true;
}

bool QueueNothing(SDL_Renderer *, SDL_RenderCommand *)
{
    return true;
}

// --- Running the command queue

// Points the vertex arrays at count records of layout from address, and returns the first record's index. Draws index
// at most 65535, and the arrays' base moves when a record is not reachable from the current one.
int BindVertices(RenderData *renderData, VertexLayout layout, uint32_t address, int count, uint32_t stride)
{
    using gpu::VertexAttribute;
    using gpu::VertexFormat;
    bool textured = layout == VertexLayout::TEXTURED || layout == VertexLayout::TEXTURED_TWO_STAGES;
    bool twoStages = layout == VertexLayout::TEXTURED_TWO_STAGES;
    if (renderData->vertexLayout != layout) {
        push.SetVertexArrayFormat(VertexAttribute::POSITION, VertexFormat::FLOAT, 2, stride);
        if (layout == VertexLayout::POINT)
            push.SetVertexArrayFormat(VertexAttribute::DIFFUSE, VertexFormat::FLOAT, 0, 0);
        else
            push.SetVertexArrayFormat(VertexAttribute::DIFFUSE, VertexFormat::UNSIGNED_BYTE_OGL, 4, stride);
        push.SetVertexArrayFormat(VertexAttribute::TEXTURE0, VertexFormat::FLOAT, textured ? 2 : 0, textured ? stride : 0)
            .SetVertexArrayFormat(VertexAttribute::TEXTURE1, VertexFormat::FLOAT, twoStages ? 2 : 0, twoStages ? stride : 0);
        renderData->vertexLayout = layout;
        renderData->vertexBase = 0;
    }
    uint32_t base = renderData->vertexBase;
    bool reachable = base != 0 && address >= base && (address - base) % stride == 0 && (address - base) / stride + static_cast<uint32_t>(count) <= 65535u;
    if (!reachable) {
        base = address;
        push.SetVertexArrayOffset(VertexAttribute::POSITION, base);
        if (layout != VertexLayout::POINT)
            push.SetVertexArrayOffset(VertexAttribute::DIFFUSE, base + offsetof(ColorVertex, color));
        if (textured)
            push.SetVertexArrayOffset(VertexAttribute::TEXTURE0, base + offsetof(TexturedVertex, textureCoordinates));
        if (twoStages)
            push.SetVertexArrayOffset(VertexAttribute::TEXTURE1, base + offsetof(TexturedVertex, textureCoordinates));
        renderData->vertexBase = base;
    }
    // Both vertex caches are dropped before every draw: the cache is keyed by index, and entries left from before a
    // render-target switch, a layout change or a base move were reused for new geometry on hardware (a quad's corner flung
    // across the screen for a frame).
    push.Method(INVALIDATE_VERTEX_CACHE_FILE, 0).Method(INVALIDATE_VERTEX_FILE, 0);
    return static_cast<int>((address - base) / stride);
}

// Draws count vertices from start: up to 32 DRAW_ARRAYS batches per method (255 vertices for triangles, so a batch
// holds whole ones; 256 otherwise), a new block when the current one is full.
void DrawVertexArrays(uint32_t **blockStart, gpu::Primitive primitive, int start, int count)
{
    const int batchVertices = primitive == gpu::Primitive::TRIANGLES ? 255 : 256;
    push.Begin(primitive);
    while (count > 0) {
        if (push.Cursor() - *blockStart > BLOCK_KICK_WORDS) {
            gpu::EndPush(push);
            push = gpu::BeginPush();
            *blockStart = push.Cursor();
        }
        int batches = std::min((count + batchVertices - 1) / batchVertices, 32);
        push.Header(gpu::SameMethod(NV097_DRAW_ARRAYS), static_cast<uint32_t>(batches));
        for (int batch = 0; batch < batches; batch++) {
            int vertices = std::min(count, batchVertices);
            push.Word(gpu::Field(NV097_DRAW_ARRAYS_COUNT, vertices - 1) | gpu::Field(NV097_DRAW_ARRAYS_START_INDEX, start));
            start += vertices;
            count -= vertices;
        }
    }
    push.End();
}

// Clears the whole target to color, in the target's surface format, then restores the scissor.
void Clear(RenderData *renderData, const SDL_FColor &color, float colorScale)
{
    uint32_t red = ColorChannel(color.r * colorScale * 255.0f);
    uint32_t green = ColorChannel(color.g * colorScale * 255.0f);
    uint32_t blue = ColorChannel(color.b * colorScale * 255.0f);
    uint32_t alpha = ColorChannel(color.a * 255.0f);
    uint32_t clearColor;
    if (renderData->surfaceFormat == NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5)
        clearColor = ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3);
    else if (renderData->surfaceFormat == NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5)
        clearColor = ((alpha >> 7) << 15) | ((red >> 3) << 10) | ((green >> 3) << 5) | (blue >> 3);
    else
        clearColor = (alpha << 24) | (red << 16) | (green << 8) | blue;
    // A clear writes the channels the colour mask lets through: all of them, whatever the last draw's pass wrote.
    if (!renderData->blendState || renderData->blendState->colorMask != ALL_CHANNELS)
        SetBlendState(renderData, BlendStateOf(SDL_BLENDMODE_NONE, BlendPass::ALL_CHANNELS));
    int width;
    int height;
    GetTargetSize(renderData, &width, &height);
    PushScissor(0, 0, width, height);
    push.Method(NV097_SET_CLEAR_RECT_HORIZONTAL, static_cast<uint32_t>(width - 1) << 16)
        .Method(NV097_SET_CLEAR_RECT_VERTICAL, static_cast<uint32_t>(height - 1) << 16)
        .SetColorClearValue(clearColor)
        .ClearSurface(gpu::CLEAR_COLOR);
    PushCurrentScissor(renderData);
}

// The pitch the GPU is given for a texture: a swizzled texture's rows have no pitch and the GPU ignores the field, but
// the NV2A still rejects one that is not a multiple of 64 bytes, so it gets the smallest such value.
uint32_t SampledPitch(const Texture &texture)
{
    constexpr uint32_t PITCH_ALIGNMENT = 64;
    uint32_t pitch = static_cast<uint32_t>(texture.pitch);
    return (pitch + PITCH_ALIGNMENT - 1) & ~(PITCH_ALIGNMENT - 1);
}

// Binds texture (and its palette) to stage when they changed, and sets its filter and addressing when they changed. Only
// swizzled textures that are not padded wrap in hardware; the others clamp.
void BindTexture(RenderData *renderData, uint32_t stage, Texture *texture, SDL_Texture *sdlTexture, const SDL_RenderCommand &command,
                 gpu::TextureFilter filter)
{
    using gpu::TextureAddress;
    bool wraps = texture->swizzled && texture->width == texture->dataWidth && texture->height == texture->dataHeight;
    bool clampU = !wraps || command.data.draw.texture_address_mode_u == SDL_TEXTURE_ADDRESS_CLAMP;
    bool clampV = !wraps || command.data.draw.texture_address_mode_v == SDL_TEXTURE_ADDRESS_CLAMP;
    TextureAddress addressU = clampU ? TextureAddress::CLAMP_TO_EDGE : TextureAddress::WRAP;
    TextureAddress addressV = clampV ? TextureAddress::CLAMP_TO_EDGE : TextureAddress::WRAP;
    if (renderData->activeTextures[stage] != texture) {
        uint32_t log2Width = texture->swizzled ? static_cast<uint32_t>(__builtin_ctz(static_cast<unsigned>(texture->dataWidth))) : 0;
        uint32_t log2Height = texture->swizzled ? static_cast<uint32_t>(__builtin_ctz(static_cast<unsigned>(texture->dataHeight))) : 0;
        push.SetTextureOffset(stage, texture->texels.physicalAddress)
            .SetTextureFormat(stage, 2, false, gpu::BorderSource::COLOR, 2, texture->format, 1, log2Width, log2Height, 0)
            .SetTextureControl0(stage, true, 0, 0)
            .SetTexturePitch(stage, SampledPitch(*texture))
            .SetTextureImageRectangle(stage, static_cast<uint32_t>(texture->width), static_cast<uint32_t>(texture->height));
        // The texture's cached sampling state now belongs to this stage.
        ForgetTexture(renderData, texture);
        renderData->activeTextures[stage] = texture;
        renderData->activePalette = nullptr;
        texture->filter.reset();
        texture->addressU.reset();
        texture->addressV.reset();
    }
    if (texture->paletted && sdlTexture->palette != nullptr && sdlTexture->palette->internal != nullptr) {
        auto *palette = static_cast<Palette *>(sdlTexture->palette->internal);
        UseInBatch(renderData, &palette->colors.fence, &palette->lastBatch);
        if (renderData->activePalette != palette) {
            push.SetTexturePalette(stage, 1, gpu::PaletteLength::ENTRIES_256, palette->colors.physicalAddress);
            renderData->activePalette = palette;
        }
    }
    if (texture->filter != filter) {
        push.SetTextureFilter(stage, 0, gpu::ConvolutionKernel::GAUSSIAN_3, filter, filter, false, false, false, false);
        texture->filter = filter;
    }
    if (texture->addressU != addressU || texture->addressV != addressV) {
        push.SetTextureAddress(stage, addressU, false, addressV, false, TextureAddress::CLAMP_TO_EDGE, false, false);
        texture->addressU = addressU;
        texture->addressV = addressV;
    }
}

// The pixel-art correction for a screen pixel box texels wide: stage 1 samples at the texel coordinate s plus this, where
// phase is the fraction of s - box / 2 (SDL's pixel-art shader samples at floor + 0.5 + smoothstep(1 - box, 1, phase)).
float PixelArtCorrection(float phase, float box)
{
    float ramp = SDL_clamp((phase - (1.0f - box)) / box, 0.0f, 1.0f);
    float smoothRamp = ramp * ramp * (3.0f - 2.0f * ramp);
    return 0.5f + smoothRamp - phase - 0.5f * box;
}

float PixelArtBox(int key)
{
    return std::exp2(static_cast<float>(key) / PIXEL_ART_STEPS_PER_OCTAVE);
}

// The pixel-art table's key for a pixel size: its log2 in steps, at most 0 (a pixel of a texel or more).
int PixelArtKey(float box)
{
    constexpr int SMALLEST = -6 * static_cast<int>(PIXEL_ART_STEPS_PER_OCTAVE);
    if (box >= 1.0f)
        return 0;
    return std::max(SMALLEST, static_cast<int>(std::lround(std::log2(std::max(box, 1e-5f)) * PIXEL_ART_STEPS_PER_OCTAVE)));
}

// The table for pixel sizes keyX and keyY: one made before, or the least recently used one made again (its old memory
// is freed once the GPU is done with it). Blue holds the correction along x, green along y.
PixelArtTable *PixelArtTableFor(RenderData *renderData, int keyX, int keyY)
{
    renderData->pixelArtUses++;
    PixelArtTable *oldest = &renderData->pixelArtTables[0];
    for (PixelArtTable &table : renderData->pixelArtTables) {
        if (table.texels.memory != nullptr && table.keyX == keyX && table.keyY == keyY) {
            table.lastUse = renderData->pixelArtUses;
            return &table;
        }
        if (table.lastUse < oldest->lastUse)
            oldest = &table;
    }
    GpuBlock texels = AllocateBlock(PIXEL_ART_TABLE_SIZE * PIXEL_ART_TABLE_SIZE * sizeof(uint32_t), 64);
    if (texels.memory == nullptr)
        return nullptr;
    std::array<uint32_t, PIXEL_ART_TABLE_SIZE> correctionX{};
    std::array<uint32_t, PIXEL_ART_TABLE_SIZE> correctionY{};
    for (size_t index = 0; index < PIXEL_ART_TABLE_SIZE; index++) {
        float phase = (static_cast<float>(index) + 0.5f) / PIXEL_ART_TABLE_SIZE;
        auto encode = [phase](float box) {
            float correction = PixelArtCorrection(phase, box) + PIXEL_ART_CORRECTION_BIAS;
            return static_cast<uint32_t>(std::lround(SDL_clamp(correction, 0.0f, 1.0f) * 127.0f));
        };
        correctionX[index] = encode(PixelArtBox(keyX));
        correctionY[index] = encode(PixelArtBox(keyY));
    }
    std::vector<uint32_t> linear(PIXEL_ART_TABLE_SIZE * PIXEL_ART_TABLE_SIZE);
    for (size_t y = 0; y < PIXEL_ART_TABLE_SIZE; y++) {
        for (size_t x = 0; x < PIXEL_ART_TABLE_SIZE; x++)
            linear[y * PIXEL_ART_TABLE_SIZE + x] = (correctionY[y] << 8) | correctionX[x];
    }
    gpu::SwizzleRectangle(reinterpret_cast<const uint8_t *>(linear.data()), PIXEL_ART_TABLE_SIZE, PIXEL_ART_TABLE_SIZE, texels.memory,
                          PIXEL_ART_TABLE_SIZE * sizeof(uint32_t), sizeof(uint32_t));
    FreeBlock(&oldest->texels);
    if (renderData->activePixelArtTable == oldest)
        renderData->activePixelArtTable = nullptr;
    oldest->texels = texels;
    oldest->keyX = keyX;
    oldest->keyY = keyY;
    oldest->lastUse = renderData->pixelArtUses;
    return oldest;
}

// The size of a screen pixel in texels along each axis (SDL's fwidth of the texel coordinate), from the draw's first
// triangle, which the CPU reads back from the arena.
void PixelSizeInTexels(const RenderData *renderData, uint32_t address, const Texture &texture, float *boxX, float *boxY)
{
    *boxX = 1.0f;
    *boxY = 1.0f;
    const uint8_t *records = nullptr;
    auto find = [&records, address](const GpuBlock &block) {
        if (address >= block.physicalAddress && address < block.physicalAddress + block.bytes)
            records = block.memory + (address - block.physicalAddress);
    };
    find(renderData->vertexBlock);
    for (const GpuBlock &retired : renderData->retiredVertexBlocks)
        find(retired);
    if (records == nullptr)
        return;
    std::array<TexturedVertex, 3> corners;
    memcpy(corners.data(), records, sizeof(corners));
    float texelsU = texture.swizzled ? static_cast<float>(texture.dataWidth) : 1.0f;
    float texelsV = texture.swizzled ? static_cast<float>(texture.dataHeight) : 1.0f;
    float x1 = corners[1].position[0] - corners[0].position[0];
    float y1 = corners[1].position[1] - corners[0].position[1];
    float x2 = corners[2].position[0] - corners[0].position[0];
    float y2 = corners[2].position[1] - corners[0].position[1];
    float determinant = x1 * y2 - x2 * y1;
    if (std::fabs(determinant) < 1e-6f)
        return;
    auto pixelWidth = [&corners, x1, y1, x2, y2, determinant](size_t axis, float texels) {
        float first = (corners[1].textureCoordinates[axis] - corners[0].textureCoordinates[axis]) * texels;
        float second = (corners[2].textureCoordinates[axis] - corners[0].textureCoordinates[axis]) * texels;
        float alongX = (first * y2 - second * y1) / determinant;
        float alongY = (x1 * second - x2 * first) / determinant;
        return std::fabs(alongX) + std::fabs(alongY);
    };
    *boxX = pixelWidth(0, texelsU);
    *boxY = pixelWidth(1, texelsV);
}

// Sets stage 0 to the pixel-art table for the draw's pixel size and stage 1 to texture; returns false when the draw
// does not magnify (plain linear filtering is then what SDL draws) or no table could be made.
bool BindPixelArt(RenderData *renderData, Texture *texture, SDL_Texture *sdlTexture, const SDL_RenderCommand &command, uint32_t address)
{
    float boxX;
    float boxY;
    PixelSizeInTexels(renderData, address, *texture, &boxX, &boxY);
    int keyX = PixelArtKey(boxX);
    int keyY = PixelArtKey(boxY);
    if (keyX == 0 && keyY == 0)
        return false;
    PixelArtTable *table = PixelArtTableFor(renderData, keyX, keyY);
    if (table == nullptr)
        return false;
    SetShading(renderData, Shading::PIXEL_ART);
    UseInBatch(renderData, &table->texels.fence, &table->lastBatch);
    if (renderData->activePixelArtTable != table) {
        constexpr uint32_t LOG2_SIZE = 6;
        static_assert(1 << LOG2_SIZE == PIXEL_ART_TABLE_SIZE);
        // The correction is read as signed (blue and green), so the GPU filters it as the offset it is.
        push.SetTextureOffset(0, table->texels.physicalAddress)
            .SetTextureFormat(0, 2, false, gpu::BorderSource::COLOR, 2, gpu::TextureFormat::A8R8G8B8_SWIZZLED, 1, LOG2_SIZE, LOG2_SIZE, 0)
            .SetTextureControl0(0, true, 0, 0)
            .SetTextureFilter(0, 0, gpu::ConvolutionKernel::GAUSSIAN_3, gpu::TextureFilter::LINEAR, gpu::TextureFilter::LINEAR, false, true, true, false)
            .SetTextureAddress(0, gpu::TextureAddress::WRAP, false, gpu::TextureAddress::WRAP, false, gpu::TextureAddress::WRAP, false, false);
        renderData->activePixelArtTable = table;
    }
    // Stage 0's coordinate: the texel coordinate less half a pixel, one table period per texel (each output row of the
    // texture matrix is the input times its four values). Stage 1's: the coordinate less the correction's bias; the bump
    // matrix turns the correction into stage 1's units (texels for linear textures, the whole texture for swizzled ones).
    float texelsU = texture->swizzled ? static_cast<float>(texture->dataWidth) : 1.0f;
    float texelsV = texture->swizzled ? static_cast<float>(texture->dataHeight) : 1.0f;
    const float tableMatrix[16] = {texelsU, 0.0f, 0.0f, -0.5f * PixelArtBox(keyX), 0.0f, texelsV, 0.0f, -0.5f * PixelArtBox(keyY),
                                   0.0f,    0.0f, 1.0f, 0.0f,                       0.0f, 0.0f,    0.0f, 1.0f};
    const float textureMatrix[16] = {1.0f, 0.0f, 0.0f, -PIXEL_ART_CORRECTION_BIAS / texelsU, 0.0f, 1.0f, 0.0f, -PIXEL_ART_CORRECTION_BIAS / texelsV,
                                     0.0f, 0.0f, 1.0f, 0.0f,                                 0.0f, 0.0f, 0.0f, 1.0f};
    // The bump matrix's methods take its entries in the order 00, 01, 11, 10.
    const float bump[4] = {1.0f / texelsU, 0.0f, 1.0f / texelsV, 0.0f};
    push.SetTextureMatrixEnabled(0, true)
        .SetTextureMatrix(0, tableMatrix)
        .SetTextureMatrixEnabled(1, true)
        .SetTextureMatrix(1, textureMatrix)
        .SetBumpMatrix(1, bump);
    BindTexture(renderData, 1, texture, sdlTexture, command, gpu::TextureFilter::LINEAR);
    return true;
}

void DrawGeometry(RenderData *renderData, const SDL_RenderCommand &command, uint32_t **blockStart)
{
    int count = static_cast<int>(command.data.draw.count);
    if (count <= 0 || renderData->scissorEmpty)
        return;
    SetColorShift(renderData, command.data.draw.color_scale);
    gpu::Primitive primitive = (command.data.draw.first & 1u) != 0 ? gpu::Primitive::QUADS : gpu::Primitive::TRIANGLES;
    auto address = static_cast<uint32_t>(command.data.draw.first & ~static_cast<size_t>(1));
    VertexLayout layout = VertexLayout::COLOR;
    if (command.data.draw.texture == nullptr) {
        SetShading(renderData, Shading::COLOR);
        SetYCbCrConversion(renderData, false);
    } else {
        Texture *texture = TextureOf(command.data.draw.texture);
        UseInBatch(renderData, &texture->texels.fence, &texture->lastBatch);
        SetYCbCrConversion(renderData, texture->sampledAsYCbCr);
        SDL_ScaleMode scaleMode = command.data.draw.texture_scale_mode;
        // Pixel art samples an RGB table in a second stage, which the YCbCr conversion would convert too: YUV textures
        // are drawn linearly filtered instead.
        bool pixelArt = scaleMode == SDL_SCALEMODE_PIXELART && !texture->sampledAsYCbCr;
        if (pixelArt && BindPixelArt(renderData, texture, command.data.draw.texture, command, address)) {
            layout = VertexLayout::TEXTURED_TWO_STAGES;
        } else {
            SetShading(renderData, Shading::TEXTURED);
            gpu::TextureFilter filter = scaleMode == SDL_SCALEMODE_NEAREST ? gpu::TextureFilter::NEAREST : gpu::TextureFilter::LINEAR;
            BindTexture(renderData, 0, texture, command.data.draw.texture, command, filter);
            layout = VertexLayout::TEXTURED;
        }
    }
    uint32_t stride = layout == VertexLayout::COLOR ? sizeof(ColorVertex) : sizeof(TexturedVertex);
    for (int done = 0; done < count; done += DRAW_PART_VERTICES) {
        int part = std::min(count - done, DRAW_PART_VERTICES);
        int start = BindVertices(renderData, layout, address + static_cast<uint32_t>(done) * stride, part, stride);
        DrawBlended(renderData, command.data.draw.blend, [blockStart, primitive, start, part] {
            DrawVertexArrays(blockStart, primitive, start, part);
        });
    }
}

// Points and line strips in one colour, which goes to the diffuse attribute directly.
void DrawPrimitives(RenderData *renderData, const SDL_RenderCommand &command, gpu::Primitive primitive, uint32_t **blockStart)
{
    int count = static_cast<int>(command.data.draw.count);
    int minimum = primitive == gpu::Primitive::LINE_STRIP ? 2 : 1;
    if (count < minimum || renderData->scissorEmpty)
        return;
    SetColorShift(renderData, command.data.draw.color_scale);
    SetShading(renderData, Shading::COLOR);
    SetYCbCrConversion(renderData, false);
    uint32_t color = PackColor(command.data.draw.color, VertexColorScale(command.data.draw.color_scale) * 255.0f);
    auto address = static_cast<uint32_t>(command.data.draw.first);
    // A long line strip goes on from the last vertex of the part before.
    int overlap = minimum - 1;
    for (int done = 0; done + overlap < count; done += DRAW_PART_VERTICES - overlap) {
        int part = std::min(count - done, DRAW_PART_VERTICES);
        int start = BindVertices(renderData, VertexLayout::POINT, address + static_cast<uint32_t>(done) * sizeof(PointVertex), part, sizeof(PointVertex));
        push.Method(NV097_SET_VERTEX_DATA4UB + static_cast<uint32_t>(gpu::VertexAttribute::DIFFUSE) * 4, color);
        DrawBlended(renderData, command.data.draw.blend, [blockStart, primitive, start, part] {
            DrawVertexArrays(blockStart, primitive, start, part);
        });
    }
}

// Forgets the state the renderer believes the engine holds, so the next draws send it again.
void InvalidateCachedState(SDL_Renderer *renderer)
{
    RenderData *renderData = RenderDataOf(renderer);
    renderData->activeTextures.fill(nullptr);
    renderData->activePalette = nullptr;
    renderData->activePixelArtTable = nullptr;
    renderData->vertexLayout = VertexLayout::UNKNOWN;
    renderData->vertexBase = 0;
    renderData->blendState.reset();
    renderData->shading.reset();
    renderData->colorShift.reset();
    renderData->convertingYCbCr.reset();
    renderData->viewportDirty = true;
}

// Merges the point commands after command that continue it (same blend and colour, next in the arena).
SDL_RenderCommand *MergePoints(SDL_RenderCommand *command)
{
    SDL_RenderCommand *first = command;
    while (command->next != nullptr && command->next->command == SDL_RENDERCMD_DRAW_POINTS && command->next->data.draw.blend == first->data.draw.blend
           && command->next->data.draw.color_scale == first->data.draw.color_scale
           && SameColorBits(command->next->data.draw.color, first->data.draw.color)
           && command->next->data.draw.first == first->data.draw.first + first->data.draw.count * sizeof(PointVertex)) {
        first->data.draw.count += command->next->data.draw.count;
        command = command->next;
    }
    return command;
}

// Merges the geometry commands after command that continue it (same kind, texture and state, next in the arena); pixel-art
// draws are not merged, as each is sampled for its own scale.
SDL_RenderCommand *MergeGeometry(SDL_RenderCommand *command)
{
    SDL_RenderCommand *first = command;
    const auto &draw = first->data.draw;
    size_t recordBytes = draw.texture != nullptr ? sizeof(TexturedVertex) : sizeof(ColorVertex);
    size_t quadFlag = draw.first & 1u;
    size_t address = draw.first & ~static_cast<size_t>(1);
    while (command->next != nullptr && command->next->command == SDL_RENDERCMD_GEOMETRY) {
        const auto &next = command->next->data.draw;
        bool continues = draw.texture_scale_mode != SDL_SCALEMODE_PIXELART && (next.first & 1u) == quadFlag && next.texture == draw.texture
                         && next.blend == draw.blend
                         && next.color_scale == draw.color_scale && next.texture_scale_mode == draw.texture_scale_mode
                         && next.texture_address_mode_u == draw.texture_address_mode_u && next.texture_address_mode_v == draw.texture_address_mode_v
                         && (next.first & ~static_cast<size_t>(1)) == address + draw.count * recordBytes;
        if (!continues)
            break;
        first->data.draw.count += next.count;
        command = command->next;
    }
    return command;
}

void SendAllState(RenderData *renderData);

bool RunCommandQueue(SDL_Renderer *renderer, SDL_RenderCommand *command, void *, size_t)
{
    RenderData *renderData = RenderDataOf(renderer);
    if (gpu::ClaimState(STATE_OWNER))
        SendAllState(renderData);
    renderData->batch++;
    if (renderData->activeRenderTarget != nullptr)
        UseInBatch(renderData, &renderData->activeRenderTarget->texels.fence, &renderData->activeRenderTarget->lastBatch);
    push = gpu::BeginPush();
    uint32_t *blockStart = push.Cursor();
    for (; command != nullptr; command = command->next) {
        if (push.Cursor() - blockStart > BLOCK_KICK_WORDS) {
            gpu::EndPush(push);
            push = gpu::BeginPush();
            blockStart = push.Cursor();
        }
        switch (command->command) {
        case SDL_RENDERCMD_SETVIEWPORT:
            SetViewport(renderData, command->data.viewport.rect);
            break;
        case SDL_RENDERCMD_SETCLIPRECT:
            SetClipRectangle(renderData, command->data.cliprect.enabled, command->data.cliprect.rect);
            break;
        case SDL_RENDERCMD_CLEAR:
            Clear(renderData, command->data.color.color, command->data.color.color_scale);
            break;
        case SDL_RENDERCMD_DRAW_POINTS: {
            SDL_RenderCommand *first = command;
            command = MergePoints(command);
            DrawPrimitives(renderData, *first, gpu::Primitive::POINTS, &blockStart);
            break;
        }
        case SDL_RENDERCMD_DRAW_LINES:
            DrawPrimitives(renderData, *command, gpu::Primitive::LINE_STRIP, &blockStart);
            break;
        case SDL_RENDERCMD_GEOMETRY: {
            SDL_RenderCommand *first = command;
            command = MergeGeometry(command);
            DrawGeometry(renderData, *first, &blockStart);
            break;
        }
        default:
            break;
        }
    }
    gpu::EndPush(push);
    FenceBatch(renderData);
    return true;
}

// --- Render targets, read-back and presenting

// The back buffer (no texture) or a texture as the render target, with its own viewport and no clipping.
bool SetRenderTarget(SDL_Renderer *renderer, SDL_Texture *texture)
{
    RenderData *renderData = RenderDataOf(renderer);
    Texture *target = texture != nullptr ? TextureOf(texture) : nullptr;
    if (gpu::ClaimState(STATE_OWNER))
        SendAllState(renderData);
    if (renderData->activeRenderTarget == target)
        return true;
    renderData->activeRenderTarget = target;
    PushRenderTarget(renderData);
    return true;
}

// Waits for the GPU, then copies rectangle of the render target (or the back buffer) into a new surface. The back
// buffer reads back opaque, as the screen shows it: its alpha is not kept (see NeedsAlphaPass).
SDL_Surface *RenderReadPixels(SDL_Renderer *renderer, const SDL_Rect *rectangle)
{
    RenderData *renderData = RenderDataOf(renderer);
    const Texture *target = renderData->activeRenderTarget;
    if (!gpu::WaitForFence(gpu::InsertFence(), FENCE_WAIT_MILLISECONDS)) {
        SDL_SetError("[XODK renderer] The GPU did not finish drawing in time");
        return nullptr;
    }
    video::FlushFramebuffer();

    SDL_PixelFormat sourceFormat;
    int sourcePitch;
    int sourceBytesPerPixel;
    const uint8_t *source;
    if (target != nullptr) {
        sourceFormat = renderer->target->format;
        sourcePitch = target->pitch;
        sourceBytesPerPixel = target->bytesPerPixel;
        source = target->texels.memory;
    } else {
        int bitsPerPixel = video::GetMode().bitsPerPixel;
        if (bitsPerPixel == 15)
            sourceFormat = SDL_PIXELFORMAT_XRGB1555;
        else if (bitsPerPixel == 16)
            sourceFormat = SDL_PIXELFORMAT_RGB565;
        else
            sourceFormat = SDL_PIXELFORMAT_XRGB8888;
        sourcePitch = static_cast<int>(gpu::GetFramebufferPitch());
        sourceBytesPerPixel = (bitsPerPixel + 7) / 8;
        source = reinterpret_cast<const uint8_t *>(gpu::GetBackBuffer());
    }
    SDL_Surface *surface = SDL_CreateSurface(rectangle->w, rectangle->h, sourceFormat);
    if (surface == nullptr)
        return nullptr;
    SDL_ConvertPixels(rectangle->w, rectangle->h, sourceFormat, &source[rectangle->y * sourcePitch + rectangle->x * sourceBytesPerPixel],
                      sourcePitch, surface->format, surface->pixels, surface->pitch);
    return surface;
}

// Whether two framebuffer pointers name the same memory (cached and uncached views differ in the top bits).
bool SameBuffer(const uint32_t *first, const uint32_t *second)
{
    return (reinterpret_cast<uintptr_t>(first) & 0x03FFFFFF) == (reinterpret_cast<uintptr_t>(second) & 0x03FFFFFF);
}

// Waits for vertical blanks (at most MAXIMUM_FLIP_WAIT) while condition holds.
template <typename Condition>
void WaitForBlanksWhile(Condition condition)
{
    for (int wait = 0; wait < MAXIMUM_FLIP_WAIT && condition(); wait++)
        gpu::WaitForVerticalBlank();
}

// --- The frame overlay (src/engines/sdl3/video/sdl_video.h)

// Copies the overlay's image into its texture when it changed: into new memory when the GPU may still read the old
// (freed once it is done), so the CPU never waits for a frame. False when the image's format has no texture format or
// there is no memory.
bool LoadOverlay(RenderData *renderData, int layer, const FrameOverlay &frameOverlay)
{
    Texture &overlay = renderData->overlays[static_cast<size_t>(layer)];
    std::optional<uint32_t> &overlayGeneration = renderData->overlayGenerations[static_cast<size_t>(layer)];
    const SDL_Surface *image = frameOverlay.image;
    if (overlayGeneration == frameOverlay.generation && overlay.width == image->w && overlay.height == image->h)
        return overlay.texels.memory != nullptr;
    std::optional<gpu::TextureFormat> format = TextureFormatOf(image->format, false);
    if (!format)
        return false;
    int bytesPerPixel = SDL_BYTESPERPIXEL(image->format);
    // Rows aligned to 64 bytes, as for render targets.
    int pitch = (image->w * bytesPerPixel + 63) & ~63;
    size_t bytes = static_cast<size_t>(pitch) * static_cast<size_t>(image->h);
    bool busy = overlay.texels.fence != 0 && !gpu::HasPassed(overlay.texels.fence);
    if (overlay.texels.memory == nullptr || overlay.texels.bytes != bytes || busy) {
        FreeBlock(&overlay.texels);
        overlay.texels = AllocateBlock(bytes, 64);
        if (overlay.texels.memory == nullptr) {
            overlayGeneration.reset();
            return false;
        }
    }
    ForgetTexture(renderData, &overlay);
    overlay.format = *format;
    overlay.bytesPerPixel = bytesPerPixel;
    overlay.width = image->w;
    overlay.height = image->h;
    overlay.dataWidth = pitch / bytesPerPixel;
    overlay.dataHeight = image->h;
    overlay.pitch = pitch;
    overlay.uScale = static_cast<float>(image->w);
    overlay.vScale = static_cast<float>(image->h);
    SDL_ConvertPixels(image->w, image->h, image->format, image->pixels, image->pitch, image->format, overlay.texels.memory, pitch);
    overlayGeneration = frameOverlay.generation;
    return true;
}

// Draws a layer of the video driver's frame overlay into the back buffer, after the title's drawing and before the
// frame is queued, as one opaque textured quad through the renderer's own state (so its cached state stays true and
// the title's next draws send their viewport and clip rectangle again). Nothing is sent when the layer shows nothing.
void DrawFrameOverlayLayer(RenderData *renderData, int layer)
{
    auto screenWidth = static_cast<int>(gpu::GetFramebufferWidth());
    auto screenHeight = static_cast<int>(gpu::GetFramebufferHeight());
    FrameOverlay frameOverlay;
    if (!GetFrameOverlay(layer, screenWidth, screenHeight, &frameOverlay) || !LoadOverlay(renderData, layer, frameOverlay))
        return;
    if (gpu::ClaimState(STATE_OWNER))
        SendAllState(renderData);
    if (renderData->activeRenderTarget != nullptr) {
        renderData->activeRenderTarget = nullptr;
        PushRenderTarget(renderData);
    }
    renderData->batch++;
    Texture &overlay = renderData->overlays[static_cast<size_t>(layer)];
    UseInBatch(renderData, &overlay.texels.fence, &overlay.lastBatch);

    size_t address = 0;
    auto *vertices = static_cast<TexturedVertex *>(AllocateVertices(renderData, 4, sizeof(TexturedVertex), &address));
    if (vertices == nullptr) {
        renderData->batchFences.clear();
        return;
    }
    auto left = static_cast<float>(frameOverlay.position.x);
    auto top = static_cast<float>(frameOverlay.position.y);
    float right = left + static_cast<float>(overlay.width);
    float bottom = top + static_cast<float>(overlay.height);
    constexpr uint32_t WHITE = 0xFFFFFFFF;
    vertices[0] = TexturedVertex{{left, top}, WHITE, {0.0f, 0.0f}};
    vertices[1] = TexturedVertex{{right, top}, WHITE, {overlay.uScale, 0.0f}};
    vertices[2] = TexturedVertex{{right, bottom}, WHITE, {overlay.uScale, overlay.vScale}};
    vertices[3] = TexturedVertex{{left, bottom}, WHITE, {0.0f, overlay.vScale}};

    push = gpu::BeginPush();
    uint32_t *blockStart = push.Cursor();
    push.SetViewportOffset(0.0f, 0.0f, 0.0f, 0.0f);
    PushScissor(0, 0, screenWidth, screenHeight);
    SetBlendState(renderData, BlendStateOf(SDL_BLENDMODE_NONE, BlendPass::ALL_CHANNELS));
    SetColorShift(renderData, 1.0f);
    SetShading(renderData, Shading::TEXTURED);
    SetYCbCrConversion(renderData, false);
    SDL_RenderCommand command{};
    command.data.draw.texture_address_mode_u = SDL_TEXTURE_ADDRESS_CLAMP;
    command.data.draw.texture_address_mode_v = SDL_TEXTURE_ADDRESS_CLAMP;
    BindTexture(renderData, 0, &overlay, nullptr, command, gpu::TextureFilter::NEAREST);
    int start = BindVertices(renderData, VertexLayout::TEXTURED, static_cast<uint32_t>(address), 4, sizeof(TexturedVertex));
    DrawVertexArrays(&blockStart, gpu::Primitive::QUADS, start, 4);
    gpu::EndPush(push);
    FenceBatch(renderData);
    // The title's viewport and scissor are sent again before its next draw.
    renderData->viewportDirty = true;
}

// Draws every layer of the frame overlay, the keyboard first.
void DrawFrameOverlay(RenderData *renderData)
{
    for (int layer = 0; layer < FRAME_OVERLAY_LAYERS; layer++)
        DrawFrameOverlayLayer(renderData, layer);
}

// Queues the frame to be shown at a vertical blank; it never tears. Swap interval 0 waits only while every back buffer is
// queued or the next one is still on screen; 1 also waits until the frame is on screen; N waits for N blanks since the
// last frame was shown. The target returns to the next back buffer.
bool RenderPresent(SDL_Renderer *renderer)
{
    RenderData *renderData = RenderDataOf(renderer);
    if (renderData->correctReportedVSync) {
        SDL_SetNumberProperty(SDL_GetRendererProperties(renderer), SDL_PROP_RENDERER_VSYNC_NUMBER, 1);
        renderData->correctReportedVSync = false;
    }
#if XODK_SDL_RENDER_SHOW_FPS
    static_cast<void>(gpu::WaitForFence(gpu::InsertFence(), FENCE_WAIT_MILLISECONDS));
    ShowFrameRate();
#endif
    DrawFrameOverlay(renderData);
    auto interval = static_cast<uint32_t>(renderData->swapInterval);
    if (interval >= 2) {
        // The frame shows at the blank after the one waited for here.
        for (uint32_t wait = 0; wait < interval && gpu::GetVerticalBlankCount() - renderData->lastShownBlank < interval - 1; wait++)
            gpu::WaitForVerticalBlank();
    }
    uint32_t *presented = gpu::GetBackBuffer();
    profile::BeginWait("swap");
    WaitForBlanksWhile([] {
        return !gpu::detail::FinishEngineFrame();
    });
    // The new back buffer may still be on screen while the frame before this one waits for its blank. With one colour
    // buffer it always is: FinishFrame waited for the blank.
    WaitForBlanksWhile([] {
        return gpu::GetFramebufferCount() > 1 && SameBuffer(gpu::GetFrontBuffer(), gpu::GetBackBuffer());
    });
    if (interval >= 1) {
        WaitForBlanksWhile([presented] {
            return !SameBuffer(gpu::GetFrontBuffer(), presented);
        });
    }
    renderData->lastShownBlank = gpu::GetVerticalBlankCount();
    profile::EndWait("swap");
    profile::EndFrame();

    // FinishFrame targeted the next back buffer.
    renderData->activeRenderTarget = nullptr;
    renderData->surfaceFormat = gpu::GetColorFormat();
    renderData->viewportDirty = true;
#if XODK_SDL_RENDER_SHOW_FPS
    push = gpu::BeginPush();
    PushCurrentScissor(renderData);
    gpu::EndPush(push);
#endif
    StartFrameTiming();
    return true;
}

// 0: no wait for a vertical blank; N: N blanks between frames; adaptive: 1 (a late frame waits rather than tears), and
// SDL's reported setting becomes 1 at the next present.
bool SetVSync(SDL_Renderer *renderer, const int vsync)
{
    RenderData *renderData = RenderDataOf(renderer);
    if (vsync < SDL_RENDERER_VSYNC_ADAPTIVE || vsync > MAXIMUM_SWAP_INTERVAL)
        return SDL_Unsupported();
    renderData->swapInterval = vsync == SDL_RENDERER_VSYNC_ADAPTIVE ? 1 : vsync;
    renderData->correctReportedVSync = vsync == SDL_RENDERER_VSYNC_ADAPTIVE;
    return true;
}

void DestroyRenderer(SDL_Renderer *renderer)
{
    RenderData *renderData = RenderDataOf(renderer);
    if (renderData != nullptr) {
        static_cast<void>(gpu::WaitForFence(gpu::InsertFence(), FENCE_WAIT_MILLISECONDS));
        FreeVertexArena(renderData);
        for (Texture &overlay : renderData->overlays)
            FreeBlock(&overlay.texels);
        SetRendererDrawsFrameOverlay(false);
        for (PixelArtTable &table : renderData->pixelArtTables)
            FreeBlock(&table.texels);
        gpu::InvalidateState();
        gpu::Release();
        delete renderData;
    }
    renderer->internal = nullptr;
}

// --- The renderer's state

// The fixed-function state the renderer draws with: identity matrices (cglm's), texture generation off, no depth,
// stencil, alpha test, fog, lighting or culling, only texture stage 0, filled polygons, and the vertex arrays cleared.
void SetInitialState(RenderData *renderData)
{
    mat4 identity = GLM_MAT4_IDENTITY_INIT;
    const float *identityMatrix = identity[0];
    push = gpu::BeginPush();
    InitializeCombiners();
    renderData->shading.reset();
    renderData->colorShift.reset();
    renderData->convertingYCbCr.reset();
    SetShading(renderData, Shading::COLOR);
    SetColorShift(renderData, 1.0f);
    push.SetBlendEnabled(false)
        .SetDepthTestEnabled(false)
        .SetDepthMask(false)
        .SetDepthFunction(gpu::CompareFunction::LESS_OR_EQUAL)
        .SetStencilTestEnabled(false)
        .SetAlphaTestEnabled(false)
        .SetFogEnabled(false)
        .SetSkinMode(gpu::SkinMode::OFF)
        .SetNormalizationEnabled(false)
        .SetLightingEnabled(false)
        .SetSpecularEnabled(false)
        .SetCullFaceEnabled(false)
        .SetFrontPolygonMode(gpu::PolygonMode::FILL)
        .SetBackPolygonMode(gpu::PolygonMode::FILL)
        .SetColorMask(NV097_SET_COLOR_MASK_BLUE_WRITE_ENABLE | NV097_SET_COLOR_MASK_GREEN_WRITE_ENABLE | NV097_SET_COLOR_MASK_RED_WRITE_ENABLE
                      | NV097_SET_COLOR_MASK_ALPHA_WRITE_ENABLE)
        .Method(NV097_SET_LOGIC_OP_ENABLE, 0)
        .Method(NV097_SET_POINT_PARAMS_ENABLE, 0)
        .Method(NV097_SET_POINT_SMOOTH_ENABLE, 0)
        .Method(NV097_SET_LINE_SMOOTH_ENABLE, 0)
        .Method(NV097_SET_POLY_SMOOTH_ENABLE, 0)
        .Method(NV097_SET_POLY_OFFSET_FILL_ENABLE, 0)
        .SetClearRectangleVertical(0, gpu::GetFramebufferHeight())
        .SetClearRectangleHorizontal(0, gpu::GetFramebufferWidth());
    gpu::EndPush(push);

    for (uint32_t stage = 0; stage < gpu::TEXTURE_STAGES; stage++) {
        push = gpu::BeginPush();
        for (gpu::TextureCoordinate coordinate : {gpu::TextureCoordinate::S, gpu::TextureCoordinate::T, gpu::TextureCoordinate::R, gpu::TextureCoordinate::Q})
            push.SetTextureGeneration(stage, coordinate, gpu::TextureGeneration::DISABLE);
        push.SetTextureMatrixEnabled(stage, false).SetTextureMatrix(stage, identityMatrix);
        if (stage != 0)
            push.SetTextureControl0(stage, false, 0, 0);
        gpu::EndPush(push);
    }
    for (uint32_t weight = 0; weight < gpu::MODEL_VIEW_MATRICES; weight++) {
        push = gpu::BeginPush();
        push.SetModelViewMatrix(weight, identityMatrix).SetInverseModelViewMatrix(weight, identityMatrix);
        gpu::EndPush(push);
    }

    constexpr uint32_t VERTEX_ATTRIBUTES = 16;
    push = gpu::BeginPush();
    for (uint32_t attribute = 0; attribute < VERTEX_ATTRIBUTES; attribute++) {
        push.SetVertexArrayFormat(static_cast<gpu::VertexAttribute>(attribute), gpu::VertexFormat::FLOAT, 0, 0)
            .SetVertexArrayOffset(static_cast<gpu::VertexAttribute>(attribute), 0);
    }
    push.SetTransformMode(gpu::TransformMode::FIXED, gpu::TransformRange::PRIVATE)
        .SetProjectionMatrix(identityMatrix)
        .SetCompositeMatrix(identityMatrix)
        .SetViewportOffset(0.0f, 0.0f, 0.0f, 0.0f)
        .SetViewportScale(1.0f, 1.0f, 1.0f, 1.0f);
    gpu::EndPush(push);
}

// Sends all of the renderer's state, after another client (a title's own xodk::graphics drawing, OpenGL ES) has used
// the 3D engine: the fixed-function state, the render target, viewport and scissor; the rest is sent again by the next
// draws.
void SendAllState(RenderData *renderData)
{
    SetInitialState(renderData);
    renderData->activeTextures.fill(nullptr);
    renderData->activePalette = nullptr;
    renderData->activePixelArtTable = nullptr;
    renderData->vertexLayout = VertexLayout::UNKNOWN;
    renderData->vertexBase = 0;
    renderData->blendState.reset();
    SDL_Rect viewport = renderData->viewport;
    SDL_Rect clipRectangle = renderData->clipRectangle;
    bool clipRectangleEnabled = renderData->clipRectangleEnabled;
    PushRenderTarget(renderData);
    push = gpu::BeginPush();
    SetViewport(renderData, viewport);
    SetClipRectangle(renderData, clipRectangleEnabled, clipRectangle);
    gpu::EndPush(push);
}

uint32_t ColorFormatOfVideoMode()
{
    switch (video::GetMode().bitsPerPixel) {
    case 16:
        return NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5;
    case 15:
        return NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5;
    default:
        return NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8;
    }
}

// Sets the framebuffers the GPU starts with from the hints, or the defaults for the mode, when the renderer is the first
// to start the GPU (another client that started it chose them).
void SetFramebufferOptions()
{
    bool highDefinitionInterlaced = video::GetMode().height == HIGH_DEFINITION_INTERLACED_HEIGHT;
    int count = highDefinitionInterlaced ? HIGH_DEFINITION_INTERLACED_FRAMEBUFFERS : DEFAULT_FRAMEBUFFERS;
    bool depthBuffer = false;
    const char *countHint = SDL_GetHint(FRAMEBUFFERS_HINT);
    if (countHint != nullptr) {
        int hinted = SDL_atoi(countHint);
        if (hinted >= 1 && hinted <= DEFAULT_FRAMEBUFFERS)
            count = hinted;
        else
            SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "[XODK renderer] %s=\"%s\" is not 1, 2 or 3", FRAMEBUFFERS_HINT, countHint);
    }
    depthBuffer = SDL_GetHintBoolean(DEPTH_BUFFER_HINT, depthBuffer);
    static_cast<void>(gpu::SetFramebufferCount(count));
    static_cast<void>(gpu::SetDepthBufferEnabled(depthBuffer));
}

// The renderer draws in sRGB only, as the other console renderers (no float targets for linear colour); SDL then tries
// its next renderer, or SDL_CreateRenderer fails.
bool CreateRenderer(SDL_Renderer *renderer, SDL_Window *window, SDL_PropertiesID properties)
{
    SDL_SetupRendererColorspace(renderer, properties);
    if (renderer->output_colorspace != SDL_COLORSPACE_SRGB)
        return SDL_SetError("[XODK renderer] Unsupported output colour space (sRGB only)");
    auto *renderData = new (std::nothrow) RenderData{};
    if (renderData == nullptr)
        return SDL_OutOfMemory();
    renderer->internal = renderData;

    // The GPU is shared (OpenGL ES or the title may use it too); the first client to acquire it starts it.
    gpu::SetColorFormat(ColorFormatOfVideoMode());
    SetFramebufferOptions();
    gpu::InitializeResult started = gpu::Acquire();
    if (started != gpu::InitializeResult::SUCCESS) {
        delete renderData;
        renderer->internal = nullptr;
        return SDL_SetError("The GPU did not start: %s", gpu::DescribeInitializeResult(started));
    }
    // The picture on screen stays until the renderer's first frame (gpu::Initialize).
    video::SetOutputEnabled(true);
    static_cast<void>(gpu::ClaimState(STATE_OWNER));
    renderData->viewport = SDL_Rect{0, 0, static_cast<int>(gpu::GetFramebufferWidth()), static_cast<int>(gpu::GetFramebufferHeight())};
    renderData->clipRectangle = renderData->viewport;
    SendAllState(renderData);

    renderer->WindowEvent = WindowEvent;
    renderer->GetOutputSize = GetOutputSize;
    renderer->SupportsBlendMode = SupportsBlendMode;
    renderer->CreateTexture = CreateTexture;
    renderer->UpdateTexture = UpdateTexture;
    renderer->LockTexture = LockTexture;
    renderer->UnlockTexture = UnlockTexture;
    renderer->CreatePalette = CreatePalette;
    renderer->UpdatePalette = UpdatePalette;
    renderer->DestroyPalette = DestroyPalette;
    renderer->ChangeTexturePalette = ChangeTexturePalette;
    renderer->SetRenderTarget = SetRenderTarget;
    renderer->QueueSetViewport = QueueNothing;
    renderer->QueueSetDrawColor = QueueNothing;
    renderer->QueueDrawPoints = QueueDrawPoints;
    renderer->QueueDrawLines = QueueDrawLines;
    renderer->QueueGeometry = QueueGeometry;
    renderer->InvalidateCachedState = InvalidateCachedState;
    renderer->RunCommandQueue = RunCommandQueue;
    renderer->RenderPresent = RenderPresent;
    renderer->DestroyTexture = DestroyTexture;
    renderer->DestroyRenderer = DestroyRenderer;
    renderer->RenderReadPixels = RenderReadPixels;
    renderer->SetVSync = SetVSync;
    renderer->window = window;
    renderer->name = "xodk_nv2a";
    renderer->npot_texture_wrap_unsupported = true;

    renderData->lastShownBlank = gpu::GetVerticalBlankCount();
    SetRendererDrawsFrameOverlay(true);
    for (SDL_PixelFormat format : SUPPORTED_FORMATS)
        SDL_AddSupportedTextureFormat(renderer, format);
    SDL_PropertiesID rendererProperties = SDL_GetRendererProperties(renderer);
    SDL_SetNumberProperty(rendererProperties, SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, MAXIMUM_TEXTURE_SIZE);
    SDL_SetPointerProperty(rendererProperties, RENDERER_STATE_OWNER_PROPERTY, const_cast<gpu::StateOwner *>(&STATE_OWNER));
    SDL_SetNumberProperty(rendererProperties, RENDERER_SURFACE_FORMAT_PROPERTY, gpu::GetColorFormat());
    // Lines as points SDL places itself (Bresenham), unless the title chose a method: the NV2A's own line primitives
    // end a pixel short or long of SDL's reference on hardware (xemu draws them as SDL does), while points are exact.
    // "2" (line primitives) is faster for long lines.
    SDL_SetHintWithPriority(SDL_HINT_RENDER_LINE_METHOD, "1", SDL_HINT_DEFAULT);
    StartFrameTiming();
    return true;
}

}  // namespace

}  // namespace xodk::graphics::sdl

// Takes the GPU renderer's place in SDL's renderer list.
extern "C" SDL_RenderDriver GPU_RenderDriver = {xodk::graphics::sdl::CreateRenderer, "xodk_nv2a"};

#endif  // SDL_VIDEO_RENDER_NV2A
