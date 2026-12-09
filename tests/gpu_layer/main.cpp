// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The GPU layer's tests: the push buffer ring, fences, the GPU heap, render targets, the depth formats, YUY2 and UYVY
// sampling, sharing the GPU, one to three colour buffers with and without a depth-stencil buffer, and a 720-pixel-wide
// mode. Each check prints PASS or FAIL to the debug output ("gpu_layer: PASS ..."), and the status screen
// (tests/common/test_status.hpp) shows the progress whenever the GPU's frames are not on the display; then the title
// waits so the screen can be captured. Where xemu is known to differ from the NV2A, the difference is printed as an
// XEMU-DEVIATION line instead of a failure.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <map>
#include <xodk.hpp>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "test_status.hpp"

namespace status = tests::status;
using namespace xodk::graphics;

namespace {

int failures = 0;

void Report(bool passed, const char *check, const std::string &detail)
{
    if (!passed)
        failures++;
    status::Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, "gpu_layer: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail.c_str());
}

// A known difference between xemu and the NV2A (the check expects the hardware's behaviour): reported, not failed.
void ReportXemuDeviation(const char *check, const std::string &detail)
{
    status::Report(status::Verdict::DEVIATION, "gpu_layer: XEMU-DEVIATION %s %s\n", check, detail.c_str());
}

std::string Format(const char *format, unsigned long long first, unsigned long long second = 0)
{
    char text[128];
    std::snprintf(text, sizeof(text), format, first, second);
    return text;
}

// A pixel of a 32-bit surface, read by the CPU (after the GPU is idle).
uint32_t PixelAt(const void *surface, uint32_t pitch, uint32_t x, uint32_t y)
{
    const auto *line = static_cast<const uint8_t *>(surface) + static_cast<size_t>(y) * pitch;
    return reinterpret_cast<const volatile uint32_t *>(line)[x];
}

// T0.1: 10 MB of blocks (harmless state methods and clears) through a 512 KB ring, then a final clear read back.
void TestPushBufferRing()
{
    constexpr size_t BLOCK_WORDS = 1024;
    constexpr size_t TOTAL_BYTES = 10 * 1024 * 1024;
    size_t written = 0;
    uint32_t blocks = 0;
    while (written < TOTAL_BYTES) {
        gpu::PushBuffer push = gpu::Reserve(BLOCK_WORDS);
        for (size_t word = 0; word + 2 <= BLOCK_WORDS - 8; word += 2)
            push.Method(NV097_SET_ALPHA_REF, 0);
        gpu::EndPush(push);
        written += BLOCK_WORDS * 4;
        blocks++;
        if (blocks % 256 == 0)
            gpu::Fill(0, 0, 64, 64, 0xFF000000 | blocks);
    }
    gpu::Fill(0, 0, 64, 64, 0xFF336699);
    gpu::WaitForIdle();
    uint32_t pixel = PixelAt(gpu::GetBackBuffer(), gpu::GetFramebufferPitch(), 10, 10);
    std::string detail = Format("%llu blocks (~%llu passes round the ring)", blocks, TOTAL_BYTES / (512 * 1024));
    Report(pixel == 0xFF336699, "T0.1 ring", detail + Format(", pixel %08llx", pixel));
}

// T0.2: fences pass in order, and waiting on a fence never inserted times out.
void TestFences()
{
    uint32_t first = gpu::InsertFence();
    for (int block = 0; block < 64; block++)
        gpu::Fill(0, 0, 320, 240, 0xFF000000 | static_cast<uint32_t>(block));
    uint32_t second = gpu::InsertFence();
    bool ordered = second != first && gpu::GetLastFence() == second;
    bool waited = gpu::WaitForFence(second, 2000);
    bool firstPassed = gpu::HasPassed(first);
    Report(ordered && waited && firstPassed, "T0.2 fences", Format("first %llu second %llu", first, second) + (waited ? " passed" : " NOT passed"));

    auto started = std::chrono::steady_clock::now();
    bool passedFuture = gpu::WaitForFence(gpu::GetLastFence() + 5, 50);
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    Report(!passedFuture && elapsed >= 45, "T0.2 fence timeout", Format("returned %llu after %llu ms", passedFuture, static_cast<unsigned long long>(elapsed)));
}

// T0.3: 100,000 random allocations and frees (some freed after a fence): every block aligned, none overlapping, and the
// heap empty again at the end.
void TestHeap()
{
    std::mt19937 random(1234);
    struct Live {
        uintptr_t address;
        size_t bytes;
    };
    std::vector<Live> live;
    std::map<uintptr_t, size_t> ranges;
    bool aligned = true;
    bool separate = true;
    uint32_t operations = 0;
    for (; operations < 100000; operations++) {
        bool allocate = live.empty() || (random() % 100) < 55;
        if (allocate && live.size() < 2000) {
            size_t bytes = 64 + random() % (random() % 8 == 0 ? 256 * 1024 : 4096);
            size_t alignment = size_t{64} << (random() % 7);
            void *memory = gpu::AllocateMemory(bytes, alignment);
            if (memory == nullptr)
                continue;
            auto address = reinterpret_cast<uintptr_t>(memory);
            if ((address & (alignment - 1)) != 0)
                aligned = false;
            auto next = ranges.lower_bound(address);
            if (next != ranges.end() && next->first < address + bytes)
                separate = false;
            if (next != ranges.begin() && std::prev(next)->first + std::prev(next)->second > address)
                separate = false;
            ranges.emplace(address, bytes);
            live.push_back(Live{address, bytes});
            continue;
        }
        size_t index = random() % live.size();
        Live entry = live[index];
        live[index] = live.back();
        live.pop_back();
        ranges.erase(entry.address);
        if (random() % 4 == 0)
            gpu::FreeMemoryAfter(reinterpret_cast<void *>(entry.address), gpu::InsertFence());
        else
            gpu::FreeMemory(reinterpret_cast<void *>(entry.address));
    }
    gpu::MemoryStatistics during = gpu::GetMemoryStatistics();
    for (const Live &entry : live)
        gpu::FreeMemory(reinterpret_cast<void *>(entry.address));
    gpu::WaitForFence(gpu::InsertFence(), 2000);
    // An allocation collects the frees whose fences have passed.
    gpu::FreeMemory(gpu::AllocateMemory(64));
    gpu::MemoryStatistics after = gpu::GetMemoryStatistics();
    Report(aligned && separate, "T0.3 heap blocks", std::string(aligned ? "aligned" : "MISALIGNED") + (separate ? ", separate" : ", OVERLAPPING"));
    Report(after.usedBytes == 0 && after.allocationCount == 0 && after.pendingFreeBytes == 0, "T0.3 heap empty",
           Format("peak reserved %llu KB in %llu regions", during.reservedBytes / 1024, during.regionCount)
               + Format(", now %llu KB in %llu regions", after.reservedBytes / 1024, after.regionCount));
}

// T0.4: drawing into a target in heap memory (with the GPU's depth buffer, then with its own Z16 one), and back.
void TestRenderTargets()
{
    constexpr uint32_t SIDE = 256;
    constexpr uint32_t PITCH = SIDE * 4;
    void *color = gpu::AllocateMemory(PITCH * SIDE, 4096);
    void *depth = gpu::AllocateMemory(SIDE * 2 * SIDE, 4096);
    gpu::RenderTarget target;
    target.color = color;
    target.width = SIDE;
    target.height = SIDE;
    target.colorPitch = PITCH;
    bool set = gpu::SetRenderTarget(target);
    gpu::Fill(0, 0, SIDE, SIDE, 0xFF00FF00);
    gpu::WaitForIdle();
    uint32_t pixel = PixelAt(color, PITCH, 100, 100);
    Report(set && pixel == 0xFF00FF00, "T0.4 offscreen target", Format("set %llu, pixel %08llx", set, pixel));

    target.depthStencil = depth;
    target.depthFormat = NV097_SET_SURFACE_FORMAT_ZETA_Z16;
    target.depthPitch = SIDE * 2;
    bool setDepth = gpu::SetRenderTarget(target);
    gpu::FillDepthStencil(NV097_SET_SURFACE_FORMAT_ZETA_Z16, 0x1234, 0, 0, 0, SIDE, SIDE);
    gpu::WaitForIdle();
    auto depthValue = static_cast<const volatile uint16_t *>(depth)[SIDE * 10 + 10];
    Report(setDepth && depthValue == 0x1234, "T0.4 Z16 target", Format("set %llu, depth %04llx", setDepth, depthValue));

    gpu::RenderTarget invalid = target;
    invalid.colorPitch = 100;
    Report(!gpu::SetRenderTarget(invalid), "T0.4 invalid pitch refused", "");

    gpu::TargetBackBuffer();
    gpu::Fill(0, 0, 64, 64, 0xFF0000FF);
    gpu::WaitForIdle();
    uint32_t back = PixelAt(gpu::GetBackBuffer(), gpu::GetFramebufferPitch(), 5, 5);
    Report(back == 0xFF0000FF, "T0.4 back to the back buffer", Format("pixel %08llx", back));
    gpu::FreeMemoryAfter(color, gpu::InsertFence());
    gpu::FreeMemoryAfter(depth, gpu::GetLastFence());
}

// YUY2 and UYVY textures sampled through a pass-through combiner (r0 = t0), with CONTROL0's YCbCr conversion off and
// on, and an A8R8G8B8 texture with it on. Every texel is RGB (200, 60, 120) in BT.601 limited range (Y 109, Cb 134, Cr
// 185). Off, the NV2A returns the raw components (red = Y, green = Cb, blue = Cr); on, it converts them to RGB, and
// RGB textures in the same draw too (the A8R8G8B8 read is printed as INFO). xemu converts YUV textures whatever CONTROL0 says, so a raw read that comes back as
// RGB is an XEMU-DEVIATION line.
namespace ycbcr {

constexpr uint8_t LUMA = 109;
constexpr uint8_t BLUE_DIFFERENCE = 134;
constexpr uint8_t RED_DIFFERENCE = 185;
constexpr uint32_t RGB_COLOR = 0xFFC83C78;  // (200, 60, 120)
constexpr uint32_t PLAIN_COLOR = 0xFF4080C0;
constexpr int CONVERSION_TOLERANCE = 6;
constexpr int RAW_TOLERANCE = 1;

// A 32 x 16 linear texture: 64-byte rows at a 128-byte aligned address, as the NV2A requires.
constexpr uint32_t TEXTURE_WIDTH = 32;
constexpr uint32_t TEXTURE_HEIGHT = 16;
constexpr uint32_t TEXTURE_PITCH = 64;
constexpr size_t TEXTURE_ALIGNMENT = 128;

// Where the squares are drawn in the back buffer, and their size.
constexpr int SQUARE_SIZE = 32;
constexpr int SQUARE_TOP = 300;

constexpr const char *VERTEX_PROGRAM = R"(vs.1.1
mov oPos, v0
mov oT0, v9
)";

constexpr const char *PIXEL_SETUP = R"(ps.1.1
tex t0
mov r0, t0
)";

struct [[gnu::packed]] QuadVertex {
    float position[4];
    float textureCoordinates[4];
};

// The whole viewport (clip space) with the whole texture (texel coordinates, as a linear texture takes them).
constexpr QuadVertex QUAD[4] = {
    {{-1.0f, 1.0f, 0.5f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}},
    {{1.0f, 1.0f, 0.5f, 1.0f}, {static_cast<float>(TEXTURE_WIDTH), 0.0f, 0.0f, 1.0f}},
    {{1.0f, -1.0f, 0.5f, 1.0f}, {static_cast<float>(TEXTURE_WIDTH), static_cast<float>(TEXTURE_HEIGHT), 0.0f, 1.0f}},
    {{-1.0f, -1.0f, 0.5f, 1.0f}, {0.0f, static_cast<float>(TEXTURE_HEIGHT), 0.0f, 1.0f}},
};

struct Color {
    int red;
    int green;
    int blue;
};

Color ColorOf(uint32_t pixel)
{
    return Color{static_cast<int>((pixel >> 16) & 0xFF), static_cast<int>((pixel >> 8) & 0xFF), static_cast<int>(pixel & 0xFF)};
}

bool Near(const Color &color, const Color &expected, int tolerance)
{
    return std::abs(color.red - expected.red) <= tolerance && std::abs(color.green - expected.green) <= tolerance
           && std::abs(color.blue - expected.blue) <= tolerance;
}

std::string Describe(const Color &color)
{
    char text[48];
    std::snprintf(text, sizeof(text), "sampled (%d, %d, %d)", color.red, color.green, color.blue);
    return text;
}

// A linear texture filled with pattern four bytes at a time (two YUV pixels, or one A8R8G8B8 pixel).
void *CreateTexture(const uint8_t (&pattern)[4])
{
    auto *texels = static_cast<uint8_t *>(gpu::AllocateMemory(TEXTURE_PITCH * TEXTURE_HEIGHT, TEXTURE_ALIGNMENT));
    if (texels == nullptr)
        return nullptr;
    for (uint32_t offset = 0; offset < TEXTURE_PITCH * TEXTURE_HEIGHT; offset += 4)
        std::memcpy(texels + offset, pattern, sizeof(pattern));
    return texels;
}

// Draws texture (in format) into the square at column with the conversion on or off, and reads its centre back.
Color DrawSquare(void *texture, gpu::TextureFormat format, bool convert, int column, const QuadVertex *vertices)
{
    int left = SQUARE_SIZE + column * 2 * SQUARE_SIZE;
    gpu::SetViewport(left, SQUARE_TOP, SQUARE_SIZE, SQUARE_SIZE, 0.0f, 1.0f);
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetTextureOffset(0, gpu::PhysicalAddressOf(texture))
        .SetTextureFormat(0, 2, false, gpu::BorderSource::COLOR, 2, format, 1, 0, 0, 0)
        .SetTextureControl0(0, true, 0, 0)
        .SetTexturePitch(0, TEXTURE_PITCH)
        .SetTextureImageRectangle(0, TEXTURE_WIDTH, TEXTURE_HEIGHT)
        .SetTextureFilter(0, 0, gpu::ConvolutionKernel::GAUSSIAN_3, gpu::TextureFilter::NEAREST, gpu::TextureFilter::NEAREST, false, false, false,
                          false)
        .SetTextureAddress(0, gpu::TextureAddress::CLAMP_TO_EDGE, false, gpu::TextureAddress::CLAMP_TO_EDGE, false,
                           gpu::TextureAddress::CLAMP_TO_EDGE, false, false)
        .SetControl0(true, false, true, true, convert)
        .SetVertexArrayFormat(gpu::VertexAttribute::POSITION, gpu::VertexFormat::FLOAT, 4, sizeof(QuadVertex))
        .SetVertexArrayOffset(gpu::VertexAttribute::POSITION, gpu::PhysicalAddressOf(vertices[0].position))
        .SetVertexArrayFormat(gpu::VertexAttribute::TEXTURE0, gpu::VertexFormat::FLOAT, 4, sizeof(QuadVertex))
        .SetVertexArrayOffset(gpu::VertexAttribute::TEXTURE0, gpu::PhysicalAddressOf(vertices[0].textureCoordinates));
    gpu::EndPush(push);
    gpu::DrawArrays(gpu::Primitive::QUADS, 0, 4);
    gpu::WaitForIdle();
    return ColorOf(PixelAt(gpu::GetBackBuffer(), gpu::GetFramebufferPitch(), static_cast<uint32_t>(left + SQUARE_SIZE / 2),
                           static_cast<uint32_t>(SQUARE_TOP + SQUARE_SIZE / 2)));
}

// The fixed state the squares are drawn with: no depth, stencil, alpha test, blending or culling, every attribute off.
void SetDrawingState()
{
    constexpr uint32_t VERTEX_ATTRIBUTES = 16;
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetDepthTestEnabled(false)
        .SetDepthMask(false)
        .SetStencilTestEnabled(false)
        .SetAlphaTestEnabled(false)
        .SetBlendEnabled(false)
        .SetCullFaceEnabled(false)
        .SetColorMask(gpu::COLOR_MASK_RED | gpu::COLOR_MASK_GREEN | gpu::COLOR_MASK_BLUE | gpu::COLOR_MASK_ALPHA);
    gpu::EndPush(push);
    push = gpu::BeginPush();
    for (uint32_t attribute = 0; attribute < VERTEX_ATTRIBUTES; attribute++)
        push.SetVertexArrayFormat(static_cast<gpu::VertexAttribute>(attribute), gpu::VertexFormat::FLOAT, 0, 0);
    gpu::EndPush(push);
}

// A YUV texture read with the conversion off: the raw components on the NV2A, RGB in xemu.
void CheckRaw(const char *check, const Color &color)
{
    const Color raw{LUMA, BLUE_DIFFERENCE, RED_DIFFERENCE};
    if (Near(color, raw, RAW_TOLERANCE)) {
        Report(true, check, Describe(color) + ": raw Y, Cb, Cr");
        return;
    }
    if (Near(color, ColorOf(RGB_COLOR), CONVERSION_TOLERANCE)) {
        ReportXemuDeviation(check, Describe(color) + ": converted with CONTROL0's conversion off (the NV2A returns (109, 134, 185))");
        return;
    }
    Report(false, check, Describe(color) + ", expected raw (109, 134, 185)");
}

void CheckConverted(const char *check, const Color &color)
{
    Report(Near(color, ColorOf(RGB_COLOR), CONVERSION_TOLERANCE), check, Describe(color) + ", expected (200, 60, 120)");
}

}  // namespace ycbcr

void TestYCbCrTextures()
{
    using namespace ycbcr;
    static shader::VertexProgram program;
    static shader::PixelSetup pixels;
    bool assembled = program.Assemble(VERTEX_PROGRAM) == shader::AssembleResult::SUCCESS && pixels.Assemble(PIXEL_SETUP) == shader::AssembleResult::SUCCESS;
    if (!assembled || !program.Load()) {
        Report(false, "T0.8 YCbCr shaders", std::string(program.GetDiagnostic().message) + pixels.GetDiagnostic().message);
        return;
    }
    // In memory: YUY2 is Y0 Cb Y1 Cr, UYVY Cb Y0 Cr Y1, A8R8G8B8 B G R A.
    constexpr uint8_t YUY2_PATTERN[4] = {LUMA, BLUE_DIFFERENCE, LUMA, RED_DIFFERENCE};
    constexpr uint8_t UYVY_PATTERN[4] = {BLUE_DIFFERENCE, LUMA, RED_DIFFERENCE, LUMA};
    constexpr uint8_t PLAIN_PATTERN[4] = {PLAIN_COLOR & 0xFF, (PLAIN_COLOR >> 8) & 0xFF, (PLAIN_COLOR >> 16) & 0xFF, PLAIN_COLOR >> 24};
    // A texture for each draw, so no texel the texture cache holds is read again with the other setting.
    std::array<void *, 5> textures = {CreateTexture(YUY2_PATTERN), CreateTexture(YUY2_PATTERN), CreateTexture(UYVY_PATTERN),
                                      CreateTexture(UYVY_PATTERN), CreateTexture(PLAIN_PATTERN)};
    auto *vertices = static_cast<QuadVertex *>(gpu::AllocateMemory(sizeof(QUAD)));
    bool allocated = vertices != nullptr && std::ranges::none_of(textures, [](void *texture) {
        return texture == nullptr;
    });
    if (allocated) {
        std::memcpy(vertices, QUAD, sizeof(QUAD));
        gpu::TargetBackBuffer();
        gpu::Fill(0, SQUARE_TOP, static_cast<int>(gpu::GetFramebufferWidth()), SQUARE_SIZE, 0xFF000000);
        SetDrawingState();
        program.Bind();
        pixels.Bind();
        CheckRaw("T0.8 YUY2 raw (conversion off)", DrawSquare(textures[0], gpu::TextureFormat::YUY2, false, 0, vertices));
        CheckConverted("T0.8 YUY2 converted (conversion on)", DrawSquare(textures[1], gpu::TextureFormat::YUY2, true, 1, vertices));
        CheckRaw("T0.8 UYVY raw (conversion off)", DrawSquare(textures[2], gpu::TextureFormat::UYVY, false, 2, vertices));
        CheckConverted("T0.8 UYVY converted (conversion on)", DrawSquare(textures[3], gpu::TextureFormat::UYVY, true, 3, vertices));
        Color plain = DrawSquare(textures[4], gpu::TextureFormat::A8R8G8B8, true, 4, vertices);
        // The conversion applies to every texture stage, whatever its format: on a 1.6 this RGB texture comes back as
        // (157, 4, 55); xemu converts only YUV formats and returns it unchanged. Reported, not checked.
        std::string info = "INFO T0.8 A8R8G8B8 with the conversion on " + Describe(plain) + " (texels (64, 128, 192))";
        status::Count(status::Verdict::INFO, info.c_str());
        gpu::PushBuffer push = gpu::BeginPush();
        push.SetControl0(true, false, true, true, false).SetTextureControl0(0, false, 0, 0);
        gpu::EndPush(push);
    } else {
        Report(false, "T0.8 YCbCr memory", "out of GPU memory");
    }
    shader::UseFixedFunction();
    gpu::SetViewport(0, 0, static_cast<int>(gpu::GetFramebufferWidth()), static_cast<int>(gpu::GetFramebufferHeight()), 0.0f, 1.0f);
    gpu::WaitForIdle();
    for (void *texture : textures)
        gpu::FreeMemory(texture);
    gpu::FreeMemory(vertices);
}

// Sharing: Acquire counts, Release stops after the last; state claims; restarting with a Z16 depth buffer.
void TestSharing()
{
    gpu::Shutdown();
    bool z16 = gpu::SetDepthFormat(NV097_SET_SURFACE_FORMAT_ZETA_Z16);
    gpu::InitializeResult first = gpu::Acquire();
    gpu::InitializeResult second = gpu::Acquire();
    bool running = first == gpu::InitializeResult::SUCCESS && second == gpu::InitializeResult::SUCCESS;
    gpu::Release();
    gpu::Fill(0, 0, 32, 32, 0xFFFFFFFF);
    gpu::ClearDepthStencil(0, 0, 32, 32);
    bool stillRunning = gpu::WaitForFence(gpu::InsertFence(), 2000);
    bool depthIs16 = gpu::GetDepthFormat() == NV097_SET_SURFACE_FORMAT_ZETA_Z16;
    gpu::Release();
    bool refused = !gpu::SetDepthFormat(7);
    Report(z16 && running && stillRunning && depthIs16 && refused, "T0.5 acquire, release, Z16 restart",
           Format("first %llu second %llu", static_cast<unsigned>(first), static_cast<unsigned>(second)));

    constexpr gpu::StateOwner RENDERER{"renderer"};
    constexpr gpu::StateOwner OTHER{"other"};
    bool claims = gpu::ClaimState(RENDERER) && !gpu::ClaimState(RENDERER) && gpu::ClaimState(OTHER) && gpu::ClaimState(RENDERER);
    gpu::InvalidateState();
    claims = claims && gpu::ClaimState(RENDERER);
    Report(claims, "T0.5 state claims", "");
}

// Framebuffer options and pitches: the tiles' alignment, a pixel of a frame on screen, and the display's pitch.
constexpr size_t TILE_ALIGNMENT = 0x4000;
constexpr int MAXIMUM_BLANKS = 10;

size_t TileAligned(size_t bytes)
{
    return (bytes + TILE_ALIGNMENT - 1) & ~(TILE_ALIGNMENT - 1);
}

// The CRTC's scan-out pitch in bytes, from its registers (CR13, CR19 bits 5-7, CR25 bit 5; 8-byte units).
uint32_t ReadScanoutPitch()
{
    auto *index = reinterpret_cast<volatile uint8_t *>(0xFD6013D4);
    auto *data = reinterpret_cast<volatile uint8_t *>(0xFD6013D5);
    *index = 0x13;
    uint32_t units = *data;
    *index = 0x19;
    units |= static_cast<uint32_t>(*data & 0xE0) << 3;
    *index = 0x25;
    units |= static_cast<uint32_t>(*data & 0x20) << 6;
    return units * 8;
}

// Draws frames of distinct colours and finishes each: every frame must reach the screen with its colour, using count
// different buffers in turn (one with a single buffer, which FinishFrame shows by waiting for a vertical blank).
bool FlipFrames(int count, std::string *detail)
{
    constexpr uint32_t COLORS[] = {0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFF00, 0xFF00FFFF, 0xFFFF00FF};
    std::vector<const uint32_t *> buffers;
    bool allShown = true;
    for (uint32_t color : COLORS) {
        const uint32_t *drawn = gpu::GetBackBuffer();
        if (std::find(buffers.begin(), buffers.end(), drawn) == buffers.end())
            buffers.push_back(drawn);
        gpu::Fill(0, 0, static_cast<int>(gpu::GetFramebufferWidth()), static_cast<int>(gpu::GetFramebufferHeight()), color);
        bool finished = false;
        for (int blank = 0; blank < MAXIMUM_BLANKS && !finished; blank++) {
            finished = gpu::FinishFrame();
            if (!finished)
                gpu::WaitForVerticalBlank();
        }
        bool shown = false;
        for (int blank = 0; blank < MAXIMUM_BLANKS && finished && !shown; blank++) {
            shown = gpu::GetFrontBuffer() == drawn;
            if (!shown)
                gpu::WaitForVerticalBlank();
        }
        gpu::WaitForIdle();
        const uint32_t *front = gpu::GetFrontBuffer();
        uint32_t pixel = front == nullptr ? 0 : PixelAt(front, gpu::GetFramebufferPitch(), gpu::GetFramebufferWidth() - 1, gpu::GetFramebufferHeight() - 1);
        if (!finished || !shown || pixel != color) {
            allShown = false;
            *detail += Format(" frame %08llx: shown %llu", color, shown) + Format(" pixel %08llx", pixel);
        }
    }
    *detail += Format(" %llu buffers used", buffers.size());
    return allShown && static_cast<int>(buffers.size()) == count;
}

// 1, 2 and 3 colour buffers, with and without a depth-stencil buffer: the memory each takes, the frames shown, and no
// depth-stencil clear reaching the colour buffer when there is none.
void TestFramebufferOptions()
{
    struct Option {
        int count;
        bool depth;
    };
    constexpr Option OPTIONS[] = {{3, true}, {2, true}, {1, true}, {3, false}, {2, false}, {1, false}};
    bool refused = !gpu::SetFramebufferCount(0) && !gpu::SetFramebufferCount(4);
    // TestSharing left a Z16 depth buffer; the memory expected below is for Z24S8, as wide as an A8R8G8B8 line.
    bool depth24 = gpu::SetDepthFormat(NV097_SET_SURFACE_FORMAT_ZETA_Z24S8);
    for (const Option &option : OPTIONS) {
        char name[64];
        std::snprintf(name, sizeof(name), "T0.6 %d buffer%s, %s depth", option.count, option.count == 1 ? "" : "s", option.depth ? "with" : "no");
        bool set = gpu::SetFramebufferCount(option.count) && gpu::SetDepthBufferEnabled(option.depth);
        gpu::InitializeResult started = gpu::Initialize();
        if (!set || started != gpu::InitializeResult::SUCCESS) {
            Report(false, name, gpu::DescribeInitializeResult(started));
            continue;
        }
        bool lockedWhileRunning = !gpu::SetFramebufferCount(option.count) && !gpu::SetDepthBufferEnabled(option.depth);
        size_t lineBytes = size_t{gpu::GetFramebufferPitch()} * gpu::GetFramebufferHeight();
        size_t expected = TileAligned(lineBytes * static_cast<size_t>(option.count)) + (option.depth ? TileAligned(lineBytes) : 0);
        size_t bytes = gpu::GetFramebufferBytes();
        bool hasDepth = gpu::GetBackBufferTarget().depthStencil != nullptr;

        std::string detail;
        bool flipped = FlipFrames(option.count, &detail);

        // A depth-stencil clear must not reach the colour buffer that stands in for a missing depth-stencil buffer.
        gpu::Fill(0, 0, 64, 64, 0xFF123456);
        gpu::ClearDepthStencil(0, 0, 64, 64);
        gpu::WaitForIdle();
        uint32_t afterClear = PixelAt(gpu::GetBackBuffer(), gpu::GetFramebufferPitch(), 10, 10);

        bool passed = lockedWhileRunning && bytes == expected && hasDepth == option.depth && flipped && afterClear == 0xFF123456;
        Report(passed, name,
               Format("%llu KB (expected %llu KB),", bytes / 1024, expected / 1024) + detail + Format(", pixel after depth clear %08llx", afterClear));
        gpu::Shutdown();
    }
    bool restored = gpu::SetFramebufferCount(3) && gpu::SetDepthBufferEnabled(true);
    Report(refused && depth24 && restored, "T0.6 framebuffer counts 0 and 4 refused", "");
}

// A 720 x 480 mode: the framebuffers use the tile pitch (0xC00, not the 0xB40 a line holds) for the surfaces and, from
// the first frame on, the display, pixels drawn at the far corner land where that pitch puts them, and the debug screen gets its own pitch back.
void Test720Pixels()
{
    constexpr uint32_t WIDTH = 720;
    constexpr uint32_t HEIGHT = 480;
    constexpr uint32_t TILE_PITCH = 0xC00;
    if (!video::SetMode(WIDTH, HEIGHT, 32, video::DEFAULT_REFRESH_HZ)) {
        Report(false, "T0.7 720 x 480", "the mode was refused");
        return;
    }
    gpu::InitializeResult started = gpu::Initialize();
    if (started != gpu::InitializeResult::SUCCESS) {
        Report(false, "T0.7 720 x 480", gpu::DescribeInitializeResult(started));
        return;
    }
    uint32_t pitch = gpu::GetFramebufferPitch();
    uint32_t scanout = ReadScanoutPitch();
    gpu::Fill(0, 0, WIDTH, HEIGHT, 0xFF000040);
    gpu::Fill(WIDTH - 8, HEIGHT - 8, 8, 8, 0xFFFF0000);
    gpu::Fill(0, 0, 8, 8, 0xFF00FF00);
    gpu::Fill(356, 236, 8, 8, 0xFFFFFFFF);
    gpu::WaitForIdle();
    const uint32_t *back = gpu::GetBackBuffer();
    uint32_t corner = PixelAt(back, pitch, WIDTH - 1, HEIGHT - 1);
    uint32_t origin = PixelAt(back, pitch, 0, 0);
    uint32_t centre = PixelAt(back, pitch, 360, 240);
    uint32_t beside = PixelAt(back, pitch, WIDTH - 9, HEIGHT - 1);
    bool pixels = corner == 0xFFFF0000 && origin == 0xFF00FF00 && centre == 0xFFFFFFFF && beside == 0xFF000040;
    // The picture on screen (the mode's framebuffer) stays, at its own pitch, until the first frame.
    Report(pitch == TILE_PITCH && scanout == WIDTH * 4 && pixels, "T0.7 720 x 480 pixels",
           Format("pitch %llx, display pitch before the first frame %llx", pitch, scanout) + Format(", corner %08llx centre %08llx", corner, centre));

    std::string detail;
    bool flipped = FlipFrames(3, &detail);
    gpu::ShowDebugScreen();
    uint32_t debugPitch = ReadScanoutPitch();
    gpu::ShowFrontBuffer();
    Report(flipped && debugPitch == WIDTH * 4 && ReadScanoutPitch() == TILE_PITCH, "T0.7 720 x 480 frames",
           detail + Format(", debug screen pitch %llx", debugPitch));
    gpu::Shutdown();
    Report(ReadScanoutPitch() == WIDTH * 4, "T0.7 display pitch restored at shutdown", Format("%llx", ReadScanoutPitch()));
}

}  // namespace

int main()
{
    if (!video::SetMode(640, 480, 32, video::DEFAULT_REFRESH_HZ))
        return 1;
    status::Start("gpu_layer", 8);
    std::printf("gpu_layer: starting the GPU\n");
    gpu::InitializeResult started = gpu::Initialize();
    std::printf("gpu_layer: started (%s)\n", gpu::DescribeInitializeResult(started));
    if (started != gpu::InitializeResult::SUCCESS) {
        Report(false, "initialize", gpu::DescribeInitializeResult(started));
        return 1;
    }
    std::printf("gpu_layer: running %s\n", "TestPushBufferRing");
    status::Begin("push buffer ring");
    TestPushBufferRing();
    std::printf("gpu_layer: running %s\n", "TestFences");
    status::Begin("fences");
    TestFences();
    std::printf("gpu_layer: running %s\n", "TestHeap");
    status::Begin("GPU heap");
    TestHeap();
    std::printf("gpu_layer: running %s\n", "TestRenderTargets");
    status::Begin("render targets");
    TestRenderTargets();
    std::printf("gpu_layer: running %s\n", "TestYCbCrTextures");
    status::Begin("YCbCr textures");
    TestYCbCrTextures();
    std::printf("gpu_layer: running %s\n", "TestSharing");
    status::Begin("sharing");
    TestSharing();
    std::printf("gpu_layer: running %s\n", "TestFramebufferOptions");
    status::Begin("framebuffer options");
    TestFramebufferOptions();
    std::printf("gpu_layer: running %s\n", "Test720Pixels");
    status::Begin("720 x 480");
    // The mode change replaces the debug screen's framebuffer.
    status::Pause();
    Test720Pixels();
    status::Resume();
    std::printf("gpu_layer: done, %d failed\n", failures);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
