// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The NV2A SDL renderer in other framebuffer layouts: a 720 x 480 window (whose framebuffers use the tile pitch, 0xC00,
// not the 0xB40 bytes a line holds), the XODK_FRAMEBUFFERS and XODK_DEPTH_BUFFER hints (1, 2 or 3 colour buffers, with
// or without a depth-stencil buffer), and 1080i's default of two colour buffers and none when the AV pack allows 1080i.
// Each check draws, reads the pixels back from the renderer and from the frame on screen, and prints PASS or FAIL to
// the debug output ("sdl_render_modes: PASS ..."); then the title shows a 720 x 480 frame so the screen can be captured.
// SDL's renderer owns the display while the checks run; the frames presented afterwards carry the status's name, counts
// and verdict at the top (tests/common/test_status.hpp).

#include <SDL3/SDL.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <xodk.hpp>
#include <string>

#include "test_status.hpp"

namespace status = tests::status;
using namespace xodk::graphics;

namespace {

constexpr int WIDTH = 720;
constexpr int HEIGHT = 480;
constexpr uint32_t TILE_PITCH = 0xC00;
constexpr int HIGH_DEFINITION_WIDTH = 1920;
constexpr int HIGH_DEFINITION_HEIGHT = 1080;
constexpr size_t TILE_ALIGNMENT = 0x4000;

int failures = 0;
SDL_Window *window = nullptr;
SDL_Renderer *renderer = nullptr;

void Report(bool passed, const char *check, const std::string &detail)
{
    if (!passed)
        failures++;
    status::Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, "sdl_render_modes: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail.c_str());
}

std::string Describe(const char *format, ...) __attribute__((format(printf, 1, 2)));

std::string Describe(const char *format, ...)
{
    char text[256];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    return text;
}

size_t TileAligned(size_t bytes)
{
    return (bytes + TILE_ALIGNMENT - 1) & ~(TILE_ALIGNMENT - 1);
}

// Pixel (x, y) of the current target as 0xRRGGBB, read through SDL (-1 when the read fails).
long ReadRendererPixel(int x, int y)
{
    SDL_Rect rectangle{x, y, 1, 1};
    SDL_Surface *surface = SDL_RenderReadPixels(renderer, &rectangle);
    if (surface == nullptr)
        return -1;
    Uint8 r;
    Uint8 g;
    Uint8 b;
    long color = -1;
    if (SDL_ReadSurfacePixel(surface, 0, 0, &r, &g, &b, nullptr))
        color = (static_cast<long>(r) << 16) | (static_cast<long>(g) << 8) | b;
    SDL_DestroySurface(surface);
    return color;
}

// Pixel (x, y) of the frame on screen as 0xRRGGBB, read from the GPU's front buffer (-1 when none is shown).
long ReadScreenPixel(int x, int y)
{
    const auto *front = reinterpret_cast<const volatile uint8_t *>(gpu::GetFrontBuffer());
    if (front == nullptr)
        return -1;
    const auto *line = reinterpret_cast<const volatile uint32_t *>(front + static_cast<size_t>(y) * gpu::GetFramebufferPitch());
    return static_cast<long>(line[x] & 0x00FFFFFF);
}

void FillRectangle(int x, int y, int width, int height, Uint8 r, Uint8 g, Uint8 b)
{
    SDL_SetRenderDrawColor(renderer, r, g, b, 255);
    SDL_FRect rectangle{static_cast<float>(x), static_cast<float>(y), static_cast<float>(width), static_cast<float>(height)};
    SDL_RenderFillRect(renderer, &rectangle);
}

// A frame with a dark blue background, red in the bottom right corner, green in the top left and white in the centre.
void DrawCorners(int width, int height, Uint8 blue)
{
    SDL_SetRenderDrawColor(renderer, 0, 0, blue, 255);
    SDL_RenderClear(renderer);
    FillRectangle(width - 8, height - 8, 8, 8, 255, 0, 0);
    FillRectangle(0, 0, 8, 8, 0, 255, 0);
    FillRectangle(width / 2 - 4, height / 2 - 4, 8, 8, 255, 255, 255);
}

// Whether the corners DrawCorners drew read back right, through read or from the screen; the misses go into detail.
template <typename Reader>
bool CheckCorners(int width, int height, Uint8 blue, Reader read, const char *where, std::string *detail)
{
    struct Probe {
        int x;
        int y;
        long expected;
    };
    const Probe probes[] = {{width - 1, height - 1, 0xFF0000}, {0, 0, 0x00FF00}, {width / 2, height / 2, 0xFFFFFF}, {width - 9, height - 1, blue}};
    bool right = true;
    for (const Probe &probe : probes) {
        long color = read(probe.x, probe.y);
        if (color != probe.expected) {
            right = false;
            *detail += Describe(" %s (%d,%d) %06lx not %06lx", where, probe.x, probe.y, color, probe.expected);
        }
    }
    return right;
}

// Draws frames of the corner pattern with different blues and presents each; each must reach the screen.
bool PresentFrames(int width, int height, std::string *detail)
{
    bool right = true;
    for (Uint8 blue = 40; blue < 240; blue += 40) {
        DrawCorners(width, height, blue);
        right = CheckCorners(width, height, blue, ReadRendererPixel, "renderer", detail) && right;
        SDL_RenderPresent(renderer);
        right = CheckCorners(width, height, blue, ReadScreenPixel, "screen", detail) && right;
    }
    return right;
}

bool CreateRenderer()
{
    renderer = SDL_CreateRenderer(window, nullptr);
    if (renderer == nullptr) {
        Report(false, "SDL_CreateRenderer", SDL_GetError());
        return false;
    }
    SDL_SetRenderVSync(renderer, 1);
    return true;
}

// The memory three colour buffers and a depth-stencil buffer of pitch take, or count and none.
size_t FramebufferBytes(uint32_t pitch, int height, int count, bool depth)
{
    size_t buffer = size_t{pitch} * static_cast<size_t>(height);
    return TileAligned(buffer * static_cast<size_t>(count)) + (depth ? TileAligned(buffer) : 0);
}

// --- 720 x 480

void Test720()
{
    video::VideoMode mode = video::GetMode();
    uint32_t pitch = gpu::GetFramebufferPitch();
    bool defaults = gpu::GetFramebufferCount() == 3 && !gpu::IsDepthBufferEnabled();
    size_t bytes = gpu::GetFramebufferBytes();
    size_t expected = FramebufferBytes(TILE_PITCH, HEIGHT, 3, false);
    Report(mode.width == WIDTH && mode.height == HEIGHT && pitch == TILE_PITCH && defaults && bytes == expected, "720 x 480 framebuffers",
           Describe("mode %dx%d, pitch %x, %d buffers, depth %d, %zu KB (expected %zu KB)", mode.width, mode.height, pitch, gpu::GetFramebufferCount(),
                    gpu::IsDepthBufferEnabled(), bytes / 1024, expected / 1024));
    std::string detail;
    bool right = PresentFrames(WIDTH, HEIGHT, &detail);
    Report(right, "720 x 480 pixels", detail);
}

// --- The framebuffer hints

void TestHints()
{
    struct Case {
        const char *framebuffers;
        const char *depthBuffer;
        int count;
        bool depth;
    };
    constexpr Case CASES[] = {{"1", "0", 1, false}, {"1", "1", 1, true}, {"2", "1", 2, true}, {"2", "0", 2, false}, {"3", "0", 3, false},
                              {nullptr, nullptr, 3, false}};
    for (const Case &test : CASES) {
        SDL_DestroyRenderer(renderer);
        renderer = nullptr;
        if (test.framebuffers != nullptr) {
            SDL_SetHint("XODK_FRAMEBUFFERS", test.framebuffers);
            SDL_SetHint("XODK_DEPTH_BUFFER", test.depthBuffer);
        } else {
            SDL_ResetHint("XODK_FRAMEBUFFERS");
            SDL_ResetHint("XODK_DEPTH_BUFFER");
        }
        std::string name = Describe("hints %s/%s", test.framebuffers != nullptr ? test.framebuffers : "unset",
                                    test.depthBuffer != nullptr ? test.depthBuffer : "unset");
        if (!CreateRenderer())
            return;
        size_t bytes = gpu::GetFramebufferBytes();
        size_t expected = FramebufferBytes(TILE_PITCH, HEIGHT, test.count, test.depth);
        bool layout = gpu::GetFramebufferCount() == test.count && gpu::IsDepthBufferEnabled() == test.depth && bytes == expected;
        uint64_t started = SDL_GetTicks();
        std::string detail;
        bool right = PresentFrames(WIDTH, HEIGHT, &detail);
        uint64_t elapsed = SDL_GetTicks() - started;
        Report(layout && right, name.c_str(),
               Describe("%d buffers, depth %d, %zu KB (expected %zu KB), 5 frames in %llu ms", gpu::GetFramebufferCount(), gpu::IsDepthBufferEnabled(),
                        bytes / 1024, expected / 1024, static_cast<unsigned long long>(elapsed))
                   + detail);
    }
}

// --- 1080i

// A window of the 1080i mode, when the AV pack allows it: without hints, two colour buffers and no depth-stencil buffer.
void Test1080i()
{
    int count = 0;
    SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(), &count);
    bool listed = false;
    for (int index = 0; index < count; index++) {
        if (modes[index]->w == HIGH_DEFINITION_WIDTH && modes[index]->h == HIGH_DEFINITION_HEIGHT)
            listed = true;
    }
    SDL_free(modes);
    if (!listed) {
        status::Report(status::Verdict::SKIP, "sdl_render_modes: SKIP 1080i (the AV pack does not allow it)\n");
        return;
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    renderer = nullptr;
    window = SDL_CreateWindow("sdl_render_modes", HIGH_DEFINITION_WIDTH, HIGH_DEFINITION_HEIGHT, 0);
    if (window == nullptr || !CreateRenderer()) {
        Report(false, "1080i window", SDL_GetError());
        return;
    }
    video::VideoMode mode = video::GetMode();
    uint32_t pitch = gpu::GetFramebufferPitch();
    size_t bytes = gpu::GetFramebufferBytes();
    size_t expected = FramebufferBytes(HIGH_DEFINITION_WIDTH * 4, HIGH_DEFINITION_HEIGHT, 2, false);
    bool layout = mode.height == HIGH_DEFINITION_HEIGHT && pitch == HIGH_DEFINITION_WIDTH * 4 && gpu::GetFramebufferCount() == 2
                  && !gpu::IsDepthBufferEnabled() && bytes == expected;
    std::string detail;
    bool right = PresentFrames(HIGH_DEFINITION_WIDTH, HIGH_DEFINITION_HEIGHT, &detail);
    Report(layout && right, "1080i defaults",
           Describe("mode %dx%d, pitch %x, %d buffers, depth %d, %zu KB (expected %zu KB)", mode.width, mode.height, pitch, gpu::GetFramebufferCount(),
                    gpu::IsDepthBufferEnabled(), bytes / 1024, expected / 1024)
               + detail);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    renderer = nullptr;
    window = SDL_CreateWindow("sdl_render_modes", WIDTH, HEIGHT, 0);
    if (window != nullptr)
        static_cast<void>(CreateRenderer());
}

}  // namespace

int main(int, char **)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("sdl_render_modes: FAIL SDL_Init %s\n", SDL_GetError());
        return 1;
    }
    if (!SDL_CreateWindowAndRenderer("sdl_render_modes", WIDTH, HEIGHT, 0, &window, &renderer)) {
        std::printf("sdl_render_modes: FAIL window %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);
    status::Start("sdl_render_modes", 3, status::Display::SDL_RENDERER);
    status::Begin("720 x 480");
    Test720();
    status::Begin("hints");
    TestHints();
    status::Begin("1080i");
    Test1080i();
    std::printf("sdl_render_modes: done, %d failures\n", failures);
    status::Finish();
    if (renderer == nullptr)
        return 1;

    // The corner pattern with a white border and the result, for the screenshot: a wrong pitch shears it.
    for (;;) {
        DrawCorners(WIDTH, HEIGHT, 64);
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_FRect border{0.0f, 0.0f, static_cast<float>(WIDTH), static_cast<float>(HEIGHT)};
        SDL_RenderRect(renderer, &border);
        SDL_RenderDebugTextFormat(renderer, 40.0f, 40.0f, "720 x 480: %d failures", failures);
        status::RenderOverFrame(renderer);
        SDL_RenderPresent(renderer);
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            // Events are not used; the title waits to be captured.
        }
    }
}
