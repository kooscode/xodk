// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// memory: a 2 MB buffer allocated every second and never freed (capped at 48 MB), and two 512 x 512 images
// uploaded as uncompressed RGBA8 without mipmaps (1 MB each). The memory counters show the heap growing and
// free memory falling once per second; outstanding allocations (--allocations) trace the leak to its call
// site; the resource inventory lists both RGBA8 textures with their creation site.
// Fixes: "Free buffers" releases each buffer after use; "DXT1" compresses both images to DXT1 with full mip
// chains (about 170 KB each). See README.md for the walkthrough.
// Controls: D-pad up/down selects a fix, A or left/right toggles it, BACK exits.

#include <GL/gl.h>
#include <SDL3/SDL.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>
#include <xodk.hpp>
#include "../common/meter.hpp"

namespace {

namespace gl = xodk::graphics::gl;
namespace image = xodk::graphics::image;
namespace profile = xodk::profile;
namespace ui = xodk::ui;
using xodk::input::gamepad::Button;

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

// Fix switches; off at start so the problems are present.
bool freeBuffers = false;
bool compressed = false;

// --- Leak

// One LEAK_BYTES buffer per second; without the fix each is retained, and at LEAK_LIMIT buffers the leak starts over (main).
constexpr size_t LEAK_BYTES = 2 * 1024 * 1024;
constexpr size_t LEAK_LIMIT = 12;

std::vector<std::unique_ptr<uint8_t[]>> kept;

// Allocates and fills this second's buffer, then retains it or frees it depending on "Free buffers".
void UseBuffer()
{
    auto buffer = std::make_unique_for_overwrite<uint8_t[]>(LEAK_BYTES);
    std::memset(buffer.get(), static_cast<int>(kept.size()), LEAK_BYTES);
    if (!freeBuffers && kept.size() < LEAK_LIMIT)
        kept.push_back(std::move(buffer));
    if (freeBuffers)
        kept.clear();
}

// --- Textures

constexpr int PICTURE_SIDE = 512;

// Procedural image: two-colour concentric rings.
image::Image MakePicture(uint32_t inner, uint32_t outer)
{
    image::Image picture{PICTURE_SIDE, PICTURE_SIDE, std::vector<uint32_t>(PICTURE_SIDE * PICTURE_SIDE)};
    for (int y = 0; y < PICTURE_SIDE; y++) {
        for (int x = 0; x < PICTURE_SIDE; x++) {
            int dx = x - PICTURE_SIDE / 2;
            int dy = y - PICTURE_SIDE / 2;
            int ring = (dx * dx + dy * dy) / 1600;
            picture.pixels[static_cast<size_t>(y * PICTURE_SIDE + x)] = 0xFF000000u | (ring % 2 == 0 ? inner : outer);
        }
    }
    return picture;
}

struct Pictures {
    std::array<image::Image, 2> pictures;
    std::array<GLuint, 2> textures{};
};

// Uploads both images: RGBA8 with a single mip level, or with "DXT1" compressed with a full mip chain.
void UploadPictures(Pictures &pictures)
{
    for (size_t index = 0; index < pictures.textures.size(); index++) {
        if (pictures.textures[index] != 0)
            glDeleteTextures(1, &pictures.textures[index]);
        glGenTextures(1, &pictures.textures[index]);
        glBindTexture(GL_TEXTURE_2D, pictures.textures[index]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        const image::Image &picture = pictures.pictures[index];
        image::CompressedImage blocks;
        if (compressed && image::Compress(picture, image::CompressedFormat::DXT1, image::Mipmaps::ALL, image::CompressionQuality::FAST, &blocks)) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            if (!gl::UploadCompressedImage(blocks))
                std::printf("memory: a compressed picture did not upload\n");
        } else {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, PICTURE_SIDE, PICTURE_SIDE, 0, GL_BGRA, GL_UNSIGNED_BYTE, picture.pixels.data());
        }
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

// Two rotating textured panels in front of the camera.
void DrawPanels(const Pictures &pictures, float time)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    float aspect = static_cast<float>(WIDTH) / HEIGHT;
    glFrustum(-0.5 * aspect, 0.5 * aspect, -0.5, 0.5, 1.0, 30.0);
    glMatrixMode(GL_MODELVIEW);
    glEnable(GL_TEXTURE_2D);
    glColor3f(1.0f, 1.0f, 1.0f);
    for (size_t index = 0; index < pictures.textures.size(); index++) {
        glLoadIdentity();
        glTranslatef(index == 0 ? -1.4f : 1.4f, 0.55f, -5.0f);
        glRotatef(time * (index == 0 ? 25.0f : -18.0f), 0.0f, 1.0f, 0.0f);
        glBindTexture(GL_TEXTURE_2D, pictures.textures[index]);
        glBegin(GL_QUADS);
        glTexCoord2f(0.0f, 0.0f);
        glVertex3f(-1.0f, -1.0f, 0.0f);
        glTexCoord2f(1.0f, 0.0f);
        glVertex3f(1.0f, -1.0f, 0.0f);
        glTexCoord2f(1.0f, 1.0f);
        glVertex3f(1.0f, 1.0f, 0.0f);
        glTexCoord2f(0.0f, 1.0f);
        glVertex3f(-1.0f, 1.0f, 0.0f);
        glEnd();
    }
    glDisable(GL_TEXTURE_2D);
}

// --- Overlay and fix panel

// Whether the kept buffers were released once already to start the leak over.
bool leakStartedOver = false;

// Frame statistics and retained memory overlay (top left), from the most recent frame statistics report.
void DrawNumbers(gl::TextFont *font, const gl::FrameReport &report)
{
    (void)font;
    constexpr float TOTAL_MEMORY = 64.0f * 1024.0f * 1024.0f;
    float used = 1.0f - static_cast<float>(report.freeMemoryBytes) / TOTAL_MEMORY;
    bool leaking = !freeBuffers && (leakStartedOver || kept.size() * LEAK_BYTES >= 4u * 1024u * 1024u);
    const char *symptom = kept.empty() ? nullptr : "Leak: buffers kept every second";
    char text[80];
    std::snprintf(text, sizeof(text), "memory used %.1f of 64 MB", static_cast<double>(used * 64.0f));
    perf_meter::DrawFrameMeter(report, xodk::profile::GetFrameBudget(), "MEMORY", symptom, used, text, leaking);
}

// Maps an SDL gamepad button to the ui::PressForm button.
std::optional<Button> FormButton(int button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return Button::DPAD_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return Button::DPAD_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return Button::DPAD_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return Button::DPAD_RIGHT;
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return Button::A;
    default:
        return std::nullopt;
    }
}

// The fix panel (bottom right) with its button hints.
void DrawFixes(std::span<const ui::Field> fields, ui::FormState &form)
{
    constexpr float PANEL_WIDTH = 540.0f;
    constexpr float ROW_HEIGHT = 32.0f;
    ui::Rect screen = ui::GetScreenArea();
    float height = 96.0f + ROW_HEIGHT * static_cast<float>(fields.size());
    ui::Panel panel = ui::DrawPanel(ui::Rect{screen.w - PANEL_WIDTH - 16.0f, screen.h - height - 16.0f, PANEL_WIDTH, height}, 12.0f);
    ui::DrawPanelHeading(panel, "Fixes");
    ui::DrawForm(ui::Rect{panel.x, panel.y, panel.width, ROW_HEIGHT * static_cast<float>(fields.size())}, fields, form, ROW_HEIGHT);
    ui::DrawHints(panel.x, panel.bottom - 20.0f, {{ui::ArrowGlyph(ui::ButtonShape::UP_DOWN), "choose"}, {ui::GamepadGlyph(Button::A), "change"}});
}

bool IsQuit(const SDL_Event &event)
{
    if (event.type == SDL_EVENT_QUIT)
        return true;
    return event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.gbutton.button == SDL_GAMEPAD_BUTTON_BACK;
}

}  // namespace

int main()
{
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        std::printf("memory: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *window = SDL_CreateWindow("Memory", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr || !ui::OpenOverlay()) {
        std::printf("memory: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    static Pictures pictures{{MakePicture(0xD24A3C, 0xF0C850), MakePicture(0x3C6ED2, 0x50E0C8)}, {}};
    UploadPictures(pictures);
    glClearColor(0.10f, 0.12f, 0.14f, 1.0f);
    gl::TextFont *font = gl::CreateTextFont();
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 1.0f, .name = "memory"});
    const std::array<ui::Field, 2> fields = {ui::Field{.kind = ui::FieldKind::SWITCH, .label = "Free buffers", .on = &freeBuffers},
                                             ui::Field{.kind = ui::FieldKind::SWITCH, .label = "DXT1", .on = &compressed}};
    ui::FormState form;
    std::printf("memory: ready\n");

    bool running = true;
    Uint64 start = SDL_GetTicks();
    Uint64 nextBuffer = start + 1000;
    while (running) {
        gl::BeginFrame(statistics);
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_GAMEPAD_ADDED)
                SDL_OpenGamepad(event.gdevice.which);
            if (IsQuit(event))
                running = false;
            if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                if (std::optional<Button> button = FormButton(event.gbutton.button)) {
                    ui::FormPress press = ui::PressForm(fields, form, *button);
                    if (press.result == ui::FormResult::CHANGED) {
                        std::printf("memory: free buffers %s, DXT1 %s\n", freeBuffers ? "on" : "off", compressed ? "on" : "off");
                        if (press.field == 1)
                            UploadPictures(pictures);
                    }
                }
            }
        }
        Uint64 now = SDL_GetTicks();
        if (now >= nextBuffer) {
            XODK_PROFILE_SCOPE("buffer");
            UseBuffer();
            // A 64 MB console has about 40 MB free when the title starts, and 2 MB a second would end the title within 20 s:
            // at LEAK_LIMIT buffers they are all released and the leak starts over, so the title runs for as long as it is left.
            if (kept.size() >= LEAK_LIMIT) {
                kept.clear();
                leakStartedOver = true;
            }
            profile::Count("KB kept", static_cast<int64_t>(kept.size() * LEAK_BYTES / 1024));
            nextBuffer = now + 1000;
        }
        glClear(GL_COLOR_BUFFER_BIT);
        DrawPanels(pictures, static_cast<float>(now - start) / 1000.0f);
        ui::BeginFrame();
        DrawNumbers(font, gl::GetLastFrameReport(statistics));
        DrawFixes(fields, form);
        ui::EndFrame();
        static_cast<void>(gl::EndFrame(statistics));
        SDL_GL_SwapWindow(window);
    }
    glDeleteTextures(static_cast<GLsizei>(pictures.textures.size()), pictures.textures.data());
    gl::DestroyFrameStatistics(statistics);
    gl::DestroyTextFont(font);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
