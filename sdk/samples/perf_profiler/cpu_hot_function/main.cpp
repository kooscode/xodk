// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// cpu_hot_function: a 200 x 200 water grid displaced on the CPU every frame, with three sinf/cosf terms per
// vertex: about 120 000 libm calls per frame. CPU samples (--samples) attribute the cost to the "waves" span
// and to UpdateWaves, which the compiler inlines into main.
// Fix: "Sine table", lookups into a 1 024-entry table built at start-up.
// See README.md for the walkthrough.
// Controls: D-pad up/down selects a fix, A or left/right toggles it, BACK exits.

#include <GL/gl.h>
#include <GL/glext.h>
#include <SDL3/SDL.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <optional>
#include <vector>
#include <xodk.hpp>
#include "../common/meter.hpp"

namespace {

namespace gl = xodk::graphics::gl;
namespace profile = xodk::profile;
namespace ui = xodk::ui;
using xodk::input::gamepad::Button;

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;
constexpr float FULL_TURN = 2.0f * std::numbers::pi_v<float>;

// Fix switch; off at start so the problem is present.
bool sineTable = false;

// --- Water grid

// WAVE_SIDE x WAVE_SIDE vertices, WAVE_SPACING apart; heights and colours are recomputed every frame.
constexpr int WAVE_SIDE = 200;
constexpr float WAVE_SPACING = 0.25f;
constexpr int WAVE_VERTICES = WAVE_SIDE * WAVE_SIDE;
constexpr int WAVE_INDICES = (WAVE_SIDE - 1) * (WAVE_SIDE - 1) * 6;
// Sine lookup table: SINE_STEPS entries per cycle, a power of two so the index wraps with a mask.
constexpr int SINE_STEPS = 1024;

struct Waves {
    std::array<float, WAVE_VERTICES * 3> positions;
    std::array<uint32_t, WAVE_VERTICES> colours;  // RGBA bytes
    GLuint indices = 0;                            // the grid's triangles, in a buffer object (they never change)
    std::array<float, SINE_STEPS> sines;
};

// sin(angle) by table lookup: the angle converted to a table index and wrapped.
float TableSine(const Waves &waves, float angle)
{
    auto step = static_cast<int>(angle * (SINE_STEPS / FULL_TURN));
    return waves.sines[static_cast<size_t>(step & (SINE_STEPS - 1))];
}

float TableCosine(const Waves &waves, float angle)
{
    return TableSine(waves, angle + FULL_TURN / 4.0f);
}

void MakeWaves(Waves &waves)
{
    for (int step = 0; step < SINE_STEPS; step++)
        waves.sines[static_cast<size_t>(step)] = std::sin(FULL_TURN * static_cast<float>(step) / SINE_STEPS);
    std::vector<uint16_t> indices;
    indices.reserve(WAVE_INDICES);
    for (int row = 0; row + 1 < WAVE_SIDE; row++) {
        for (int column = 0; column + 1 < WAVE_SIDE; column++) {
            auto corner = static_cast<uint16_t>(row * WAVE_SIDE + column);
            for (int offset : {0, 1, WAVE_SIDE, 1, WAVE_SIDE + 1, WAVE_SIDE})
                indices.push_back(static_cast<uint16_t>(corner + offset));
        }
    }
    glGenBuffers(1, &waves.indices);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, waves.indices);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(uint16_t)), indices.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

// Vertex heights at time t: two crossing waves plus a faster ripple. Without the fix: three libm sin/cos calls per
// vertex; with it: three table lookups.
void UpdateWaves(Waves &waves, float time)
{
    for (int row = 0; row < WAVE_SIDE; row++) {
        for (int column = 0; column < WAVE_SIDE; column++) {
            float x = (static_cast<float>(column) - WAVE_SIDE / 2) * WAVE_SPACING;
            float z = (static_cast<float>(row) - WAVE_SIDE / 2) * WAVE_SPACING;
            float height = 0.0f;
            if (sineTable) {
                height = 0.45f * TableSine(waves, 0.45f * x + 1.7f * time) * TableCosine(waves, 0.38f * z + 1.1f * time)
                         + 0.12f * TableSine(waves, 0.9f * (x + z) + 2.3f * time);
            } else {
                height = 0.45f * std::sin(0.45f * x + 1.7f * time) * std::cos(0.38f * z + 1.1f * time) + 0.12f * std::sin(0.9f * (x + z) + 2.3f * time);
            }
            size_t vertex = static_cast<size_t>(row * WAVE_SIDE + column);
            waves.positions[vertex * 3] = x;
            waves.positions[vertex * 3 + 1] = height;
            waves.positions[vertex * 3 + 2] = z;
            // Colour by height: deep blue in troughs, pale at crests.
            auto light = static_cast<uint32_t>(std::fmin(std::fmax((height + 0.55f) * 230.0f, 0.0f), 255.0f));
            waves.colours[vertex] = (10 + light / 3) | ((40 + light * 3 / 5) << 8) | ((80 + light * 2 / 3) << 16) | 0xFF000000u;
        }
    }
}

void DrawWaves(const Waves &waves)
{
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, waves.positions.data());
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, waves.colours.data());
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, waves.indices);
    glDrawElements(GL_TRIANGLES, WAVE_INDICES, GL_UNSIGNED_SHORT, nullptr);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
}

void SetUpCamera(float time)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    float aspect = static_cast<float>(WIDTH) / HEIGHT;
    glFrustum(-0.5 * aspect, 0.5 * aspect, -0.5, 0.5, 1.0, 60.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(0.0f, -1.5f, -17.0f);
    glRotatef(24.0f, 1.0f, 0.0f, 0.0f);
    glRotatef(time * 6.0f, 0.0f, 1.0f, 0.0f);
}

// --- Overlay and fix panel

// Frame statistics overlay (top left), from the most recent frame statistics report.
void DrawNumbers(gl::TextFont *font, const gl::FrameReport &report)
{
    (void)font;
    perf_meter::DrawFrameMeter(report, xodk::profile::GetFrameBudget(), "CPU HOT FUNCTION");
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

// The fix panel (right) with its button hints.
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
        std::printf("cpu_hot_function: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_Window *window = SDL_CreateWindow("CPU hot function", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr || !ui::OpenOverlay()) {
        std::printf("cpu_hot_function: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    static Waves waves;
    MakeWaves(waves);
    glEnable(GL_DEPTH_TEST);
    glClearColor(0.55f, 0.65f, 0.80f, 1.0f);
    gl::TextFont *font = gl::CreateTextFont();
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 1.0f, .name = "cpu_hot_function"});
    const std::array<ui::Field, 1> fields = {ui::Field{.kind = ui::FieldKind::SWITCH, .label = "Sine table", .on = &sineTable}};
    ui::FormState form;
    std::printf("cpu_hot_function: ready\n");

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
                        std::printf("cpu_hot_function: sine table %s\n", sineTable ? "on" : "off");
                }
            }
        }
        float time = static_cast<float>(SDL_GetTicks() - start) / 1000.0f;
        {
            XODK_PROFILE_SCOPE("waves");
            UpdateWaves(waves, time);
        }
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        SetUpCamera(time);
        {
            XODK_PROFILE_SCOPE("draw waves");
            gl::BeginPass(statistics, "waves");
            DrawWaves(waves);
            gl::EndPass(statistics);
        }
        ui::BeginFrame();
        DrawNumbers(font, gl::GetLastFrameReport(statistics));
        DrawFixes(fields, form);
        ui::EndFrame();
        static_cast<void>(gl::EndFrame(statistics));
        SDL_GL_SwapWindow(window);
    }
    gl::DestroyFrameStatistics(statistics);
    gl::DestroyTextFont(font);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
