// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The screen and its frames (ui.hpp): opening the canvas and the gamepads for the widgets, the frame's time, the
// theme's background and overlay. The grid, the sparks and the scanlines were XODK Dash's first look,
// from OXOS's trainers menu.

#include <xodk/ui/ui.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
#include <xodk/debug/output.hpp>
#include <xodk/graphics/video.hpp>
#include <xodk/profile/profile.hpp>

namespace xodk::ui {

namespace canvas = graphics::canvas;

namespace {

using Clock = std::chrono::steady_clock;

// The logical height at both screen sizes; the width follows the output's shape.
constexpr float SCREEN_HEIGHT = 480;
constexpr float WIDE_SCREEN_WIDTH = 854;
constexpr float NARROW_SCREEN_WIDTH = 640;

// The frame's time (BeginFrame).
struct FrameTime {
    bool started = false;
    Clock::time_point start;
    float now = 0;
    float frameSeconds = 0;
};

FrameTime frameTime;

// When the frame began (BeginFrame), and the last finished frame's statistics (GetFrameStatistics).
Clock::time_point frameBegan;
FrameStatistics lastFrame{};
bool opened = false;

// The logical width: 854 on a wide screen (an output wider than 640 pixels: 720p, or an overlay over a 720 x 480 or
// 1080i window; or 480 lines with the console set to widescreen, which the TV stretches to 16:9), else 640.
float ChooseScreenWidth()
{
    bool wideOutput = canvas::GetOutputWidth() > static_cast<int>(NARROW_SCREEN_WIDTH);
    bool wideSetting = (graphics::video::GetEncoderSettings() & graphics::video::ENCODER_WIDESCREEN) != 0;
    bool wide = wideOutput || wideSetting;
    return wide ? WIDE_SCREEN_WIDTH : NARROW_SCREEN_WIDTH;
}

// --- The grid and the sparks

constexpr int SPARK_COUNT = 48;
// Where the grid's lines meet the horizon, from the top, as a share of the screen's height.
constexpr float HORIZON = 250.0f / 480.0f;

struct Spark {
    float x;
    float y;
    float speed;
    float size;
    float phase;
};

std::vector<Spark> sparks;  // where each spark is, rising
std::minstd_rand sparkRandom;

float RandomFraction()
{
    return std::uniform_real_distribution<float>(0.0f, 1.0f)(sparkRandom);
}

// A perspective grid in the accent sliding towards the viewer, a glow at its horizon, and sparks rising over it.
void DrawGrid(const Rect &screen)
{
    const Theme &theme = GetTheme();
    float t = GetTime();
    float horizon = screen.y + screen.h * HORIZON;
    float vanishX = screen.x + screen.w / 2;
    for (int line = -14; line <= 14; line++) {
        canvas::DrawLine(vanishX + static_cast<float>(line) * 6.0f, horizon, vanishX + static_cast<float>(line) * 70.0f, screen.y + screen.h,
                         FadeColour(theme.accent, 0.07f), Blend::ADD);
    }
    float slide = std::fmod(t * 0.35f, 1.0f);
    for (int line = 0; line < 14; line++) {
        float depth = (static_cast<float>(line) + slide) / 14.0f;
        float y = horizon + (screen.y + screen.h - horizon) * depth * depth;
        canvas::DrawLine(screen.x, y, screen.x + screen.w, y, FadeColour(theme.accent, 0.10f * depth), Blend::ADD);
    }
    FillDown(Rect{screen.x, horizon - 30, screen.w, 60}, FadeColour(theme.accent, 0), FadeColour(theme.accent, 0.05f), Blend::ADD);
    if (sparks.empty()) {
        for (int index = 0; index < SPARK_COUNT; index++)
            sparks.push_back(Spark{RandomFraction() * screen.w, RandomFraction() * screen.h, 8 + RandomFraction() * 22, 1 + RandomFraction() * 1.6f,
                                   RandomFraction() * 6.28f});
    }
    for (Spark &spark : sparks) {
        spark.y -= spark.speed * GetFrameSeconds();
        if (spark.y < -4) {
            spark.y = screen.h + 4;
            spark.x = RandomFraction() * screen.w;
        }
        float twinkle = 0.35f + 0.35f * std::sin(t * 2.5f + spark.phase);
        FillCircle(screen.x + spark.x, screen.y + spark.y, spark.size, FadeColour(theme.accentLight, twinkle * 0.5f), Blend::ADD);
    }
}

void DrawBackground()
{
    const Theme &theme = GetTheme();
    Rect screen = GetScreenArea();
    if (theme.background == Background::NONE)
        return;
    if (theme.background == Background::PICTURE && theme.backgroundPicture != nullptr) {
        canvas::DrawTexture(theme.backgroundPicture, screen, Colour{1, 1, 1, 1}, Blend::NONE);
        return;
    }
    FillDown(screen, theme.backgroundTop, theme.backgroundBottom, Blend::NONE);
    if (theme.background == Background::GRID)
        DrawGrid(screen);
}

void DrawOverlay()
{
    const Theme &theme = GetTheme();
    Rect screen = GetScreenArea();
    if (theme.scanlines) {
        // Kept from frame to frame, so the scanlines allocate nothing once made.
        static std::vector<Rect> lines;
        lines.clear();
        for (float y = screen.y; y < screen.y + screen.h; y += 3)
            lines.push_back(Rect{screen.x, y, screen.w, 1});
        canvas::FillRects(lines.data(), static_cast<int>(lines.size()), Colour{0, 0, 0, 0.18f}, Blend::BLEND);
    }
    if (theme.darkSides) {
        FillAcross(Rect{screen.x, screen.y, 60, screen.h}, MakeColour(0, 0.55f), MakeColour(0, 0));
        FillAcross(Rect{screen.x + screen.w - 60, screen.y, 60, screen.h}, MakeColour(0, 0), MakeColour(0, 0.55f));
    }
}

}  // namespace

// --- The screen

bool Open(const Theme &theme, bool waitForPads)
{
    return Open(theme, waitForPads, canvas::OpenSettings{});
}

bool Open(const Theme &theme, bool waitForPads, const canvas::OpenSettings &screen)
{
    if (opened)
        return true;
    if (!canvas::Open(screen)) {
        // The controllers still run, so the title can still be left (BACK, a reboot).
        debug::output::Print("ui: the screen did not open\n");
        input::gamepad::Start(waitForPads);
        input::gamepad::SetRepeat(400, 60);
        return false;
    }
    canvas::SetLogicalSize(static_cast<int>(ChooseScreenWidth()), static_cast<int>(SCREEN_HEIGHT));
    SetTheme(theme);
    input::gamepad::Start(waitForPads);
    // A held direction repeats, so lists and menus scroll while it is held.
    input::gamepad::SetRepeat(400, 60);
    opened = true;
    return true;
}

bool OpenOverlay(const Theme &theme)
{
    if (opened)
        return true;
    if (!canvas::OpenOverlay()) {
        debug::output::Print("ui: the overlay did not open\n");
        return false;
    }
    canvas::SetLogicalSize(static_cast<int>(ChooseScreenWidth()), static_cast<int>(SCREEN_HEIGHT));
    SetTheme(theme);
    opened = true;
    return true;
}

void Close()
{
    if (!opened)
        return;
    if (!canvas::IsOverlay())
        input::gamepad::Stop();
    canvas::Close();
    opened = false;
}

Rect GetScreenArea()
{
    return Rect{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
}

// --- Frames

// The profiler's span for the widgets' frame, from BeginFrame to the end of its drawing (not Present's wait).
constexpr const char *UI_SPAN = "ui";

void BeginFrame()
{
    profile::BeginScope(UI_SPAN);
    Clock::time_point now = Clock::now();
    frameBegan = now;
    if (!frameTime.started) {
        frameTime.started = true;
        frameTime.start = now;
    }
    auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(now - frameTime.start).count();
    float seconds = static_cast<float>(milliseconds) / 1000.0f;
    frameTime.frameSeconds = std::clamp(seconds - frameTime.now, 0.0f, 0.1f);
    frameTime.now = seconds;
    if (!canvas::IsOverlay())
        DrawBackground();
}

void EndFrame()
{
    DrawOverlay();
    // The frame's work, before Present waits for the vertical blank.
    float milliseconds = std::chrono::duration<float, std::milli>(Clock::now() - frameBegan).count();
    profile::EndScope(UI_SPAN);
    canvas::Present();
    canvas::FrameStatistics drawn = canvas::GetFrameStatistics();
    lastFrame = FrameStatistics{drawn.draws, drawn.vertices, milliseconds};
}

FrameStatistics GetFrameStatistics()
{
    return lastFrame;
}

void DrawDebugOverlay()
{
    const Theme &theme = GetTheme();
    char line[64];
    std::snprintf(line, sizeof(line), "UI %d DRAWS %d VERTICES %.2f MS", lastFrame.draws, lastFrame.vertices, lastFrame.milliseconds);
    float width = graphics::canvas::MeasureText(line, Font::MODERN_DOS_8X8) + 8;
    Rect screen = GetScreenArea();
    float x = screen.x + screen.w - width - 8;
    float y = screen.y + 6;
    Rect box{x, y, width, 12};
    canvas::FillRects(&box, 1, MakeColour(0x000000, 0.7f), Blend::BLEND);
    canvas::DrawText(x + 4, y + 2, FadeColour(theme.accentPale, 1), line, Font::MODERN_DOS_8X8);
}

void DrawDebugBounds(std::span<const Rect> rects)
{
    const Theme &theme = GetTheme();
    Colour colour = FadeColour(theme.warning, 0.8f);
    for (const Rect &rect : rects) {
        const Rect edges[4] = {{rect.x, rect.y, rect.w, 1}, {rect.x, rect.y + rect.h - 1, rect.w, 1}, {rect.x, rect.y, 1, rect.h},
                               {rect.x + rect.w - 1, rect.y, 1, rect.h}};
        canvas::FillRects(edges, 4, colour, Blend::BLEND);
    }
}

float GetTime()
{
    return frameTime.now;
}

float GetFrameSeconds()
{
    return frameTime.frameSeconds;
}

}  // namespace xodk::ui
