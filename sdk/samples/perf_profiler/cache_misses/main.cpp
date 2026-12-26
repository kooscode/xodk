// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// cache_misses: the same work over two data layouts, 8 192 values read four times a frame. Each record of the
// scattered layout sits in a 64-byte slot (512 KB, 16 times the useful data), so every value comes from a line of its
// own; the packed layout keeps the values and tags in two contiguous arrays (64 KB, 4 cache lines' worth of values per
// line) that stay in the L2. Hardware counters (--counters cache: DCU_LINES_IN and L2_LINES_IN) show the difference in
// cache line fills per frame, and the layout span's SCOPE_COUNTERS deltas attribute it to the work.
// Fix: "Packed layout", two flat arrays instead of padded records.
// See README.md for the walkthrough.
// Controls: D-pad up/down selects a fix, A or left/right toggles it, BACK exits.

#include <GL/gl.h>
#include <SDL3/SDL.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <xodk.hpp>
#include "../common/meter.hpp"

namespace {

namespace gl = xodk::graphics::gl;
namespace profile = xodk::profile;
namespace ui = xodk::ui;
using xodk::input::gamepad::Button;

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

// The data: ITEMS records read PASSES times a frame.
constexpr int ITEMS = 8192;
constexpr int PASSES = 44;
constexpr int GRID_COLUMNS = 128;
constexpr int GRID_ROWS = ITEMS / GRID_COLUMNS;
constexpr int RECORD_BYTES = 64;
constexpr int CELL_SIZE = 2;
constexpr float SCATTERED_ORIGIN_X = 40.0f;
constexpr float PACKED_ORIGIN_X = 360.0f;
constexpr float GRID_ORIGIN_Y = 230.0f;

// Fix switch; off at start so the scattered layout is measured.
bool packedLayout = false;

// One record of the scattered layout: 8 useful bytes in a 64-byte slot, one slot per cache line.
struct alignas(RECORD_BYTES) ScatteredRecord {
    float value;
    uint32_t tag;
    uint8_t padding[RECORD_BYTES - sizeof(float) - sizeof(uint32_t)];
};
static_assert(sizeof(ScatteredRecord) == RECORD_BYTES);

struct Layout {
    std::array<ScatteredRecord, ITEMS> scattered{};
    std::array<float, ITEMS> packedValues{};
    std::array<uint32_t, ITEMS> packedTags{};
    float result = 0.0f;
};

static Layout layout;
// The cells' colours (RGBA in memory order), the same for both panels: the points of the scattered one and the
// 128 x 64 texture of the packed one.
static std::array<uint32_t, ITEMS> cellColours;
static std::array<float, ITEMS * 2> pointPositions;
static GLuint pointPositionsBuffer = 0;
static GLuint pointColoursBuffer = 0;
static GLuint packedTexture = 0;

// Shapes the values deterministically at start-up, the same in both layouts.
void MakeData()
{
    for (int index = 0; index < ITEMS; index++) {
        auto position = static_cast<float>(index);
        float value = 0.5f + 0.45f * std::sin(position * 0.017f) * std::cos(position * 0.0031f);
        auto tag = static_cast<uint32_t>(index);
        layout.scattered[static_cast<size_t>(index)].value = value;
        layout.scattered[static_cast<size_t>(index)].tag = tag;
        layout.packedValues[static_cast<size_t>(index)] = value;
        layout.packedTags[static_cast<size_t>(index)] = tag;
    }
}

// The same work over the scattered or the packed layout: one value and its tag per iteration, four passes.
void ComputeLayout(float time)
{
    XODK_PROFILE_COUNTER_SCOPE("layout");
    float total = 0.0f;
    if (packedLayout) {
        for (int pass = 0; pass < PASSES; pass++) {
            for (int index = 0; index < ITEMS; index++) {
                float value = layout.packedValues[static_cast<size_t>(index)];
                uint32_t tag = layout.packedTags[static_cast<size_t>(index)] & 63u;
                total += value * (1.0f + 0.001f * static_cast<float>(tag)) + time;
            }
        }
    } else {
        for (int pass = 0; pass < PASSES; pass++) {
            for (int index = 0; index < ITEMS; index++) {
                const ScatteredRecord &record = layout.scattered[static_cast<size_t>(index)];
                uint32_t tag = record.tag & 63u;
                total += record.value * (1.0f + 0.001f * static_cast<float>(tag)) + time;
            }
        }
    }
    layout.result = total;
}

// Colours the cells from the values, drifting with time: deep blue for low values, pale gold for high ones. Uploads
// them between the scattered panel's points and the packed panel's texture.
void UpdateColours(float phase)
{
    auto drift = static_cast<int>(phase * 6.0f);
    for (int index = 0; index < ITEMS; index++) {
        float value = layout.packedValues[static_cast<size_t>(index)];
        float shade = value + static_cast<float>(((index + drift) & 15) - 8) * 0.008f;
        shade = shade < 0.0f ? 0.0f : shade > 1.0f ? 1.0f : shade;
        auto red = static_cast<uint8_t>(24.0f + shade * 231.0f);
        auto green = static_cast<uint8_t>(40.0f + shade * shade * 190.0f);
        auto blue = static_cast<uint8_t>(120.0f + (1.0f - shade) * 120.0f);
        cellColours[static_cast<size_t>(index)] =
            static_cast<uint32_t>(red) | (static_cast<uint32_t>(green) << 8) | (static_cast<uint32_t>(blue) << 16) | 0xFF000000u;
    }
    glBindBuffer(GL_ARRAY_BUFFER, pointColoursBuffer);
    glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(cellColours.size() * sizeof(uint32_t)), cellColours.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, packedTexture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRID_COLUMNS, GRID_ROWS, GL_RGBA, GL_UNSIGNED_BYTE, cellColours.data());
}

void CreateDisplay(void)
{
    for (int row = 0; row < GRID_ROWS; row++) {
        for (int column = 0; column < GRID_COLUMNS; column++) {
            auto index = static_cast<size_t>(row * GRID_COLUMNS + column);
            pointPositions[index * 2] = SCATTERED_ORIGIN_X + static_cast<float>(column * CELL_SIZE);
            pointPositions[index * 2 + 1] = GRID_ORIGIN_Y + static_cast<float>(row * CELL_SIZE);
        }
    }
    glGenBuffers(1, &pointPositionsBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, pointPositionsBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(pointPositions.size() * sizeof(float)), pointPositions.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &pointColoursBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, pointColoursBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(cellColours.size() * sizeof(uint32_t)), cellColours.data(), GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glGenTextures(1, &packedTexture);
    glBindTexture(GL_TEXTURE_2D, packedTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, GRID_COLUMNS, GRID_ROWS, 0, GL_RGBA, GL_UNSIGNED_BYTE, cellColours.data());
    glBindTexture(GL_TEXTURE_2D, 0);
}

// The scattered panel draws one point per record (a dot per 64-byte slot); the packed panel draws its 128 x 64
// texture at 2 x 2 pixels a texel.
void DrawPanels(void)
{
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glBindBuffer(GL_ARRAY_BUFFER, pointPositionsBuffer);
    glVertexPointer(2, GL_FLOAT, 0, nullptr);
    glBindBuffer(GL_ARRAY_BUFFER, pointColoursBuffer);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, nullptr);
    glPointSize(1.0f);
    glDrawArrays(GL_POINTS, 0, ITEMS);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, packedTexture);
    float right = PACKED_ORIGIN_X + static_cast<float>(GRID_COLUMNS * CELL_SIZE);
    float bottom = GRID_ORIGIN_Y + static_cast<float>(GRID_ROWS * CELL_SIZE);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f);
    glVertex2f(PACKED_ORIGIN_X, GRID_ORIGIN_Y);
    glTexCoord2f(1.0f, 0.0f);
    glVertex2f(right, GRID_ORIGIN_Y);
    glTexCoord2f(1.0f, 1.0f);
    glVertex2f(right, bottom);
    glTexCoord2f(0.0f, 1.0f);
    glVertex2f(PACKED_ORIGIN_X, bottom);
    glEnd();
    glDisable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
}

// --- Overlay and fix panel

void DrawNumbers(gl::TextFont *font, const gl::FrameReport &report)
{
    (void)font;
    perf_meter::DrawFrameMeter(report, xodk::profile::GetFrameBudget(), "CACHE MISSES");
}

void DrawHeadings(gl::TextFont *font)
{
    gl::TextStyle heading{.scale = 1.0f, .color = 0xFFFFFFFF, .shadowColor = 0xC0000000};
    gl::TextStyle caption{.scale = 0.9f, .color = 0xFFB0D8FF, .shadowColor = 0xC0000000};
    gl::PrintString(font, SCATTERED_ORIGIN_X, 172.0f, heading, "Scattered: 64-byte records, 512 KB");
    gl::PrintString(font, SCATTERED_ORIGIN_X, 190.0f, caption, "%d dots, %d cache lines a pass", ITEMS, ITEMS);
    gl::PrintString(font, PACKED_ORIGIN_X, 172.0f, heading, "Packed: two arrays, 64 KB");
    gl::PrintString(font, PACKED_ORIGIN_X, 190.0f, caption, "%d cells, %d cache lines a pass", ITEMS, ITEMS / 8);
    gl::PrintString(font, 16.0f, 410.0f, caption, "Profile with --counters cache: DCU_LINES_IN and L2_LINES_IN in the layout span.");
}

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
        std::printf("cache_misses: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_Window *window = SDL_CreateWindow("Cache misses", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr || !ui::OpenOverlay()) {
        std::printf("cache_misses: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    MakeData();
    CreateDisplay();
    gl::TextFont *font = gl::CreateTextFont();
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 1.0f, .name = "cache_misses"});
    const std::array<ui::Field, 1> fields = {ui::Field{.kind = ui::FieldKind::SWITCH, .label = "Packed layout", .on = &packedLayout}};
    ui::FormState form;
    std::printf("cache_misses: ready\n");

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
                        std::printf("cache_misses: packed layout %s\n", packedLayout ? "on" : "off");
                }
            }
        }
        float time = static_cast<float>(SDL_GetTicks() - start) / 1000.0f;
        ComputeLayout(time);
        glClearColor(0.04f, 0.06f, 0.10f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        {
            XODK_PROFILE_SCOPE("draw grids");
            gl::BeginPass(statistics, "draw");
            glMatrixMode(GL_PROJECTION);
            glLoadIdentity();
            glOrtho(0.0f, WIDTH, HEIGHT, 0.0f, -1.0f, 1.0f);
            glMatrixMode(GL_MODELVIEW);
            glLoadIdentity();
            UpdateColours(time);
            DrawPanels();
            DrawHeadings(font);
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
