// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// file_stalls: every two seconds the next 256 KB "level part" is read on the main thread as 128 unbuffered
// 2 KB reads, each after a seek to a scattered offset (the sample reads its own default.xbe as stand-in data).
// On a console hard disk each burst blocks a frame for about 31 ms; the moving ball makes the hitch visible.
// The profiler shows the outlier frames, the blocking file calls inside the "level data" span, and the call
// site of every read.
// Fix: "Preload", which reads the data into memory once at start-up.
// See README.md for the walkthrough.
// Controls: D-pad up/down selects a fix, A or left/right toggles it, BACK exits.

#include <GL/gl.h>
#include <SDL3/SDL.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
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

// Fix switch; off at start so the problem is present.
bool loadOnce = false;

// --- Level data

// Level data: LEVEL_BYTES of a file, streamed every PART_SECONDS in PIECE_BYTES records.
constexpr const char *LEVEL_FILE = "D:\\default.xbe";
constexpr size_t LEVEL_BYTES = 256 * 1024;
constexpr size_t PIECE_BYTES = 2 * 1024;
constexpr Uint64 PART_MILLISECONDS = 2000;

struct Level {
    std::vector<uint8_t> loaded;  // the data read once at the start (for "Preload")
    std::array<uint8_t, PIECE_BYTES> piece;
    uint32_t checksum = 0;        // what the title "does" with the data
};

// Record offsets in index order, scattered through the file (37 is coprime with the record count, so each record is
// read exactly once).
size_t PieceOffset(size_t piece)
{
    constexpr size_t PIECES = LEVEL_BYTES / PIECE_BYTES;
    return (piece * 37 % PIECES) * PIECE_BYTES;
}

// Reads a part record by record from disc: a seek before each record, stdio buffering disabled.
void ReadPartFromDisc(Level &level)
{
    FILE *file = std::fopen(LEVEL_FILE, "rb");
    if (file == nullptr)
        return;
    std::setvbuf(file, nullptr, _IONBF, 0);
    for (size_t piece = 0; piece < LEVEL_BYTES / PIECE_BYTES; piece++) {
        std::fseek(file, static_cast<long>(PieceOffset(piece)), SEEK_SET);
        if (std::fread(level.piece.data(), 1, PIECE_BYTES, file) != PIECE_BYTES)
            break;
        level.checksum += level.piece[0] + level.piece[PIECE_BYTES - 1];
    }
    std::fclose(file);
}

// Serves the same records from memory, after a single read at start-up.
void ReadPartFromMemory(Level &level)
{
    for (size_t piece = 0; piece < LEVEL_BYTES / PIECE_BYTES && PieceOffset(piece) + PIECE_BYTES <= level.loaded.size(); piece++) {
        std::memcpy(level.piece.data(), level.loaded.data() + PieceOffset(piece), PIECE_BYTES);
        level.checksum += level.piece[0] + level.piece[PIECE_BYTES - 1];
    }
}

void LoadLevel(Level &level)
{
    FILE *file = std::fopen(LEVEL_FILE, "rb");
    if (file == nullptr)
        return;
    level.loaded.resize(LEVEL_BYTES);
    level.loaded.resize(std::fread(level.loaded.data(), 1, LEVEL_BYTES, file));
    std::fclose(file);
}

// --- Moving ball

// A ball moving back and forth at constant speed; a long frame shows as a visible jump.
void DrawBall(float time)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, WIDTH, HEIGHT, 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    float travel = std::fmod(time * 240.0f, 2.0f * (WIDTH - 120.0f));
    float x = 60.0f + (travel < WIDTH - 120.0f ? travel : 2.0f * (WIDTH - 120.0f) - travel);
    constexpr float Y = 200.0f;
    constexpr float RADIUS = 28.0f;
    constexpr int STEPS = 24;
    glColor3ub(240, 190, 60);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(x, Y);
    for (int step = 0; step <= STEPS; step++) {
        float angle = 6.2831853f * static_cast<float>(step) / STEPS;
        glVertex2f(x + RADIUS * std::cos(angle), Y + RADIUS * std::sin(angle));
    }
    glEnd();
}

// --- Overlay and fix panel

// Frame statistics overlay (top left), from the most recent frame statistics report.
void DrawNumbers(gl::TextFont *font, const gl::FrameReport &report)
{
    (void)font;
    perf_meter::DrawFrameMeter(report, xodk::profile::GetFrameBudget(), "FILE STALLS");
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
        std::printf("file_stalls: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *window = SDL_CreateWindow("File stalls", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr || !ui::OpenOverlay()) {
        std::printf("file_stalls: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    static Level level;
    LoadLevel(level);
    glClearColor(0.12f, 0.16f, 0.20f, 1.0f);
    gl::TextFont *font = gl::CreateTextFont();
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 1.0f, .name = "file_stalls"});
    const std::array<ui::Field, 1> fields = {ui::Field{.kind = ui::FieldKind::SWITCH, .label = "Preload", .on = &loadOnce}};
    ui::FormState form;
    std::printf("file_stalls: ready\n");

    bool running = true;
    Uint64 start = SDL_GetTicks();
    Uint64 nextPart = start + PART_MILLISECONDS;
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
                        std::printf("file_stalls: preload %s\n", loadOnce ? "on" : "off");
                }
            }
        }
        Uint64 now = SDL_GetTicks();
        if (now >= nextPart) {
            XODK_PROFILE_SCOPE("level data");
            profile::Mark("next part of the level");
            if (loadOnce)
                ReadPartFromMemory(level);
            else
                ReadPartFromDisc(level);
            nextPart = now + PART_MILLISECONDS;
        }
        glClear(GL_COLOR_BUFFER_BIT);
        DrawBall(static_cast<float>(now - start) / 1000.0f);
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
