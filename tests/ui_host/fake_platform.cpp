// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What XODK UI calls outside itself (the canvas, the gamepad events, the video encoder, debug output, the profiler),
// faked for tests/ui_host on the build machine: nothing is drawn, text is 8 units a character and 8 tall in the
// built-in fonts and 16 by 16 in any other font (a loaded one), the logical screen is 854 x 480, no controller is
// plugged in, and nothing is recording.

#include <cstdarg>
#include <cstdio>
#include <xodk/debug/output.hpp>
#include <xodk/graphics/canvas.hpp>
#include <xodk/graphics/video.hpp>
#include <xodk/input/gamepad.hpp>
#include <xodk/profile/profile.hpp>
#include "ui/utf8.h"

namespace xodk::graphics::canvas {

namespace {

// The fake canvas's state: the clip, the offset and the logical size the UI set.
bool clipped = false;
ClipRect clip{};
Point offset{};
int logicalWidth = 854;
int logicalHeight = 480;

}  // namespace

bool Open()
{
    return true;
}

bool Open(const OpenSettings &)
{
    return true;
}

bool OpenOverlay()
{
    return true;
}

bool IsOverlay()
{
    return false;
}

void Close()
{
}

int GetOutputWidth()
{
    return 1280;
}

int GetOutputHeight()
{
    return 720;
}

void SetLogicalSize(int width, int height)
{
    logicalWidth = width;
    logicalHeight = height;
}

float GetLogicalWidth()
{
    return static_cast<float>(logicalWidth);
}

float GetLogicalHeight()
{
    return static_cast<float>(logicalHeight);
}

void SetScale(float)
{
}

void SetClip(const ClipRect *rect)
{
    clipped = rect != nullptr;
    if (rect != nullptr)
        clip = *rect;
}

bool GetClip(ClipRect *rect)
{
    if (clipped && rect != nullptr)
        *rect = clip;
    return clipped;
}

void SetOffset(float x, float y)
{
    offset = Point{x, y};
}

Point GetOffset()
{
    return offset;
}

void DrawGeometry(const Texture *, const Vertex *, int, const int *, int, Blend)
{
}

void FillRects(const Rect *, int, Colour, Blend)
{
}

void DrawLine(float, float, float, float, Colour, Blend)
{
}

void DrawTexture(const Texture *, const Rect &, Colour, Blend)
{
}

int GetTextureWidth(const Texture *)
{
    return 64;
}

int GetTextureHeight(const Texture *)
{
    return 64;
}

void DrawText(float, float, Colour, const char *, Font)
{
}

float GetFontHeight(Font font)
{
    return static_cast<int>(font) >= FONT_COUNT ? 16 : 8;
}

float MeasureText(const char *text, Font font)
{
    return GetFontHeight(font) * static_cast<float>(ui::CountCharacters(text));
}

FrameStatistics GetFrameStatistics()
{
    return FrameStatistics{};
}

void Present()
{
}

}  // namespace xodk::graphics::canvas

namespace xodk::graphics::video {

uint32_t GetEncoderSettings()
{
    return 0;
}

}  // namespace xodk::graphics::video

namespace xodk::input::gamepad {

void Start(bool)
{
}

void Stop()
{
}

void SetRepeat(int, int)
{
}

bool NextButtonEvent(ButtonEvent *)
{
    return false;
}

int CountControllers()
{
    return 0;
}

const char *DescribeButton(Button)
{
    return "";
}

}  // namespace xodk::input::gamepad

namespace xodk::debug::output {

void Print(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    std::vprintf(format, arguments);
    va_end(arguments);
}

}  // namespace xodk::debug::output

namespace xodk::profile::detail {

std::atomic<bool> recording{false};

void Write(EventType, const char *, int64_t, uint16_t)
{
}

}  // namespace xodk::profile::detail
