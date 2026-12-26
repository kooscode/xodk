// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// gpu_overdraw: twelve full-screen alpha-blended haze layers over a row of towers, so every pixel is written
// thirteen times per frame. GPU frame capture (--frame) shows the twelve layers as the most expensive draws,
// each writing the whole render target, at an overdraw of about 12x; frame replay (--pictures) shows each
// layer changing the image only slightly.
// Fix: "Merge layers", one layer with the combined opacity of the twelve.
// See README.md for the walkthrough.
// Controls: D-pad up/down selects a fix, A or left/right toggles it, BACK exits.

#include <GL/gl.h>
#include <SDL3/SDL.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <vector>
#include <xodk.hpp>
#include "../common/meter.hpp"

namespace {

namespace gl = xodk::graphics::gl;
namespace ui = xodk::ui;
using xodk::input::gamepad::Button;

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

// Fix switch; off at start so the problem is present.
bool oneLayer = false;

// --- Towers

// A row of TOWERS boxes of varying height and colour: a cheap background under the haze.
constexpr int TOWERS = 24;

void DrawBox(float x, float z, float width, float height, uint32_t colour)
{
    float half = width / 2.0f;
    auto red = static_cast<GLubyte>(colour >> 16);
    auto green = static_cast<GLubyte>(colour >> 8);
    auto blue = static_cast<GLubyte>(colour);
    glBegin(GL_QUADS);
    glColor3ub(red, green, blue);
    glVertex3f(x - half, 0.0f, z + half);
    glVertex3f(x + half, 0.0f, z + half);
    glVertex3f(x + half, height, z + half);
    glVertex3f(x - half, height, z + half);
    glColor3ub(static_cast<GLubyte>(red * 3 / 4), static_cast<GLubyte>(green * 3 / 4), static_cast<GLubyte>(blue * 3 / 4));
    glVertex3f(x + half, 0.0f, z + half);
    glVertex3f(x + half, 0.0f, z - half);
    glVertex3f(x + half, height, z - half);
    glVertex3f(x + half, height, z + half);
    glVertex3f(x - half, 0.0f, z - half);
    glVertex3f(x - half, 0.0f, z + half);
    glVertex3f(x - half, height, z + half);
    glVertex3f(x - half, height, z - half);
    glEnd();
}

void DrawTowers()
{
    const uint32_t colours[4] = {0x5A6E8C, 0x8C5A50, 0x6E8C5A, 0x7A6A9A};
    for (int tower = 0; tower < TOWERS; tower++) {
        float x = (static_cast<float>(tower) - TOWERS / 2.0f) * 1.3f;
        float z = -4.0f - static_cast<float>((tower * 7) % 5) * 1.5f;
        float height = 2.0f + static_cast<float>((tower * 13) % 7) * 0.8f;
        DrawBox(x, z, 0.9f, height, colours[tower % 4]);
    }
}

void SetUpCamera(float time)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    float aspect = static_cast<float>(WIDTH) / HEIGHT;
    glFrustum(-0.5 * aspect, 0.5 * aspect, -0.5, 0.5, 1.0, 60.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(std::sin(time * 0.2f) * 2.0f, -2.5f, -10.0f);
    glRotatef(8.0f, 1.0f, 0.0f, 0.0f);
}

// --- Haze

// HAZE_LAYERS layers of peak opacity HAZE_ALPHA; a single layer with the same combined opacity has 1 - (1 - a)^n.
constexpr int HAZE_LAYERS = 38;
constexpr float HAZE_ALPHA = 0.06f;
constexpr int NOISE_SIDE = 128;

// Haze texture: value noise on a 16-texel grid, smoothly interpolated, stored in the alpha channel.
GLuint MakeNoiseTexture()
{
    constexpr int CELL = 16;
    constexpr int CELLS = NOISE_SIDE / CELL;
    auto valueAt = [](int column, int row) {
        uint32_t hash = static_cast<uint32_t>((column % CELLS) * 73856093) ^ static_cast<uint32_t>((row % CELLS) * 19349663);
        return static_cast<float>((hash * 2654435761u) >> 24) / 255.0f;
    };
    std::vector<uint32_t> pixels(NOISE_SIDE * NOISE_SIDE);
    for (int y = 0; y < NOISE_SIDE; y++) {
        for (int x = 0; x < NOISE_SIDE; x++) {
            float fx = static_cast<float>(x % CELL) / CELL;
            float fy = static_cast<float>(y % CELL) / CELL;
            fx = fx * fx * (3.0f - 2.0f * fx);
            fy = fy * fy * (3.0f - 2.0f * fy);
            int column = x / CELL;
            int row = y / CELL;
            float top = valueAt(column, row) + (valueAt(column + 1, row) - valueAt(column, row)) * fx;
            float bottom = valueAt(column, row + 1) + (valueAt(column + 1, row + 1) - valueAt(column, row + 1)) * fx;
            auto alpha = static_cast<uint32_t>((top + (bottom - top) * fy) * 255.0f);
            pixels[static_cast<size_t>(y * NOISE_SIDE + x)] = 0x00FFFFFFu | (alpha << 24);
        }
    }
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, NOISE_SIDE, NOISE_SIDE, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    return texture;
}

// One full-screen haze layer: noise scrolled at a per-layer speed, with peak opacity alpha.
void DrawHazeLayer(int layer, float time, float alpha)
{
    float drift = time * (0.01f + 0.004f * static_cast<float>(layer));
    float scale = 1.5f + 0.25f * static_cast<float>(layer);
    glColor4f(0.75f, 0.80f, 0.88f, alpha);
    glBegin(GL_QUADS);
    glTexCoord2f(drift, 0.0f);
    glVertex2f(0.0f, 0.0f);
    glTexCoord2f(drift + scale, 0.0f);
    glVertex2f(1.0f, 0.0f);
    glTexCoord2f(drift + scale, scale * 0.75f);
    glVertex2f(1.0f, 1.0f);
    glTexCoord2f(drift, scale * 0.75f);
    glVertex2f(0.0f, 1.0f);
    glEnd();
}

// Draws the haze: twelve layers, or with "Merge layers" one layer of the same combined opacity.
void DrawHaze(GLuint noise, float time)
{
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(0.0, 1.0, 0.0, 1.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBindTexture(GL_TEXTURE_2D, noise);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    if (oneLayer) {
        DrawHazeLayer(0, time, 1.0f - std::pow(1.0f - HAZE_ALPHA, static_cast<float>(HAZE_LAYERS)));
    } else {
        for (int layer = 0; layer < HAZE_LAYERS; layer++)
            DrawHazeLayer(layer, time, HAZE_ALPHA);
    }
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
}

// --- Overlay and fix panel

// Frame statistics overlay (top left), from the most recent frame statistics report.
void DrawNumbers(gl::TextFont *font, const gl::FrameReport &report)
{
    (void)font;
    perf_meter::DrawFrameMeter(report, xodk::profile::GetFrameBudget(), "GPU OVERDRAW");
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
    ui::DrawPanelHeading(panel, "Fix");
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
        std::printf("gpu_overdraw: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_Window *window = SDL_CreateWindow("GPU overdraw", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr || !ui::OpenOverlay()) {
        std::printf("gpu_overdraw: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    GLuint noise = MakeNoiseTexture();
    glEnable(GL_DEPTH_TEST);
    glClearColor(0.30f, 0.36f, 0.46f, 1.0f);
    gl::TextFont *font = gl::CreateTextFont();
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 1.0f, .name = "gpu_overdraw"});
    const std::array<ui::Field, 1> fields = {ui::Field{.kind = ui::FieldKind::SWITCH, .label = "Merge layers", .on = &oneLayer}};
    ui::FormState form;
    std::printf("gpu_overdraw: ready\n");

    bool running = true;
    Uint64 start = SDL_GetTicks();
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
                    if (ui::PressForm(fields, form, *button).result == ui::FormResult::CHANGED)
                        std::printf("gpu_overdraw: merge layers %s\n", oneLayer ? "on" : "off");
                }
            }
        }
        float time = static_cast<float>(SDL_GetTicks() - start) / 1000.0f;
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        SetUpCamera(time);
        {
            XODK_PROFILE_SCOPE("towers");
            gl::BeginPass(statistics, "towers");
            DrawTowers();
            gl::EndPass(statistics);
        }
        {
            XODK_PROFILE_SCOPE("haze");
            gl::BeginPass(statistics, "haze");
            DrawHaze(noise, time);
            gl::EndPass(statistics);
        }
        ui::BeginFrame();
        DrawNumbers(font, gl::GetLastFrameReport(statistics));
        DrawFixes(fields, form);
        ui::EndFrame();
        static_cast<void>(gl::EndFrame(statistics));
        SDL_GL_SwapWindow(window);
    }
    glDeleteTextures(1, &noise);
    gl::DestroyFrameStatistics(statistics);
    gl::DestroyTextFont(font);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
