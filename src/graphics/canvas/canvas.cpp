// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2025 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// The canvas: 2D drawing on the GPU (canvas.hpp). It draws each call at once the way XODK's NV2A renderer for SDL
// (src/engines/sdl3/render/sdl_render_nv2a.cpp, whose state, combiner set-up, vertex arena, pixel-art sampling and
// present this follows) draws SDL's queued commands, and turns its calls into vertices the way SDL's renderer
// (third_party/SDL/src/render/SDL_render.c) does before it queues them: positions times the render and logical
// scales, colours rounded to bytes, rectangles as quads, lines as a quad at each end and the segment between, text as
// one quad a character from an atlas of a Modern DOS font (8 x 8 or 8 x 16).

#include <xodk/graphics/canvas.hpp>

#include "graphics/canvas/loaded_fonts.h"
#include "graphics/canvas/textures.h"
#include "graphics/image/image_private.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>
#include <xodk/debug/output.hpp>
#include <xodk/graphics/gpu.hpp>
#include <xodk/profile/profile.hpp>
#include <xodk/graphics/gpu/push_buffer.hpp>
#include <xodk/graphics/swizzle.hpp>
#include <xodk/graphics/video.hpp>

namespace xodk::graphics::canvas {

namespace {

#include "modern_dos_8x8.inc"
#include "modern_dos_8x16.inc"

// The vertex arena grows in blocks of this size, and keeps at most this many spare blocks for reuse.
constexpr size_t VERTEX_BLOCK_BYTES = 128 * 1024;
constexpr size_t MAXIMUM_SPARE_VERTEX_BLOCKS = 8;
// A block of methods is ended (and the GPU started on it) past this many words, where the arena's page ends, or past
// BLOCK_KICK_LIMIT_WORDS wherever the arena is.
constexpr ptrdiff_t BLOCK_KICK_WORDS = 80;
constexpr ptrdiff_t BLOCK_KICK_LIMIT_WORDS = 4 * BLOCK_KICK_WORDS;
// Vertices are never written into a page of memory that draws the GPU was started on read (AllocateVertices).
constexpr size_t VERTEX_PAGE_BYTES = 4096;
static_assert(VERTEX_BLOCK_BYTES % VERTEX_PAGE_BYTES == 0);
// The most vertical blanks Present waits for a free back buffer, and for the new one to be on screen.
constexpr int MAXIMUM_FLIP_WAIT = 3;
// How long the CPU waits for the GPU to finish with memory before it writes it anyway.
constexpr uint32_t FENCE_WAIT_MILLISECONDS = 2000;
// The vertex cache invalidation methods.
constexpr uint32_t INVALIDATE_VERTEX_CACHE_FILE = 0x00001710;
constexpr uint32_t INVALIDATE_VERTEX_FILE = 0x00001714;
// The most vertices one draw takes (indices stay below gpu::VERTEX_INDEX_LIMIT, as the real NV2A requires).
constexpr int DRAW_PART_VERTICES = 65532;
// Two colour buffers and no depth buffer: the dash draws no depth, and a frame a vertical blank needs no third buffer.
constexpr int FRAMEBUFFERS = 2;
// The texels the GPU is given: 128-byte aligned, rows a multiple of 64 bytes, as the real NV2A requires (xemu does not check).
constexpr size_t TEXTURE_ALIGNMENT = 128;
constexpr int PITCH_ALIGNMENT = 64;

// The font's atlas: 14 glyphs a row, each with a pixel of space around it.
constexpr int GLYPH_WIDTH = 8;
constexpr int GLYPHS_PER_ROW = 14;

// Pixel art (SDL_SCALEMODE_PIXELART): stage 0 reads a correction table, stage 1 samples the texture at its coordinate
// plus the correction (sdl_render_nv2a.cpp explains it).
constexpr int PIXEL_ART_TABLE_SIZE = 64;
constexpr size_t PIXEL_ART_TABLES = 8;
constexpr float PIXEL_ART_CORRECTION_BIAS = 0.5f;
constexpr float PIXEL_ART_STEPS_PER_OCTAVE = 8.0f;

constexpr gpu::StateOwner STATE_OWNER{"XODK Dash canvas"};

struct GpuBlock {
    uint8_t *memory = nullptr;
    uint32_t physicalAddress = 0;
    size_t bytes = 0;
    uint32_t fence = 0;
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
    COLOR,
    TEXTURED,
    TEXTURED_TWO_STAGES,
};

enum class Shading : uint8_t {
    COLOR,
    TEXTURED,
    PIXEL_ART,
};

struct PixelArtTable {
    GpuBlock texels;
    int keyX = 0;
    int keyY = 0;
    uint32_t lastUse = 0;
};

}  // namespace

// A texture: linear A8R8G8B8 texels in pitched rows, or DXT blocks with their mipmap levels (levels above 0), whose
// sides are powers of two. Texture coordinates are in texels for both.
struct Texture {
    int width = 0;
    int height = 0;
    int pitch = 0;
    Filter filter = Filter::LINEAR;
    GpuBlock texels;
    gpu::TextureFormat format = gpu::TextureFormat::A8R8G8B8;
    uint32_t levels = 0;
    bool repeats = false;
};

namespace {

// A built-in font drawn at a pixel scale: each glyph's cell cellWidth x cellHeight pixels, its coverage worked out from
// the font's bits, so text at that scale is one texel a pixel through one texture stage instead of the two-stage
// pixel-art filter.
struct ScaledAtlas {
    Font font = Font::MODERN_DOS_8X8;
    float scaleX = 0;
    float scaleY = 0;
    int cellWidth = 0;
    int cellHeight = 0;
    Texture *texture = nullptr;
    uint32_t lastUse = 0;
    uint32_t frame = 0;  // the frame (State::frames) it last drew in
};

// The largest pixel scale drawn from a scaled atlas: an atlas is 32-bit and grows with the scale's square (about 0.3 MB
// at 1.5, 1 MB at 3), and larger text is few glyphs, drawn through the pixel-art filter instead.
constexpr float LARGEST_ATLAS_SCALE = 2.0f;

// How many scaled atlases are kept: text at scale 1 and 2 in one font, and a third.
constexpr size_t SCALED_ATLASES = 3;

struct State {
    bool open = false;
    bool overlay = false;        // drawn over OpenGL or SDL's renderer (OpenOverlay)
    bool frameResolved = false;  // an overlay's frame: the other client's frame put into the back buffer (gpu::ResolveFrame)
    int outputWidth = 0;
    int outputHeight = 0;
    // The logical size (the output's until SetLogicalSize), the output pixels left out at each edge (SetOutputInsets),
    // and the pixels a logical unit takes in the rectangle between them, which the logical size is stretched over.
    float logicalWidth = 0;
    float logicalHeight = 0;
    OutputInsets insets{};
    float logicalScaleX = 1.0f;
    float logicalScaleY = 1.0f;
    float renderScale = 1.0f;
    // The clip rectangle as set, and in pixels.
    bool clipEnabled = false;
    // How far drawing is moved, in units (SetOffset).
    Point offset{};
    ClipRect clip{};
    ClipRect pixelClip{};
    bool scissorEmpty = false;
    // What the engine was last sent.
    std::optional<Shading> shading;
    std::optional<Blend> blend;
    VertexLayout vertexLayout = VertexLayout::UNKNOWN;
    uint32_t vertexBase = 0;
    std::array<const Texture *, 2> activeTextures{};
    const PixelArtTable *activePixelArtTable = nullptr;
    // The pixel sizes whose table and texture matrices stages 0 and 1 hold (BindPixelArt), or none.
    std::optional<std::pair<int, int>> pixelArtMatrices;
    // The texture whose size stage 0's texture matrix divides texel coordinates by (a compressed one), or none.
    const Texture *texelScaleOf = nullptr;
    std::array<PixelArtTable, PIXEL_ART_TABLES> pixelArtTables{};
    uint32_t pixelArtUses = 0;
    // The vertex arena: the block being filled, blocks filled this frame, and spare blocks for later frames.
    GpuBlock vertexBlock;
    size_t vertexBlockUsed = 0;
    // Draws from the arena were written into the block of methods since the GPU was last started; the GPU was started
    // on draws that read the arena's last page, so the next vertices go to the page after it; and the fence behind
    // every draw sent (0 while draws were sent after the last one): once it has passed, the GPU reads no page of the
    // arena and the next vertices may follow on the same page.
    bool arenaDrawsWritten = false;
    bool arenaPageSent = false;
    uint32_t arenaFence = 0;
    std::vector<GpuBlock> retiredVertexBlocks;
    std::vector<GpuBlock> spareVertexBlocks;
    // The textures drawn with this frame, which take its fence, and the memory of those destroyed since: the frame's
    // draws still read it, so it is freed once the GPU has passed the fence.
    std::vector<GpuBlock *> frameBlocks;
    std::vector<GpuBlock> retiredBlocks;
    Texture *fontAtlases[FONT_COUNT] = {};  // by Font
    // The built-in fonts' glyphs drawn at the pixel scales text is drawn at (ScaledAtlasFor), the least recently used
    // replaced; an empty one has no texture.
    std::array<ScaledAtlas, SCALED_ATLASES> scaledAtlases{};
    uint32_t scaledAtlasUses = 0;
    uint32_t frames = 0;  // frames presented, so an atlas drawn with this frame is never replaced in it
    // The draws and vertices sent this frame, and those of the last finished frame (GetFrameStatistics).
    FrameStatistics thisFrame{};
    FrameStatistics lastFrame{};
};

State state;
// The fonts loaded from files (LoadFont), by Font value past FONT_COUNT; an unloaded one leaves its place empty.
std::vector<std::optional<LoadedFont>> loadedFonts;

// The loaded font font names, or null for a built-in one.
const LoadedFont *FindLoadedFont(Font font)
{
    size_t index = static_cast<size_t>(font);
    if (index < FONT_COUNT || index - FONT_COUNT >= loadedFonts.size() || !loadedFonts[index - FONT_COUNT])
        return nullptr;
    return &*loadedFonts[index - FONT_COUNT];
}

// The fallback's glyph for a character font has none of its own for; false when there is no fallback or it has none.
bool FindFallbackGlyph(const LoadedFont &font, uint32_t character, bool draw, FallbackGlyph *found)
{
    if (font.fallback == nullptr || HasOwnGlyph(font, character))
        return false;
    return font.findFallbackGlyph(font.fallback, character, state.frames, draw, found);
}

// A loaded font's glyph for character; '?' for one it has none for.
const LoadedGlyph &LoadedGlyphOf(const LoadedFont &font, uint32_t character)
{
    if (character > LAST_LOADED_CHARACTER) {
        auto found = std::lower_bound(font.extraCharacters.begin(), font.extraCharacters.end(), character);
        if (found != font.extraCharacters.end() && *found == character)
            return font.extraGlyphs[static_cast<size_t>(found - font.extraCharacters.begin())];
    }
    if (character < FIRST_LOADED_CHARACTER || character > LAST_LOADED_CHARACTER)
        character = '?';
    return font.glyphs[character - FIRST_LOADED_CHARACTER];
}
// The block of methods being written: it stays open from draw to draw (ended every BLOCK_KICK_WORDS, so the GPU starts
// on it) until the frame is presented.
gpu::PushBuffer push(nullptr);
uint32_t *blockStart = nullptr;
bool pushOpen = false;

// The draw not yet written: consecutive draws in the same state whose vertices follow each other in the arena become one
// draw (a string's glyphs, a panel's shapes), and it is written before anything else goes into the block.
struct PendingDraw {
    bool waiting = false;
    gpu::Primitive primitive = gpu::Primitive::TRIANGLES;
    int start = 0;
    int count = 0;
};
PendingDraw pendingDraw;

void FlushPendingDraw();
void BeginMethods();
void EndMethods();

// --- GPU memory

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

// Frees a block's memory once the GPU is done with it. A block drawn with this frame has no fence for those draws yet
// (some are not even in the push buffer): its memory waits for the frame's fence (FenceFrame), so nothing else is
// given it while they can still read it.
void FreeBlock(GpuBlock *block)
{
    if (block->memory == nullptr)
        return;
    auto used = std::find(state.frameBlocks.begin(), state.frameBlocks.end(), block);
    if (used != state.frameBlocks.end()) {
        state.frameBlocks.erase(used);
        state.retiredBlocks.push_back(*block);
        *block = GpuBlock{};
        return;
    }
    if (block->fence != 0)
        gpu::FreeMemoryAfter(block->memory, block->fence);
    else
        gpu::FreeMemory(block->memory);
    *block = GpuBlock{};
}

void UseInFrame(GpuBlock *block)
{
    if (std::find(state.frameBlocks.begin(), state.frameBlocks.end(), block) == state.frameBlocks.end())
        state.frameBlocks.push_back(block);
}

// A block for at least bytes of vertices: a spare one the GPU is done with, or a new one.
bool TakeVertexBlock(size_t bytes)
{
    if (bytes <= VERTEX_BLOCK_BYTES) {
        auto passed = std::find_if(state.spareVertexBlocks.begin(), state.spareVertexBlocks.end(), [](const GpuBlock &block) {
            return gpu::HasPassed(block.fence);
        });
        if (passed != state.spareVertexBlocks.end()) {
            state.vertexBlock = *passed;
            state.spareVertexBlocks.erase(passed);
            return true;
        }
    }
    // Whole pages of its own: nothing else is written into a page the GPU reads vertices from.
    size_t pages = (std::max(bytes, VERTEX_BLOCK_BYTES) + VERTEX_PAGE_BYTES - 1) / VERTEX_PAGE_BYTES;
    GpuBlock block = AllocateBlock(pages * VERTEX_PAGE_BYTES, VERTEX_PAGE_BYTES);
    if (block.memory == nullptr && !state.spareVertexBlocks.empty() && bytes <= VERTEX_BLOCK_BYTES) {
        block = state.spareVertexBlocks.front();
        state.spareVertexBlocks.erase(state.spareVertexBlocks.begin());
        if (block.fence != 0)
            static_cast<void>(gpu::WaitForFence(block.fence, FENCE_WAIT_MILLISECONDS));
    }
    if (block.memory == nullptr)
        return false;
    state.vertexBlock = block;
    return true;
}

// Room for count records of recordBytes, aligned to recordBytes from the block's start; *address is the first record's
// physical address.
//
// Once the GPU was started on draws, the vertices that follow begin on a new page, unless the fence behind those draws
// has passed already (a new frame's first vertices, as a rule): the page those draws read is not written while the
// GPU may read it. xemu 0.8.136 copies a draw's vertex pages when it reaches the draw,
// on its own thread, and learns of later writes to a page from a dirty bit it clears then; a write to that page at
// that moment can go unrecorded, and every draw from the page then shows what it held before, for one frame or for
// seconds. A console's GPU reads the vertices themselves, so the rule costs it only the rest of a page a start: the
// GPU is started where a page ends (the next vertices would not fit in it), so that rest is small.
void *AllocateVertices(size_t count, size_t recordBytes, uint32_t *address)
{
    size_t bytes = count * recordBytes;
    // The page after the last record's, when that record ends within a record of its page's end: xemu takes an
    // attribute's memory as whole records from the attribute's own offset, so it copies that page as well.
    size_t pageEnd = (state.vertexBlockUsed + sizeof(TexturedVertex) + VERTEX_PAGE_BYTES - 1) / VERTEX_PAGE_BYTES * VERTEX_PAGE_BYTES;
    if (!state.arenaPageSent && pushOpen && push.Cursor() - blockStart > BLOCK_KICK_WORDS && state.vertexBlockUsed + recordBytes + bytes > pageEnd) {
        EndMethods();
        BeginMethods();
    }
    if (state.arenaPageSent) {
        if (state.arenaFence == 0 || !gpu::HasPassed(state.arenaFence))
            state.vertexBlockUsed = pageEnd;
        state.arenaPageSent = false;
    }
    size_t remainder = state.vertexBlockUsed % recordBytes;
    size_t aligned = state.vertexBlockUsed + (remainder != 0 ? recordBytes - remainder : 0);
    if (state.vertexBlock.memory == nullptr || aligned + bytes + sizeof(TexturedVertex) > state.vertexBlock.bytes) {
        if (state.vertexBlock.memory != nullptr)
            state.retiredVertexBlocks.push_back(state.vertexBlock);
        state.vertexBlock = GpuBlock{};
        state.vertexBlockUsed = 0;
        if (!TakeVertexBlock(bytes + sizeof(TexturedVertex)))
            return nullptr;
        aligned = 0;
    }
    *address = state.vertexBlock.physicalAddress + static_cast<uint32_t>(aligned);
    state.vertexBlockUsed = aligned + bytes;
    return state.vertexBlock.memory + aligned;
}

// One fence after the frame's methods covers its vertex blocks, the textures it drew with and those destroyed in it.
void FenceFrame()
{
    uint32_t fence = gpu::InsertFence();
    for (GpuBlock *used : state.frameBlocks)
        used->fence = fence;
    state.frameBlocks.clear();
    for (GpuBlock &retired : state.retiredBlocks)
        gpu::FreeMemoryAfter(retired.memory, fence);
    state.retiredBlocks.clear();
    state.vertexBlock.fence = fence;
    state.arenaFence = fence;
    for (GpuBlock &block : state.retiredVertexBlocks) {
        block.fence = fence;
        if (block.bytes == VERTEX_BLOCK_BYTES && state.spareVertexBlocks.size() < MAXIMUM_SPARE_VERTEX_BLOCKS)
            state.spareVertexBlocks.push_back(block);
        else
            FreeBlock(&block);
    }
    state.retiredVertexBlocks.clear();
}

void FreeVertexArena()
{
    FreeBlock(&state.vertexBlock);
    for (GpuBlock &block : state.retiredVertexBlocks)
        FreeBlock(&block);
    for (GpuBlock &block : state.spareVertexBlocks)
        FreeBlock(&block);
    state.retiredVertexBlocks.clear();
    state.spareVertexBlocks.clear();
}

// --- The push buffer

void BeginMethods()
{
    push = gpu::BeginPush();
    blockStart = push.Cursor();
}

void EndMethods()
{
    FlushPendingDraw();
    gpu::EndPush(push);
    if (state.arenaDrawsWritten) {
        state.arenaPageSent = true;
        state.arenaFence = 0;
    }
    state.arenaDrawsWritten = false;
}

// Ends the block and starts another once it holds BLOCK_KICK_LIMIT_WORDS, so the GPU starts on it: the block of many
// draws with few vertices, which AllocateVertices does not end because the arena's page never fills.
void KickIfLong()
{
    if (push.Cursor() - blockStart <= BLOCK_KICK_LIMIT_WORDS)
        return;
    EndMethods();
    BeginMethods();
}

// Ends the open block, before anything else writes methods (a fence, a frame's end).
void ClosePush()
{
    if (!pushOpen)
        return;
    EndMethods();
    pushOpen = false;
}

// --- Scissor

// The scissor rectangle; the window clip's maximum is inclusive.
void PushScissor(int x, int y, int width, int height)
{
    FlushPendingDraw();
    push.Method(NV097_SET_WINDOW_CLIP_TYPE, 0)
        .Method(NV097_SET_WINDOW_CLIP_HORIZONTAL, (static_cast<uint32_t>(x + width - 1) << 16) | static_cast<uint32_t>(x))
        .Method(NV097_SET_WINDOW_CLIP_VERTICAL, (static_cast<uint32_t>(y + height - 1) << 16) | static_cast<uint32_t>(y));
}

// The output inside the insets, cut by the clip rectangle. The hardware has no empty scissor, so draws are skipped
// while it is empty.
void PushCurrentScissor()
{
    ClipRect area{state.insets.left, state.insets.top, state.outputWidth - state.insets.left - state.insets.right,
                  state.outputHeight - state.insets.top - state.insets.bottom};
    ClipRect rectangle = area;
    if (state.clipEnabled) {
        int left = std::max(area.x, state.pixelClip.x);
        int top = std::max(area.y, state.pixelClip.y);
        int right = std::min(area.x + area.w, state.pixelClip.x + state.pixelClip.w);
        int bottom = std::min(area.y + area.h, state.pixelClip.y + state.pixelClip.h);
        rectangle = ClipRect{left, top, std::max(0, right - left), std::max(0, bottom - top)};
        if (state.pixelClip.w <= 0 || state.pixelClip.h <= 0)
            rectangle = ClipRect{0, 0, 0, 0};
    }
    state.scissorEmpty = rectangle.w <= 0 || rectangle.h <= 0;
    if (!state.scissorEmpty)
        PushScissor(rectangle.x, rectangle.y, rectangle.w, rectangle.h);
}

// The clip rectangle in output pixels: scaled as SDL's UpdatePixelClipRect scales it, then moved by the insets.
void UpdatePixelClip()
{
    float scaleX = state.renderScale * state.logicalScaleX;
    float scaleY = state.renderScale * state.logicalScaleY;
    state.pixelClip.x = static_cast<int>(std::floor(static_cast<float>(state.clip.x) * scaleX)) + state.insets.left;
    state.pixelClip.y = static_cast<int>(std::floor(static_cast<float>(state.clip.y) * scaleY)) + state.insets.top;
    state.pixelClip.w = static_cast<int>(std::ceil(static_cast<float>(state.clip.w) * scaleX));
    state.pixelClip.h = static_cast<int>(std::ceil(static_cast<float>(state.clip.h) * scaleY));
}

// --- Blending, combiners and colours

void SetBlend(Blend blend)
{
    if (state.blend == blend)
        return;
    FlushPendingDraw();
    state.blend = blend;
    // A blended pixel with no alpha changes nothing: the alpha test drops it before it is read and written, which halves
    // the fill of text (a glyph's cell is mostly empty).
    push.SetBlendEnabled(blend != Blend::NONE)
        .SetAlphaTestEnabled(blend != Blend::NONE)
        .SetAlphaFunction(gpu::CompareFunction::GREATER)
        .SetAlphaReference(0)
        .SetColorMask(gpu::COLOR_MASK_RED | gpu::COLOR_MASK_GREEN | gpu::COLOR_MASK_BLUE | gpu::COLOR_MASK_ALPHA);
    if (blend == Blend::BLEND) {
        push.SetBlendSourceFactor(gpu::BlendFactor::SOURCE_ALPHA)
            .SetBlendDestinationFactor(gpu::BlendFactor::ONE_MINUS_SOURCE_ALPHA)
            .SetBlendEquation(gpu::BlendEquation::ADD);
    } else if (blend == Blend::ADD) {
        push.SetBlendSourceFactor(gpu::BlendFactor::SOURCE_ALPHA).SetBlendDestinationFactor(gpu::BlendFactor::ONE).SetBlendEquation(gpu::BlendEquation::ADD);
    }
}

// One register combiner stage (set by SetShading) writing spare 0, and the final combiner passing it out, unshifted.
void InitializeCombiners()
{
    push.Method(NV097_SET_SHADER_OTHER_STAGE_INPUT, 0)
        .Method(NV097_SET_COMBINER_ALPHA_OCW,
                gpu::Field(NV097_SET_COMBINER_ALPHA_OCW_AB_DST, 0x4) | gpu::Field(NV097_SET_COMBINER_ALPHA_OCW_OP, NV097_SET_COMBINER_ALPHA_OCW_OP_NOSHIFT))
        .Method(NV097_SET_COMBINER_CONTROL,
                gpu::Field(NV097_SET_COMBINER_CONTROL_FACTOR0, NV097_SET_COMBINER_CONTROL_FACTOR0_SAME_FACTOR_ALL)
                    | gpu::Field(NV097_SET_COMBINER_CONTROL_FACTOR1, NV097_SET_COMBINER_CONTROL_FACTOR1_SAME_FACTOR_ALL)
                    | gpu::Field(NV097_SET_COMBINER_CONTROL_ITERATION_COUNT, 1))
        .Method(NV097_SET_COMBINER_SPECULAR_FOG_CW0, gpu::Field(NV097_SET_COMBINER_SPECULAR_FOG_CW0_D_SOURCE, 0x4))
        .Method(NV097_SET_COMBINER_SPECULAR_FOG_CW1,
                gpu::Field(NV097_SET_COMBINER_SPECULAR_FOG_CW1_G_SOURCE, 0x4) | gpu::Field(NV097_SET_COMBINER_SPECULAR_FOG_CW1_G_ALPHA, 1))
        .Method(NV097_SET_COMBINER_COLOR_OCW,
                gpu::Field(NV097_SET_COMBINER_COLOR_OCW_AB_DST, 0x4) | gpu::Field(NV097_SET_COMBINER_COLOR_OCW_OP, NV097_SET_COMBINER_COLOR_OCW_OP_NOSHIFT));
}

// The texture shader stages and the combiner stage: the diffuse colour alone, times texture 0, or times texture 1
// sampled through stage 0's pixel-art correction.
void SetShading(Shading shading)
{
    if (state.shading == shading)
        return;
    FlushPendingDraw();
    if (state.shading != Shading::COLOR && state.shading != Shading::TEXTURED) {
        push.SetTextureControl0(1, false, 0, 0).SetTextureMatrixEnabled(0, false).SetTextureMatrixEnabled(1, false);
        state.activeTextures.fill(nullptr);
        state.activePixelArtTable = nullptr;
        state.pixelArtMatrices.reset();
        state.texelScaleOf = nullptr;
    }
    if (shading == Shading::PIXEL_ART) {
        state.activeTextures[0] = nullptr;
        state.texelScaleOf = nullptr;
    }
    state.shading = shading;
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

uint32_t ColorChannel(float value)
{
    return static_cast<uint32_t>(static_cast<int>(std::clamp(value, 0.0f, 255.0f) + 0.5f));
}

// A colour as the RGBA bytes the vertex arrays take (red in the lowest byte).
uint32_t PackColor(const Colour &colour)
{
    return ColorChannel(colour.r * 255.0f) | (ColorChannel(colour.g * 255.0f) << 8) | (ColorChannel(colour.b * 255.0f) << 16)
           | (ColorChannel(colour.a * 255.0f) << 24);
}

// --- The state

// The fixed-function state the canvas draws with: identity matrices, texture generation off, no depth, stencil, alpha
// test, fog, lighting or culling, only texture stage 0, filled polygons, and the vertex arrays cleared.
void SetInitialState()
{
    constexpr float IDENTITY[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    BeginMethods();
    InitializeCombiners();
    state.shading.reset();
    SetShading(Shading::COLOR);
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
    EndMethods();
    for (uint32_t stage = 0; stage < gpu::TEXTURE_STAGES; stage++) {
        BeginMethods();
        for (gpu::TextureCoordinate coordinate : {gpu::TextureCoordinate::S, gpu::TextureCoordinate::T, gpu::TextureCoordinate::R, gpu::TextureCoordinate::Q})
            push.SetTextureGeneration(stage, coordinate, gpu::TextureGeneration::DISABLE);
        push.SetTextureMatrixEnabled(stage, false).SetTextureMatrix(stage, IDENTITY);
        if (stage != 0)
            push.SetTextureControl0(stage, false, 0, 0);
        EndMethods();
    }
    for (uint32_t weight = 0; weight < gpu::MODEL_VIEW_MATRICES; weight++) {
        BeginMethods();
        push.SetModelViewMatrix(weight, IDENTITY).SetInverseModelViewMatrix(weight, IDENTITY);
        EndMethods();
    }
    constexpr uint32_t VERTEX_ATTRIBUTES = 16;
    BeginMethods();
    for (uint32_t attribute = 0; attribute < VERTEX_ATTRIBUTES; attribute++) {
        push.SetVertexArrayFormat(static_cast<gpu::VertexAttribute>(attribute), gpu::VertexFormat::FLOAT, 0, 0)
            .SetVertexArrayOffset(static_cast<gpu::VertexAttribute>(attribute), 0);
    }
    push.SetTransformMode(gpu::TransformMode::FIXED, gpu::TransformRange::PRIVATE)
        .SetProjectionMatrix(IDENTITY)
        .SetCompositeMatrix(IDENTITY)
        .SetViewportOffset(0.0f, 0.0f, 0.0f, 0.0f)
        .SetViewportScale(1.0f, 1.0f, 1.0f, 1.0f);
    EndMethods();
}

// Everything sent again: the fixed-function state, the back buffer as the target, the whole screen as the viewport and
// the scissor of the clip rectangle.
void SendAllState()
{
    SetInitialState();
    state.activeTextures.fill(nullptr);
    state.activePixelArtTable = nullptr;
    state.pixelArtMatrices.reset();
    state.vertexLayout = VertexLayout::UNKNOWN;
    state.vertexBase = 0;
    state.blend.reset();
    BeginMethods();
    push.Method(NV097_WAIT_FOR_IDLE, 0);
    EndMethods();
    if (!gpu::SetRenderTarget(gpu::GetBackBufferTarget()))
        debug::output::Print("canvas: the GPU cannot draw into the back buffer\n");
    BeginMethods();
    push.SetViewportOffset(0.0f, 0.0f, 0.0f, 0.0f);
    PushCurrentScissor();
    EndMethods();
}

// Opens the block of methods for a draw, sending all state first when another client used the engine since.
void BeginDraw()
{
    if (pushOpen)
        return;
    // An overlay draws after the client's frame is in the back buffer (OpenGL's multisampled buffers are copied there
    // first), once a frame.
    if (state.overlay && !state.frameResolved) {
        state.frameResolved = true;
        gpu::ResolveFrame();
    }
    if (gpu::ClaimState(STATE_OWNER))
        SendAllState();
    BeginMethods();
    pushOpen = true;
}

// --- Vertices and draws

// Points the vertex arrays at count records of layout from address, and returns the first record's index.
int BindVertices(VertexLayout layout, uint32_t address, int count, uint32_t stride)
{
    using gpu::VertexAttribute;
    using gpu::VertexFormat;
    bool textured = layout == VertexLayout::TEXTURED || layout == VertexLayout::TEXTURED_TWO_STAGES;
    bool twoStages = layout == VertexLayout::TEXTURED_TWO_STAGES;
    if (state.vertexLayout != layout) {
        FlushPendingDraw();
        push.SetVertexArrayFormat(VertexAttribute::POSITION, VertexFormat::FLOAT, 2, stride)
            .SetVertexArrayFormat(VertexAttribute::DIFFUSE, VertexFormat::UNSIGNED_BYTE_OGL, 4, stride)
            .SetVertexArrayFormat(VertexAttribute::TEXTURE0, VertexFormat::FLOAT, textured ? 2 : 0, textured ? stride : 0)
            .SetVertexArrayFormat(VertexAttribute::TEXTURE1, VertexFormat::FLOAT, twoStages ? 2 : 0, twoStages ? stride : 0);
        state.vertexLayout = layout;
        state.vertexBase = 0;
    }
    uint32_t base = state.vertexBase;
    bool reachable = base != 0 && address >= base && (address - base) % stride == 0 && (address - base) / stride + static_cast<uint32_t>(count) <= 65535u;
    if (!reachable) {
        FlushPendingDraw();
        base = address;
        push.SetVertexArrayOffset(VertexAttribute::POSITION, base).SetVertexArrayOffset(VertexAttribute::DIFFUSE, base + offsetof(ColorVertex, color));
        if (textured)
            push.SetVertexArrayOffset(VertexAttribute::TEXTURE0, base + offsetof(TexturedVertex, textureCoordinates));
        if (twoStages)
            push.SetVertexArrayOffset(VertexAttribute::TEXTURE1, base + offsetof(TexturedVertex, textureCoordinates));
        state.vertexBase = base;
    }
    return static_cast<int>((address - base) / stride);
}

// Draws count vertices from start: up to 32 DRAW_ARRAYS batches per method (255 vertices for triangles, 256 otherwise).
void DrawVertexArrays(gpu::Primitive primitive, int start, int count)
{
    const int batchVertices = primitive == gpu::Primitive::TRIANGLES ? 255 : 256;
    state.thisFrame.draws++;
    state.thisFrame.vertices += count;
    state.arenaDrawsWritten = true;
    push.Begin(primitive);
    while (count > 0) {
        if (push.Cursor() - blockStart > BLOCK_KICK_WORDS) {
            EndMethods();
            BeginMethods();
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

void FlushPendingDraw()
{
    if (!pendingDraw.waiting)
        return;
    pendingDraw.waiting = false;
    // Both vertex caches are dropped before every draw: entries left from before a base move were reused for new
    // geometry on hardware. A draw's vertices all have indexes of their own, so a merged draw needs it only once.
    push.Method(INVALIDATE_VERTEX_CACHE_FILE, 0).Method(INVALIDATE_VERTEX_FILE, 0);
    DrawVertexArrays(pendingDraw.primitive, pendingDraw.start, pendingDraw.count);
}

// Draws count vertices from start: added to the waiting draw when they follow its vertices in the same state (nothing
// was written since), else after it.
void QueueDraw(gpu::Primitive primitive, int start, int count)
{
    if (pendingDraw.waiting && pendingDraw.primitive == primitive && pendingDraw.start + pendingDraw.count == start) {
        pendingDraw.count += count;
        return;
    }
    FlushPendingDraw();
    pendingDraw = PendingDraw{true, primitive, start, count};
}

// Binds texture to stage with filter, clamped at its edges.
void BindTexture(uint32_t stage, const Texture *texture, gpu::TextureFilter filter)
{
    if (state.activeTextures[stage] == texture)
        return;
    FlushPendingDraw();
    push.SetTextureOffset(stage, texture->texels.physicalAddress);
    if (texture->levels > 0) {
        // DXT blocks are addressed by normalized coordinates: the texture matrix divides the canvas's texel coordinates.
        auto logWidth = static_cast<uint32_t>(std::countr_zero(static_cast<uint32_t>(texture->width)));
        auto logHeight = static_cast<uint32_t>(std::countr_zero(static_cast<uint32_t>(texture->height)));
        gpu::TextureFilter minify = texture->levels > 1 ? gpu::TextureFilter::LINEAR_MIPMAP_NEAREST : gpu::TextureFilter::LINEAR;
        const float perTexel[16] = {1.0f / static_cast<float>(texture->width), 0.0f, 0.0f, 0.0f, 0.0f, 1.0f / static_cast<float>(texture->height),
                                    0.0f,                                       0.0f, 0.0f, 0.0f, 1.0f, 0.0f,
                                    0.0f,                                       0.0f, 0.0f, 1.0f};
        push.SetTextureFormat(stage, 2, false, gpu::BorderSource::COLOR, 2, texture->format, texture->levels, logWidth, logHeight, 0)
            .SetTextureControl0(stage, true, 0, (texture->levels - 1) << 8)
            .SetTextureFilter(stage, 0, gpu::ConvolutionKernel::GAUSSIAN_3, minify, gpu::TextureFilter::LINEAR, false, false, false, false)
            .SetTextureMatrixEnabled(stage, true)
            .SetTextureMatrix(stage, perTexel);
        state.texelScaleOf = texture;
    } else {
        push.SetTextureFormat(stage, 2, false, gpu::BorderSource::COLOR, 2, gpu::TextureFormat::A8R8G8B8, 1, 0, 0, 0)
            .SetTextureControl0(stage, true, 0, 0)
            .SetTexturePitch(stage, static_cast<uint32_t>(texture->pitch))
            .SetTextureImageRectangle(stage, static_cast<uint32_t>(texture->width), static_cast<uint32_t>(texture->height))
            .SetTextureFilter(stage, 0, gpu::ConvolutionKernel::GAUSSIAN_3, filter, filter, false, false, false, false);
        if (stage == 0 && state.texelScaleOf != nullptr) {
            push.SetTextureMatrixEnabled(0, false);
            state.texelScaleOf = nullptr;
        }
    }
    // Only a texture addressed by normalized coordinates can repeat: the GPU clamps linear ones.
    gpu::TextureAddress address = texture->repeats ? gpu::TextureAddress::WRAP : gpu::TextureAddress::CLAMP_TO_EDGE;
    push.SetTextureAddress(stage, address, false, address, false, gpu::TextureAddress::CLAMP_TO_EDGE, false, false);
    state.activeTextures[stage] = texture;
}

float PixelArtCorrection(float phase, float box)
{
    float ramp = std::clamp((phase - (1.0f - box)) / box, 0.0f, 1.0f);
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

// The table for pixel sizes keyX and keyY: one made before, or the least recently used one made again.
PixelArtTable *PixelArtTableFor(int keyX, int keyY)
{
    state.pixelArtUses++;
    PixelArtTable *oldest = &state.pixelArtTables[0];
    for (PixelArtTable &table : state.pixelArtTables) {
        if (table.texels.memory != nullptr && table.keyX == keyX && table.keyY == keyY) {
            table.lastUse = state.pixelArtUses;
            return &table;
        }
        if (table.lastUse < oldest->lastUse)
            oldest = &table;
    }
    GpuBlock texels = AllocateBlock(PIXEL_ART_TABLE_SIZE * PIXEL_ART_TABLE_SIZE * sizeof(uint32_t), TEXTURE_ALIGNMENT);
    if (texels.memory == nullptr)
        return nullptr;
    std::array<uint32_t, PIXEL_ART_TABLE_SIZE> correctionX{};
    std::array<uint32_t, PIXEL_ART_TABLE_SIZE> correctionY{};
    for (size_t index = 0; index < PIXEL_ART_TABLE_SIZE; index++) {
        float phase = (static_cast<float>(index) + 0.5f) / PIXEL_ART_TABLE_SIZE;
        auto encode = [phase](float box) {
            float correction = PixelArtCorrection(phase, box) + PIXEL_ART_CORRECTION_BIAS;
            return static_cast<uint32_t>(std::lround(std::clamp(correction, 0.0f, 1.0f) * 127.0f));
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
    if (state.activePixelArtTable == oldest)
        state.activePixelArtTable = nullptr;
    oldest->texels = texels;
    oldest->keyX = keyX;
    oldest->keyY = keyY;
    oldest->lastUse = state.pixelArtUses;
    return oldest;
}

// The size of a screen pixel in texels along each axis, from the draw's first triangle.
void PixelSizeInTexels(const TexturedVertex *corners, float *boxX, float *boxY)
{
    *boxX = 1.0f;
    *boxY = 1.0f;
    float x1 = corners[1].position[0] - corners[0].position[0];
    float y1 = corners[1].position[1] - corners[0].position[1];
    float x2 = corners[2].position[0] - corners[0].position[0];
    float y2 = corners[2].position[1] - corners[0].position[1];
    float determinant = x1 * y2 - x2 * y1;
    if (std::fabs(determinant) < 1e-6f)
        return;
    auto pixelWidth = [corners, x1, y1, x2, y2, determinant](size_t axis) {
        float first = corners[1].textureCoordinates[axis] - corners[0].textureCoordinates[axis];
        float second = corners[2].textureCoordinates[axis] - corners[0].textureCoordinates[axis];
        float alongX = (first * y2 - second * y1) / determinant;
        float alongY = (x1 * second - x2 * first) / determinant;
        return std::fabs(alongX) + std::fabs(alongY);
    };
    *boxX = pixelWidth(0);
    *boxY = pixelWidth(1);
}

// Stage 0 set to the pixel-art table for the draw's pixel size and stage 1 to texture; false when the draw does not
// magnify (plain linear filtering is then what SDL draws) or no table could be made.
bool BindPixelArt(const Texture *texture, const TexturedVertex *corners)
{
    float boxX;
    float boxY;
    PixelSizeInTexels(corners, &boxX, &boxY);
    int keyX = PixelArtKey(boxX);
    int keyY = PixelArtKey(boxY);
    if (keyX == 0 && keyY == 0)
        return false;
    PixelArtTable *table = PixelArtTableFor(keyX, keyY);
    if (table == nullptr)
        return false;
    SetShading(Shading::PIXEL_ART);
    UseInFrame(&table->texels);
    if (state.activePixelArtTable != table) {
        FlushPendingDraw();
        constexpr uint32_t LOG2_SIZE = 6;
        static_assert(1 << LOG2_SIZE == PIXEL_ART_TABLE_SIZE);
        push.SetTextureOffset(0, table->texels.physicalAddress)
            .SetTextureFormat(0, 2, false, gpu::BorderSource::COLOR, 2, gpu::TextureFormat::A8R8G8B8_SWIZZLED, 1, LOG2_SIZE, LOG2_SIZE, 0)
            .SetTextureControl0(0, true, 0, 0)
            .SetTextureFilter(0, 0, gpu::ConvolutionKernel::GAUSSIAN_3, gpu::TextureFilter::LINEAR, gpu::TextureFilter::LINEAR, false, true, true, false)
            .SetTextureAddress(0, gpu::TextureAddress::WRAP, false, gpu::TextureAddress::WRAP, false, gpu::TextureAddress::WRAP, false, false);
        state.activePixelArtTable = table;
    }
    // Linear textures take texel coordinates: one table period per texel, and the correction in texels. Sent again only
    // for another pixel size, so the glyphs of a string stay one draw.
    BindTexture(1, texture, gpu::TextureFilter::LINEAR);
    if (state.pixelArtMatrices == std::pair{keyX, keyY})
        return true;
    FlushPendingDraw();
    state.pixelArtMatrices = std::pair{keyX, keyY};
    const float tableMatrix[16] = {1.0f, 0.0f, 0.0f, -0.5f * PixelArtBox(keyX), 0.0f, 1.0f, 0.0f, -0.5f * PixelArtBox(keyY),
                                   0.0f, 0.0f, 1.0f, 0.0f,                       0.0f, 0.0f, 0.0f, 1.0f};
    const float textureMatrix[16] = {1.0f, 0.0f, 0.0f, -PIXEL_ART_CORRECTION_BIAS, 0.0f, 1.0f, 0.0f, -PIXEL_ART_CORRECTION_BIAS,
                                     0.0f, 0.0f, 1.0f, 0.0f,                       0.0f, 0.0f, 0.0f, 1.0f};
    const float bump[4] = {1.0f, 0.0f, 1.0f, 0.0f};
    push.SetTextureMatrixEnabled(0, true)
        .SetTextureMatrix(0, tableMatrix)
        .SetTextureMatrixEnabled(1, true)
        .SetTextureMatrix(1, textureMatrix)
        .SetBumpMatrix(1, bump);
    return true;
}

// Whether indexes hold quads from position on: 0, 1, 2, 0, 2, 3 for every four vertices.
bool IsQuadAt(const int *indexes, int position, int vertex)
{
    static constexpr int QUAD[6] = {0, 1, 2, 0, 2, 3};
    for (int corner = 0; corner < 6; corner++) {
        if (indexes[position + corner] != vertex + QUAD[corner])
            return false;
    }
    return true;
}

// Writes the geometry into the arena as SDL's renderer queues it (positions times scaleX and scaleY, colours as bytes,
// texture coordinates in texels; quad batches as hardware quads), then draws it. colourStride 0: one colour for all.
// The one place output positions are made: the offset and the insets' corner are added here, once a draw.
void QueueAndDraw(const Texture *texture, const float *positions, int positionStride, const Colour *colours, int colourStride,
                  const float *textureCoordinates, int coordinateStride, int vertexCount, const int *indexes, int indexCount, float scaleX,
                  float scaleY, Blend blend)
{
    if (vertexCount < 3 || state.scissorEmpty)
        return;
    bool quads = indexes != nullptr && (vertexCount & 3) == 0 && indexCount == (vertexCount / 4) * 6;
    for (int vertex = 0, index = 0; quads && vertex < vertexCount; vertex += 4, index += 6) {
        if (!IsQuadAt(indexes, index, vertex))
            quads = false;
    }
    bool indexed = indexes != nullptr && !quads;
    int count = quads ? vertexCount : (indexes != nullptr ? indexCount : vertexCount);
    size_t recordBytes = texture != nullptr ? sizeof(TexturedVertex) : sizeof(ColorVertex);
    uint32_t address = 0;
    auto *records = static_cast<uint8_t *>(AllocateVertices(static_cast<size_t>(count), recordBytes, &address));
    if (records == nullptr)
        return;
    const Colour *lastColour = colours;
    uint32_t packed = PackColor(*colours);
    // The offset in pixels (it is in units at render scale 1, whatever the scale now) and the corner of the insets'
    // rectangle, added after the positions are scaled.
    float moveX = state.offset.x * state.logicalScaleX + static_cast<float>(state.insets.left);
    float moveY = state.offset.y * state.logicalScaleY + static_cast<float>(state.insets.top);
    for (int index = 0; index < count; index++) {
        int vertex = indexed ? indexes[index] : index;
        auto *position = reinterpret_cast<const float *>(reinterpret_cast<const char *>(positions) + vertex * positionStride);
        if (colourStride != 0) {
            auto *colour = reinterpret_cast<const Colour *>(reinterpret_cast<const char *>(colours) + vertex * colourStride);
            if (std::memcmp(colour, lastColour, sizeof(Colour)) != 0) {
                lastColour = colour;
                packed = PackColor(*colour);
            }
        }
        if (texture == nullptr) {
            auto *out = reinterpret_cast<ColorVertex *>(records) + index;
            out->position[0] = position[0] * scaleX + moveX;
            out->position[1] = position[1] * scaleY + moveY;
            out->color = packed;
            continue;
        }
        auto *coordinates = reinterpret_cast<const float *>(reinterpret_cast<const char *>(textureCoordinates) + vertex * coordinateStride);
        auto *out = reinterpret_cast<TexturedVertex *>(records) + index;
        out->position[0] = position[0] * scaleX + moveX;
        out->position[1] = position[1] * scaleY + moveY;
        out->color = packed;
        out->textureCoordinates[0] = coordinates[0] * static_cast<float>(texture->width);
        out->textureCoordinates[1] = coordinates[1] * static_cast<float>(texture->height);
    }

    BeginDraw();
    gpu::Primitive primitive = quads ? gpu::Primitive::QUADS : gpu::Primitive::TRIANGLES;
    VertexLayout layout = VertexLayout::COLOR;
    if (texture == nullptr) {
        SetShading(Shading::COLOR);
    } else {
        UseInFrame(const_cast<GpuBlock *>(&texture->texels));
        if (texture->filter == Filter::PIXEL_ART && BindPixelArt(texture, reinterpret_cast<const TexturedVertex *>(records))) {
            layout = VertexLayout::TEXTURED_TWO_STAGES;
        } else {
            SetShading(Shading::TEXTURED);
            BindTexture(0, texture, gpu::TextureFilter::LINEAR);
            layout = VertexLayout::TEXTURED;
        }
    }
    SetBlend(blend);
    uint32_t stride = layout == VertexLayout::COLOR ? sizeof(ColorVertex) : sizeof(TexturedVertex);
    for (int done = 0; done < count; done += DRAW_PART_VERTICES) {
        int part = std::min(count - done, DRAW_PART_VERTICES);
        int start = BindVertices(layout, address + static_cast<uint32_t>(done) * stride, part, stride);
        QueueDraw(primitive, start, part);
    }
    KickIfLong();
}

// --- Textures

Texture *MakeTexture(int width, int height, const uint32_t *pixels, Filter filter)
{
    auto *texture = new Texture{};
    texture->width = width;
    texture->height = height;
    texture->filter = filter;
    texture->pitch = (width * 4 + PITCH_ALIGNMENT - 1) & ~(PITCH_ALIGNMENT - 1);
    texture->texels = AllocateBlock(static_cast<size_t>(texture->pitch) * static_cast<size_t>(height), TEXTURE_ALIGNMENT);
    if (texture->texels.memory == nullptr) {
        delete texture;
        return nullptr;
    }
    for (int row = 0; row < height; row++)
        std::memcpy(texture->texels.memory + row * texture->pitch, pixels + row * width, static_cast<size_t>(width) * 4);
    return texture;
}

// A font's atlas: each of its glyphs (rows of height bytes, bit 0 the leftmost pixel) white where it is set, with a
// pixel of space around it, GLYPHS_PER_ROW a row.
Texture *MakeFontAtlas(const uint8_t *rows, int glyphs, int height)
{
    const int atlasRows = glyphs / GLYPHS_PER_ROW + 1;
    const int width = (GLYPH_WIDTH + 2) * GLYPHS_PER_ROW;
    const int atlasHeight = atlasRows * (height + 2);
    std::vector<uint32_t> pixels(static_cast<size_t>(width) * atlasHeight, 0);
    for (int glyph = 0; glyph < glyphs; glyph++) {
        int left = (glyph % GLYPHS_PER_ROW) * (GLYPH_WIDTH + 2) + 1;
        int top = (glyph / GLYPHS_PER_ROW) * (height + 2) + 1;
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < GLYPH_WIDTH; x++) {
                if ((rows[glyph * height + y] & (1 << x)) != 0)
                    pixels[static_cast<size_t>((top + y) * width + left + x)] = 0xFFFFFFFF;
            }
        }
    }
    return MakeTexture(width, atlasHeight, pixels.data(), Filter::PIXEL_ART);
}

// A built-in font's glyphs at scaleX x scaleY pixels a unit: each target pixel's alpha is how much of it the glyph's set
// bits cover, so a 1.5 or 3 times glyph keeps its hard edges without a two-stage filter.
ScaledAtlas MakeScaledAtlas(Font font, float scaleX, float scaleY)
{
    bool tall = font == Font::MODERN_DOS_8X16;
    const uint8_t *rows = tall ? MODERN_DOS_8X16 : MODERN_DOS_8X8;
    int glyphs = tall ? MODERN_DOS_8X16_GLYPHS : MODERN_DOS_8X8_GLYPHS;
    int height = tall ? MODERN_DOS_8X16_HEIGHT : MODERN_DOS_8X8_HEIGHT;
    ScaledAtlas scaled{font, scaleX, scaleY};
    scaled.cellWidth = std::max(1, static_cast<int>(std::lround(GLYPH_WIDTH * scaleX)));
    scaled.cellHeight = std::max(1, static_cast<int>(std::lround(static_cast<float>(height) * scaleY)));
    const int atlasRows = glyphs / GLYPHS_PER_ROW + 1;
    const int width = (scaled.cellWidth + 2) * GLYPHS_PER_ROW;
    const int atlasHeight = atlasRows * (scaled.cellHeight + 2);
    std::vector<uint32_t> pixels(static_cast<size_t>(width) * atlasHeight, 0);
    // A target pixel spans sourceX by sourceY of the font's bits.
    float sourceX = static_cast<float>(GLYPH_WIDTH) / static_cast<float>(scaled.cellWidth);
    float sourceY = static_cast<float>(height) / static_cast<float>(scaled.cellHeight);
    auto overlap = [](float start, float end, int bit) {
        return std::max(0.0f, std::min(end, static_cast<float>(bit + 1)) - std::max(start, static_cast<float>(bit)));
    };
    for (int glyph = 0; glyph < glyphs; glyph++) {
        int left = (glyph % GLYPHS_PER_ROW) * (scaled.cellWidth + 2) + 1;
        int top = (glyph / GLYPHS_PER_ROW) * (scaled.cellHeight + 2) + 1;
        for (int y = 0; y < scaled.cellHeight; y++) {
            float y0 = static_cast<float>(y) * sourceY;
            float y1 = y0 + sourceY;
            for (int x = 0; x < scaled.cellWidth; x++) {
                float x0 = static_cast<float>(x) * sourceX;
                float x1 = x0 + sourceX;
                float covered = 0;
                for (int bitY = static_cast<int>(y0); bitY < height && static_cast<float>(bitY) < y1; bitY++) {
                    float alongY = overlap(y0, y1, bitY);
                    for (int bitX = static_cast<int>(x0); bitX < GLYPH_WIDTH && static_cast<float>(bitX) < x1; bitX++) {
                        if ((rows[glyph * height + bitY] & (1 << bitX)) != 0)
                            covered += alongY * overlap(x0, x1, bitX);
                    }
                }
                auto alpha = static_cast<uint32_t>(std::lround(std::clamp(covered / (sourceX * sourceY), 0.0f, 1.0f) * 255.0f));
                pixels[static_cast<size_t>((top + y) * width + left + x)] = (alpha << 24) | 0x00FFFFFF;
            }
        }
    }
    scaled.texture = MakeTexture(width, atlasHeight, pixels.data(), Filter::LINEAR);
    return scaled;
}

// The scaled atlas for font at scaleX x scaleY pixels a unit: one made before, else made now in place of the least
// recently used; null without GPU memory for it.
const ScaledAtlas *ScaledAtlasFor(Font font, float scaleX, float scaleY)
{
    state.scaledAtlasUses++;
    ScaledAtlas *oldest = &state.scaledAtlases[0];
    for (ScaledAtlas &scaled : state.scaledAtlases) {
        if (scaled.texture != nullptr && scaled.font == font && std::fabs(scaled.scaleX - scaleX) < 0.001f && std::fabs(scaled.scaleY - scaleY) < 0.001f) {
            scaled.lastUse = state.scaledAtlasUses;
            scaled.frame = state.frames;
            return &scaled;
        }
        if (scaled.lastUse < oldest->lastUse)
            oldest = &scaled;
    }
    // Every atlas drew in this frame already: this text takes the pixel-art filter, rather than an atlas made (and another
    // dropped) every frame.
    if (oldest->texture != nullptr && oldest->frame == state.frames)
        return nullptr;
    // The atlas replaced drew in an earlier frame, whose draws may still wait for the GPU: its memory is freed after them.
    DestroyTexture(oldest->texture);
    *oldest = MakeScaledAtlas(font, scaleX, scaleY);
    oldest->lastUse = state.scaledAtlasUses;
    oldest->frame = state.frames;
    return oldest->texture != nullptr ? oldest : nullptr;
}

// The next character of UTF-8 text (as SDL_StepUTF8 reads it; a malformed sequence is U+FFFD), and moves text past it.
uint32_t StepUTF8(const char **text)
{
    auto *bytes = reinterpret_cast<const unsigned char *>(*text);
    uint32_t first = bytes[0];
    if (first < 0x80) {
        *text += first != 0 ? 1 : 0;
        return first;
    }
    int length = first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC0 ? 2 : 0;
    if (length == 0) {
        *text += 1;
        return 0xFFFD;
    }
    uint32_t character = first & (0x7F >> length);
    for (int index = 1; index < length; index++) {
        if ((bytes[index] & 0xC0) != 0x80) {
            *text += index;
            return 0xFFFD;
        }
        character = (character << 6) | (bytes[index] & 0x3F);
    }
    *text += length;
    return character;
}

// A string's glyphs as one draw: their quads gathered (AddGlyph), then written and drawn together (DrawGlyphs), so a
// string costs one pass over its characters instead of one draw's work for each.
struct GlyphBatch {
    std::vector<float> positions;
    std::vector<float> coordinates;
    std::vector<int> indexes;
};
GlyphBatch glyphBatch;

void AddGlyph(const Texture *texture, const Rect &source, const Rect &destination)
{
    auto width = static_cast<float>(texture->width);
    auto height = static_cast<float>(texture->height);
    float left = source.x / width;
    float top = source.y / height;
    float right = (source.x + source.w) / width;
    float bottom = (source.y + source.h) / height;
    float x2 = destination.x + destination.w;
    float y2 = destination.y + destination.h;
    int first = static_cast<int>(glyphBatch.positions.size() / 2);
    glyphBatch.positions.insert(glyphBatch.positions.end(), {destination.x, destination.y, x2, destination.y, x2, y2, destination.x, y2});
    glyphBatch.coordinates.insert(glyphBatch.coordinates.end(), {left, top, right, top, right, bottom, left, bottom});
    glyphBatch.indexes.insert(glyphBatch.indexes.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
}

void DrawGlyphs(const Texture *texture, Colour colour)
{
    int vertices = static_cast<int>(glyphBatch.positions.size() / 2);
    if (vertices > 0) {
        QueueAndDraw(texture, glyphBatch.positions.data(), 2 * sizeof(float), &colour, 0, glyphBatch.coordinates.data(), 2 * sizeof(float), vertices,
                     glyphBatch.indexes.data(), static_cast<int>(glyphBatch.indexes.size()), state.renderScale * state.logicalScaleX,
                     state.renderScale * state.logicalScaleY, Blend::BLEND);
    }
    glyphBatch.positions.clear();
    glyphBatch.coordinates.clear();
    glyphBatch.indexes.clear();
}

// The pixels a logical unit takes: the logical size stretched over the output inside the insets. The clip rectangle
// follows.
void UpdateLogicalScale()
{
    state.logicalScaleX = static_cast<float>(state.outputWidth - state.insets.left - state.insets.right) / state.logicalWidth;
    state.logicalScaleY = static_cast<float>(state.outputHeight - state.insets.top - state.insets.bottom) / state.logicalHeight;
    UpdatePixelClip();
}

// Fills the output outside the insets black, at the end of a frame: the scissor keeps every other draw inside them,
// and a buffer may still hold a frame drawn with smaller insets, or what was on screen before the canvas opened. It
// leaves the scissor on the whole output: Present sends the frame's scissor again after the swap.
void FillOutsideInsets()
{
    const OutputInsets insets = state.insets;
    if (insets.left == 0 && insets.top == 0 && insets.right == 0 && insets.bottom == 0)
        return;
    auto width = static_cast<float>(state.outputWidth);
    auto height = static_cast<float>(state.outputHeight);
    auto top = static_cast<float>(insets.top);
    float bottom = height - static_cast<float>(insets.bottom);
    float right = width - static_cast<float>(insets.right);
    // The bars above and below over the whole width, those at the sides between them.
    const Rect bars[4] = {{0, 0, width, top}, {0, bottom, width, height - bottom}, {0, top, static_cast<float>(insets.left), bottom - top},
                          {right, top, width - right, bottom - top}};
    float positions[4 * 8];
    for (int bar = 0; bar < 4; bar++) {
        float x2 = bars[bar].x + bars[bar].w;
        float y2 = bars[bar].y + bars[bar].h;
        const float corners[8] = {bars[bar].x, bars[bar].y, x2, bars[bar].y, x2, y2, bars[bar].x, y2};
        std::memcpy(positions + bar * 8, corners, sizeof(corners));
    }
    static constexpr int INDEXES[4 * 6] = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 8, 9, 10, 8, 10, 11, 12, 13, 14, 12, 14, 15};
    BeginDraw();
    PushScissor(0, 0, state.outputWidth, state.outputHeight);
    // The bars are in output pixels: written with no offset, no insets and no empty clip rectangle in the way.
    Point offset = std::exchange(state.offset, Point{});
    state.insets = OutputInsets{};
    bool scissorEmpty = std::exchange(state.scissorEmpty, false);
    Colour black{0, 0, 0, 1};
    QueueAndDraw(nullptr, positions, 2 * sizeof(float), &black, 0, nullptr, 0, 16, INDEXES, 24, 1.0f, 1.0f, Blend::NONE);
    state.offset = offset;
    state.insets = insets;
    state.scissorEmpty = scissorEmpty;
}

// The canvas's state once the GPU runs: the output's size, all state sent, the built-in fonts.
void Start(bool overlay)
{
    state = State{};
    state.open = true;
    state.overlay = overlay;
    state.outputWidth = static_cast<int>(gpu::GetFramebufferWidth());
    state.outputHeight = static_cast<int>(gpu::GetFramebufferHeight());
    state.logicalWidth = static_cast<float>(state.outputWidth);
    state.logicalHeight = static_cast<float>(state.outputHeight);
    static_cast<void>(gpu::ClaimState(STATE_OWNER));
    SendAllState();
    state.fontAtlases[static_cast<int>(Font::MODERN_DOS_8X8)] = MakeFontAtlas(MODERN_DOS_8X8, MODERN_DOS_8X8_GLYPHS, MODERN_DOS_8X8_HEIGHT);
    state.fontAtlases[static_cast<int>(Font::MODERN_DOS_8X16)] = MakeFontAtlas(MODERN_DOS_8X16, MODERN_DOS_8X16_GLYPHS, MODERN_DOS_8X16_HEIGHT);
}

// Whether the console offers a width x height mode at the console's refresh and 32 bits a pixel that is progressive
// or interlaced as asked.
bool IsOffered(int width, int height, bool progressive)
{
    video::ModeListPosition position;
    video::VideoMode mode;
    while (video::NextMode(position, 32, video::DEFAULT_REFRESH_HZ, &mode)) {
        if (mode.width == width && mode.height == height)
            return video::IsProgressive(mode) == progressive;
    }
    return false;
}

}  // namespace

// --- Opening and closing

bool Open()
{
    return Open(OpenSettings{});
}

bool Open(const OpenSettings &settings)
{
    if (state.open)
        return true;
    bool set = false;
    for (OutputMode mode : settings.preferredModes) {
        if (mode == OutputMode::AUTOMATIC)
            break;
        int width = mode == OutputMode::MODE_720P ? 1280 : 640;
        int height = mode == OutputMode::MODE_720P ? 720 : 480;
        if (IsOffered(width, height, mode != OutputMode::MODE_480I) && video::SetMode(width, height, 32, video::DEFAULT_REFRESH_HZ)) {
            set = true;
            break;
        }
    }
    // None of the list: 1280 x 720 when the console offers it, else 640 x 480.
    if (!set && IsOffered(1280, 720, true))
        set = video::SetMode(1280, 720, 32, video::DEFAULT_REFRESH_HZ);
    if (!set)
        set = video::SetMode(640, 480, 32, video::DEFAULT_REFRESH_HZ);
    if (!set) {
        debug::output::Print("canvas: no video mode\n");
        return false;
    }
    gpu::SetColorFormat(NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8);
    static_cast<void>(gpu::SetFramebufferCount(FRAMEBUFFERS));
    static_cast<void>(gpu::SetDepthBufferEnabled(false));
    gpu::InitializeResult started = gpu::Acquire();
    if (started != gpu::InitializeResult::SUCCESS) {
        debug::output::Print("canvas: the GPU did not start: %s\n", gpu::DescribeInitializeResult(started));
        return false;
    }
    video::SetOutputEnabled(true);
    gpu::ShowFrontBuffer();
    Start(false);
    return true;
}

bool OpenOverlay()
{
    if (state.open)
        return true;
    if (!gpu::IsAcquired()) {
        debug::output::Print("canvas: an overlay needs OpenGL or SDL's renderer started first\n");
        return false;
    }
    gpu::InitializeResult started = gpu::Acquire();
    if (started != gpu::InitializeResult::SUCCESS) {
        debug::output::Print("canvas: the GPU did not start: %s\n", gpu::DescribeInitializeResult(started));
        return false;
    }
    Start(true);
    return true;
}

bool IsOverlay()
{
    return state.open && state.overlay;
}

void Close()
{
    if (!state.open)
        return;
    ClosePush();
    static_cast<void>(gpu::WaitForFence(gpu::InsertFence(), FENCE_WAIT_MILLISECONDS));
    // The GPU has drawn everything: nothing reads the frame's textures any more.
    state.frameBlocks.clear();
    for (GpuBlock &retired : state.retiredBlocks)
        gpu::FreeMemory(retired.memory);
    state.retiredBlocks.clear();
    for (Texture *atlas : state.fontAtlases)
        DestroyTexture(atlas);
    for (ScaledAtlas &scaled : state.scaledAtlases)
        DestroyTexture(scaled.texture);
    for (std::optional<LoadedFont> &loaded : loadedFonts) {
        if (!loaded)
            continue;
        if (loaded->fallback != nullptr)
            loaded->freeFallbackGlyphs(loaded->fallback);
        DestroyTexture(loaded->atlas);
    }
    loadedFonts.clear();
    FreeVertexArena();
    for (PixelArtTable &table : state.pixelArtTables)
        FreeBlock(&table.texels);
    gpu::InvalidateState();
    gpu::Release();
    state = State{};
}

int GetOutputWidth()
{
    return state.outputWidth;
}

int GetOutputHeight()
{
    return state.outputHeight;
}

void SetLogicalSize(int width, int height)
{
    state.logicalWidth = static_cast<float>(width);
    state.logicalHeight = static_cast<float>(height);
    UpdateLogicalScale();
}

float GetLogicalWidth()
{
    return state.logicalWidth;
}

float GetLogicalHeight()
{
    return state.logicalHeight;
}

bool SetOutputInsets(int left, int top, int right, int bottom)
{
    bool leavesArea = left >= 0 && top >= 0 && right >= 0 && bottom >= 0 && left + right < state.outputWidth && top + bottom < state.outputHeight;
    if (!state.open || !leavesArea)
        return false;
    state.insets = OutputInsets{left, top, right, bottom};
    UpdateLogicalScale();
    // Draws already made keep their place: the scissor is sent after them.
    BeginDraw();
    PushCurrentScissor();
    return true;
}

OutputInsets GetOutputInsets()
{
    return state.insets;
}

void SetScale(float scale)
{
    state.renderScale = scale;
    UpdatePixelClip();
    if (!state.clipEnabled)
        return;
    BeginDraw();
    PushCurrentScissor();
}

void SetOffset(float x, float y)
{
    state.offset = Point{x, y};
}

Point GetOffset()
{
    return state.offset;
}

void SetClip(const ClipRect *clip)
{
    state.clipEnabled = clip != nullptr;
    if (clip != nullptr)
        state.clip = *clip;
    UpdatePixelClip();
    BeginDraw();
    PushCurrentScissor();
}

bool GetClip(ClipRect *clip)
{
    if (!state.clipEnabled)
        return false;
    *clip = state.clip;
    return true;
}

// --- Drawing

void DrawGeometry(const Texture *texture, const Vertex *vertices, int vertexCount, const int *indexes, int indexCount, Blend blend)
{
    QueueAndDraw(texture, &vertices->position.x, sizeof(Vertex), &vertices->colour, sizeof(Vertex), &vertices->textureCoordinate.x, sizeof(Vertex),
                 vertexCount, indexes, indexCount, state.renderScale * state.logicalScaleX, state.renderScale * state.logicalScaleY, blend);
}

namespace {

// FillRects and FillRectsSnapped: the rectangles as quads, scaled as SDL_RenderFillRects scales them (the rectangle
// first, then its corners), and with snapped on whole output pixels.
void FillScaledRects(const Rect *rects, int count, Colour colour, Blend blend, bool snapped)
{
    float scaleX = state.renderScale * state.logicalScaleX;
    float scaleY = state.renderScale * state.logicalScaleY;
    // The part of the offset that is not whole pixels, which QueueAndDraw adds after this (the insets are whole).
    float moveX = state.offset.x * state.logicalScaleX;
    float moveY = state.offset.y * state.logicalScaleY;
    // Reused from call to call, so filling rectangles allocates nothing once they have grown.
    static std::vector<float> positions;
    static std::vector<int> indexes;
    positions.clear();
    indexes.clear();
    for (int index = 0; index < count; index++) {
        float x = rects[index].x * scaleX;
        float y = rects[index].y * scaleY;
        float w = rects[index].w * scaleX;
        float h = rects[index].h * scaleY;
        if (snapped) {
            x = std::round(x + moveX) - moveX;
            y = std::round(y + moveY) - moveY;
            w = w > 0 ? std::max(1.0f, std::round(w)) : 0;
            h = h > 0 ? std::max(1.0f, std::round(h)) : 0;
        }
        positions.insert(positions.end(), {x, y, x + w, y, x + w, y + h, x, y + h});
        int first = index * 4;
        indexes.insert(indexes.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    }
    QueueAndDraw(nullptr, positions.data(), 2 * sizeof(float), &colour, 0, nullptr, 0, count * 4, indexes.data(), count * 6, 1.0f, 1.0f, blend);
}

}  // namespace

void FillRects(const Rect *rects, int count, Colour colour, Blend blend)
{
    FillScaledRects(rects, count, colour, blend, false);
}

void FillRectsSnapped(const Rect *rects, int count, Colour colour, Blend blend)
{
    FillScaledRects(rects, count, colour, blend, true);
}

Point GetPixelsPerLogicalUnit()
{
    return Point{state.logicalScaleX, state.logicalScaleY};
}

void DrawLine(float x1, float y1, float x2, float y2, Colour colour, Blend blend)
{
    // As SDL_RenderLines with a logical size: a pixel-sized quad at each end, scaled, and the segment between them.
    float scaleX = state.renderScale * state.logicalScaleX;
    float scaleY = state.renderScale * state.logicalScaleY;
    Point p{x1 * scaleX, y1 * scaleY};
    Point q{x2 * scaleX, y2 * scaleY};
    const float positions[16] = {p.x, p.y, p.x + scaleX, p.y, p.x + scaleX, p.y + scaleY, p.x, p.y + scaleY,
                                 q.x, q.y, q.x + scaleX, q.y, q.x + scaleX, q.y + scaleY, q.x, q.y + scaleY};
    // SDL's order: the first point's quad, the second's, then the segment.
    static std::vector<int> indexes;
    indexes.assign({0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7});
    auto triangle = [](int first, int second, int third) {
        indexes.insert(indexes.end(), {first, second, third});
    };
    if (p.y == q.y) {
        if (p.x < q.x) {
            triangle(1, 4, 7);
            triangle(1, 7, 2);
        } else {
            triangle(5, 0, 3);
            triangle(5, 3, 6);
        }
    } else if (p.x == q.x) {
        if (p.y < q.y) {
            triangle(2, 5, 4);
            triangle(2, 4, 3);
        } else {
            triangle(6, 1, 0);
            triangle(6, 0, 7);
        }
    } else if (p.y < q.y) {
        if (p.x < q.x) {
            triangle(1, 5, 4);
            triangle(1, 4, 2);
            triangle(2, 4, 7);
            triangle(2, 7, 3);
        } else {
            triangle(4, 0, 5);
            triangle(5, 0, 3);
            triangle(5, 3, 6);
            triangle(6, 3, 2);
        }
    } else if (p.x < q.x) {
        triangle(0, 4, 7);
        triangle(0, 7, 1);
        triangle(1, 7, 6);
        triangle(1, 6, 2);
    } else {
        triangle(6, 5, 1);
        triangle(6, 1, 0);
        triangle(7, 6, 0);
        triangle(7, 0, 3);
    }
    QueueAndDraw(nullptr, positions, 2 * sizeof(float), &colour, 0, nullptr, 0, 8, indexes.data(), static_cast<int>(indexes.size()), 1.0f, 1.0f,
                 blend);
}

Texture *CreateTexture(int width, int height, const uint32_t *pixels, Filter filter)
{
    return MakeTexture(width, height, pixels, filter);
}

Texture *MakeCompressedTexture(const image::CompressedImageView &image)
{
    bool powersOfTwo = std::has_single_bit(image.width) && std::has_single_bit(image.height);
    if (image.blocks == nullptr || image.faceCount != 1 || image.levelCount == 0 || !powersOfTwo) {
        debug::output::Print("canvas: a compressed texture is one image with sides that are powers of two\n");
        return nullptr;
    }
    // The levels follow each other in the image as the GPU reads them: largest first, each one's blocks row by row.
    image::CompressedLevel first = image::FindLevel(image, 0, 0);
    image::CompressedLevel last = image::FindLevel(image, 0, image.levelCount - 1);
    if (first.blocks == nullptr || last.blocks == nullptr)
        return nullptr;
    auto bytes = static_cast<size_t>(last.blocks + last.bytes - first.blocks);
    auto *texture = new Texture{};
    texture->width = static_cast<int>(image.width);
    texture->height = static_cast<int>(image.height);
    texture->levels = image.levelCount;
    switch (image.format) {
    case image::CompressedFormat::DXT1:
    case image::CompressedFormat::DXT1_WITH_ALPHA:
        texture->format = gpu::TextureFormat::DXT1;
        break;
    case image::CompressedFormat::DXT3:
        texture->format = gpu::TextureFormat::DXT3;
        break;
    case image::CompressedFormat::DXT5:
        texture->format = gpu::TextureFormat::DXT5;
        break;
    }
    texture->texels = AllocateBlock(bytes, TEXTURE_ALIGNMENT);
    if (texture->texels.memory == nullptr) {
        delete texture;
        return nullptr;
    }
    std::memcpy(texture->texels.memory, first.blocks, bytes);
    return texture;
}

Texture *CreateCompressedTexture(const image::CompressedImage &image)
{
    return MakeCompressedTexture(image::ViewOf(image));
}

bool SetTextureWrap(Texture *texture, Wrap wrap)
{
    if (texture == nullptr || (wrap == Wrap::REPEAT && texture->levels == 0))
        return false;
    texture->repeats = wrap == Wrap::REPEAT;
    // Bound again with its new addressing at its next draw.
    for (const Texture *&active : state.activeTextures) {
        if (active == texture)
            active = nullptr;
    }
    return true;
}

bool UpdateTextureArea(Texture *texture, int x, int y, int width, int height, const uint32_t *pixels)
{
    bool inside = texture != nullptr && pixels != nullptr && x >= 0 && y >= 0 && width > 0 && height > 0 && x + width <= texture->width &&
                  y + height <= texture->height;
    if (!inside || texture->format != gpu::TextureFormat::A8R8G8B8)
        return false;
    // Draws already sent read the texture when the GPU reaches them.
    FlushPendingDraw();
    ClosePush();
    static_cast<void>(gpu::WaitForFence(gpu::InsertFence(), FENCE_WAIT_MILLISECONDS));
    WriteTexels(texture, x, y, width, height, pixels);
    return true;
}

bool UpdateTexture(Texture *texture, const uint32_t *pixels)
{
    return texture != nullptr && UpdateTextureArea(texture, 0, 0, texture->width, texture->height, pixels);
}

void DestroyTexture(Texture *texture)
{
    if (texture == nullptr)
        return;
    for (const Texture *&active : state.activeTextures) {
        if (active == texture)
            active = nullptr;
    }
    FreeBlock(&texture->texels);
    delete texture;
}

int GetTextureWidth(const Texture *texture)
{
    return texture != nullptr ? texture->width : 0;
}

int GetTextureHeight(const Texture *texture)
{
    return texture != nullptr ? texture->height : 0;
}

void DrawTextureRegion(const Texture *texture, const Rect &source, const Rect &destination, Colour colour, Blend blend)
{
    if (texture == nullptr)
        return;
    // The part of source inside the texture, as SDL_RenderTexture draws a source rectangle.
    auto width = static_cast<float>(texture->width);
    auto height = static_cast<float>(texture->height);
    float left = std::clamp(source.x, 0.0f, width);
    float top = std::clamp(source.y, 0.0f, height);
    float right = std::clamp(source.x + source.w, 0.0f, width);
    float bottom = std::clamp(source.y + source.h, 0.0f, height);
    if (right <= left || bottom <= top)
        return;
    float minimumX = destination.x;
    float minimumY = destination.y;
    float maximumX = destination.x + destination.w;
    float maximumY = destination.y + destination.h;
    const float positions[8] = {minimumX, minimumY, maximumX, minimumY, maximumX, maximumY, minimumX, maximumY};
    const float coordinates[8] = {left / width, top / height, right / width, top / height, right / width, bottom / height, left / width, bottom / height};
    static constexpr int INDEXES[6] = {0, 1, 2, 0, 2, 3};
    QueueAndDraw(texture, positions, 2 * sizeof(float), &colour, 0, coordinates, 2 * sizeof(float), 4, INDEXES, 6, state.renderScale * state.logicalScaleX,
                 state.renderScale * state.logicalScaleY, blend);
}

void DrawTexture(const Texture *texture, const Rect &destination, Colour colour, Blend blend)
{
    DrawTextureRegion(texture, Rect{0, 0, static_cast<float>(texture->width), static_cast<float>(texture->height)}, destination, colour, blend);
}

float GetPixelsPerUnit()
{
    return state.logicalScaleY;
}

std::optional<Font> AddLoadedFont(const LoadedFont &font)
{
    for (size_t index = 0; index < loadedFonts.size(); index++) {
        if (!loadedFonts[index]) {
            loadedFonts[index] = font;
            return static_cast<Font>(FONT_COUNT + index);
        }
    }
    if (FONT_COUNT + loadedFonts.size() > 255)
        return std::nullopt;
    loadedFonts.push_back(font);
    return static_cast<Font>(FONT_COUNT + loadedFonts.size() - 1);
}

LoadedFont *FindLoadedFontToChange(Font font)
{
    return const_cast<LoadedFont *>(FindLoadedFont(font));
}

uint32_t GetFrameNumber()
{
    return state.frames;
}

void WriteTexels(Texture *texture, int x, int y, int width, int height, const uint32_t *pixels)
{
    // A glyph drawn earlier in the frame may still wait: its vertices are written, the texture is only read by the GPU.
    for (int row = 0; row < height; row++)
        std::memcpy(texture->texels.memory + (y + row) * texture->pitch + x * 4, pixels + row * width, static_cast<size_t>(width) * 4);
}

void UnloadFont(Font font)
{
    const LoadedFont *loaded = FindLoadedFont(font);
    if (loaded == nullptr)
        return;
    if (loaded->fallback != nullptr)
        loaded->freeFallbackGlyphs(loaded->fallback);
    DestroyTexture(loaded->atlas);
    loadedFonts[static_cast<size_t>(font) - FONT_COUNT].reset();
}

void PrepareGlyphs(Font font, const char *text)
{
    const LoadedFont *loaded = FindLoadedFont(font);
    if (loaded == nullptr || text == nullptr)
        return;
    for (uint32_t character = StepUTF8(&text); character != 0; character = StepUTF8(&text)) {
        FallbackGlyph found;
        static_cast<void>(FindFallbackGlyph(*loaded, character, true, &found));
    }
}

bool SetLetterSpacing(Font font, float units)
{
    LoadedFont *loaded = FindLoadedFontToChange(font);
    if (loaded == nullptr)
        return false;
    loaded->letterSpacing = SnapLetterSpacing(units, loaded->pixelsPerUnit);
    return true;
}

float GetLetterSpacing(Font font)
{
    const LoadedFont *loaded = FindLoadedFont(font);
    return loaded != nullptr ? loaded->letterSpacing / loaded->pixelsPerUnit : 0;
}

float GetFontHeight(Font font)
{
    if (const LoadedFont *loaded = FindLoadedFont(font))
        return loaded->height;
    return font == Font::MODERN_DOS_8X16 ? MODERN_DOS_8X16_HEIGHT : MODERN_DOS_8X8_HEIGHT;
}

float MeasureText(const char *text, Font font)
{
    const LoadedFont *loaded = FindLoadedFont(font);
    float width = 0;
    for (uint32_t character = StepUTF8(&text); character != 0; character = StepUTF8(&text)) {
        FallbackGlyph fallback;
        if (loaded == nullptr)
            width += GLYPH_WIDTH;
        else if (FindFallbackGlyph(*loaded, character, false, &fallback))
            width += GetPenStep(*loaded, fallback.glyph);
        else
            width += GetPenStep(*loaded, LoadedGlyphOf(*loaded, character));
    }
    return width;
}

void DrawText(float x, float y, Colour colour, const char *text, Font font)
{
    // SDL_RenderDebugText: the draw colour as bytes (truncated), the atlas modulated by them.
    auto byte = [](float value) {
        return static_cast<float>(static_cast<uint8_t>(value * 255.0f)) / 255.0f;
    };
    Colour modulation{byte(colour.r), byte(colour.g), byte(colour.b), byte(colour.a)};
    if (const LoadedFont *loaded = FindLoadedFont(font)) {
        // Each glyph where FreeType placed it from the pen on the baseline, at the size it was drawn (one texel a pixel).
        float pen = x;
        float baseline = y + loaded->ascent;
        // A run of glyphs from one atlas is one draw: the font's own, or its fallback's for the characters it lacks.
        const Texture *atlas = loaded->atlas;
        for (uint32_t character = StepUTF8(&text); character != 0; character = StepUTF8(&text)) {
            FallbackGlyph fallback;
            bool fromFallback = FindFallbackGlyph(*loaded, character, true, &fallback);
            const LoadedGlyph &glyph = fromFallback ? fallback.glyph : LoadedGlyphOf(*loaded, character);
            const Texture *glyphAtlas = fromFallback ? fallback.atlas : loaded->atlas;
            float unit = loaded->pixelsPerUnit;
            if (glyph.width > 0 && glyph.height > 0) {
                if (glyphAtlas != atlas) {
                    DrawGlyphs(atlas, modulation);
                    atlas = glyphAtlas;
                }
                AddGlyph(atlas, Rect{glyph.x, glyph.y, glyph.width, glyph.height},
                         Rect{pen + glyph.left / unit, baseline - glyph.top / unit, glyph.width / unit, glyph.height / unit});
            }
            pen += GetPenStep(*loaded, glyph);
        }
        DrawGlyphs(atlas, modulation);
        return;
    }
    const Texture *atlas = state.fontAtlases[static_cast<int>(font) < FONT_COUNT ? static_cast<int>(font) : 0];
    if (atlas == nullptr)
        return;
    const int glyphs = font == Font::MODERN_DOS_8X16 ? MODERN_DOS_8X16_GLYPHS : MODERN_DOS_8X8_GLYPHS;
    const float height = GetFontHeight(font);
    // Magnified text comes from an atlas drawn at its pixel scale, each glyph on whole pixels, one texel a pixel.
    float scaleX = state.renderScale * state.logicalScaleX;
    float scaleY = state.renderScale * state.logicalScaleY;
    bool magnified = (std::fabs(scaleX - 1) > 0.01f || std::fabs(scaleY - 1) > 0.01f) && std::max(scaleX, scaleY) <= LARGEST_ATLAS_SCALE;
    const ScaledAtlas *scaled = magnified ? ScaledAtlasFor(font, std::round(scaleX * 1000) / 1000, std::round(scaleY * 1000) / 1000) : nullptr;
    if (scaled != nullptr) {
        auto cellWidth = static_cast<float>(scaled->cellWidth);
        auto cellHeight = static_cast<float>(scaled->cellHeight);
        float top = std::round(y * scaleY) / scaleY;
        float cursor = x;
        for (uint32_t character = StepUTF8(&text); character != 0; character = StepUTF8(&text)) {
            uint32_t glyph = character;
            if (!(glyph <= 32 || (glyph >= 127 && glyph <= 160))) {
                glyph = glyph > 255 ? static_cast<uint32_t>(glyphs - 1) : glyph < 127 ? glyph - 33 : glyph - 67;
                float sourceX = static_cast<float>((glyph % GLYPHS_PER_ROW) * (scaled->cellWidth + 2) + 1);
                float sourceY = static_cast<float>(glyph / GLYPHS_PER_ROW) * (cellHeight + 2) + 1;
                float left = std::round(cursor * scaleX) / scaleX;
                AddGlyph(scaled->texture, Rect{sourceX, sourceY, cellWidth, cellHeight}, Rect{left, top, cellWidth / scaleX, cellHeight / scaleY});
            }
            cursor += GLYPH_WIDTH;
        }
        DrawGlyphs(scaled->texture, modulation);
        return;
    }
    float cursor = x;
    for (uint32_t character = StepUTF8(&text); character != 0; character = StepUTF8(&text)) {
        uint32_t glyph = character;
        bool blank = glyph <= 32 || (glyph >= 127 && glyph <= 160);
        if (!blank) {
            // The tables hold 33 to 126, then 161 to 255, then the glyph for any other character.
            if (glyph > 255)
                glyph = static_cast<uint32_t>(glyphs - 1);
            else if (glyph < 127)
                glyph -= 33;
            else
                glyph -= 67;
            float sourceX = static_cast<float>((glyph % GLYPHS_PER_ROW) * (GLYPH_WIDTH + 2) + 1);
            float sourceY = static_cast<float>(glyph / GLYPHS_PER_ROW) * (height + 2) + 1;
            AddGlyph(atlas, Rect{sourceX, sourceY, GLYPH_WIDTH, height}, Rect{cursor, y, GLYPH_WIDTH, height});
        }
        cursor += GLYPH_WIDTH;
    }
    DrawGlyphs(atlas, modulation);
}

// --- Presenting

FrameStatistics GetFrameStatistics()
{
    return state.lastFrame;
}

void Present()
{
    if (!state.open)
        return;
    // An overlay leaves the output outside the insets to the title's own frame.
    if (!state.overlay)
        FillOutsideInsets();
    ClosePush();
    FenceFrame();
    state.lastFrame = state.thisFrame;
    state.thisFrame = FrameStatistics{};
    state.frames++;
    if (state.overlay) {
        // The title's swap moves the back buffer: every client sends its state again, the canvas its target too.
        state.frameResolved = false;
        gpu::InvalidateState();
        return;
    }
    auto sameBuffer = [](const uint32_t *first, const uint32_t *second) {
        return (reinterpret_cast<uintptr_t>(first) & 0x03FFFFFF) == (reinterpret_cast<uintptr_t>(second) & 0x03FFFFFF);
    };
    auto waitWhile = [](auto condition) {
        for (int wait = 0; wait < MAXIMUM_FLIP_WAIT && condition(); wait++)
            gpu::WaitForVerticalBlank();
    };
    uint32_t *presented = gpu::GetBackBuffer();
    profile::BeginWait("swap");
    waitWhile([] {
        return !gpu::detail::FinishEngineFrame();
    });
    waitWhile([sameBuffer] {
        return gpu::GetFramebufferCount() > 1 && sameBuffer(gpu::GetFrontBuffer(), gpu::GetBackBuffer());
    });
    waitWhile([sameBuffer, presented] {
        return !sameBuffer(gpu::GetFrontBuffer(), presented);
    });
    profile::EndWait("swap");
    profile::EndFrame();
    // FinishFrame targeted the next back buffer: the viewport and scissor are sent again. The block is closed again, so
    // another client (a video played between frames) never pushes into the middle of it.
    BeginDraw();
    push.SetViewportOffset(0.0f, 0.0f, 0.0f, 0.0f);
    PushCurrentScissor();
    ClosePush();
}

bool ReadFrame(uint32_t *pixels, int width, int height)
{
    if (!state.open || state.overlay || pixels == nullptr || width != state.outputWidth || height != state.outputHeight || state.frames == 0)
        return false;
    // The frame shown was drawn by methods the GPU may still be working through.
    ClosePush();
    gpu::WaitForIdle();
    const uint32_t *front = gpu::GetFrontBuffer();
    if (front == nullptr)
        return false;
    size_t pitch = gpu::GetFramebufferPitch() / sizeof(uint32_t);
    for (int row = 0; row < height; row++) {
        // A line at a time out of the write-combined view, then its alpha set: the buffer's own is not a picture's.
        uint32_t *line = pixels + static_cast<size_t>(row) * static_cast<size_t>(width);
        std::memcpy(line, front + static_cast<size_t>(row) * pitch, static_cast<size_t>(width) * sizeof(uint32_t));
        for (int column = 0; column < width; column++)
            line[column] |= 0xFF000000;
    }
    return true;
}

}  // namespace xodk::graphics::canvas
