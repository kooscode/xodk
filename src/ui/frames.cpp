// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The screen and its frames (ui.hpp): opening the canvas and the gamepads for the widgets, the frame's time, the
// theme's background and overlay. The grid, the sparks and the scanlines are XODK Dash's, from OXOS's trainers menu.

#include <xodk/ui/ui.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>
#include <vector>
#include <xodk/debug/output.hpp>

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
bool opened = false;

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
        std::vector<Rect> lines;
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

bool Open(const Theme &theme)
{
    if (opened)
        return true;
    if (!canvas::Open()) {
        // The controllers still run, so the title can still be left (BACK, a reboot).
        debug::output::Print("ui: the screen did not open\n");
        input::gamepad::Start();
        input::gamepad::SetRepeat(400, 60);
        return false;
    }
    float width = canvas::GetOutputWidth() > static_cast<int>(NARROW_SCREEN_WIDTH) ? WIDE_SCREEN_WIDTH : NARROW_SCREEN_WIDTH;
    canvas::SetLogicalSize(static_cast<int>(width), static_cast<int>(SCREEN_HEIGHT));
    SetTheme(theme);
    input::gamepad::Start();
    // A held direction repeats, so lists and menus scroll while it is held.
    input::gamepad::SetRepeat(400, 60);
    opened = true;
    return true;
}

void Close()
{
    if (!opened)
        return;
    input::gamepad::Stop();
    canvas::Close();
    opened = false;
}

Rect GetScreenArea()
{
    return Rect{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
}

// --- Frames

void BeginFrame()
{
    Clock::time_point now = Clock::now();
    if (!frameTime.started) {
        frameTime.started = true;
        frameTime.start = now;
    }
    auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(now - frameTime.start).count();
    float seconds = static_cast<float>(milliseconds) / 1000.0f;
    frameTime.frameSeconds = std::clamp(seconds - frameTime.now, 0.0f, 0.1f);
    frameTime.now = seconds;
    DrawBackground();
}

void EndFrame()
{
    DrawOverlay();
    canvas::Present();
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
