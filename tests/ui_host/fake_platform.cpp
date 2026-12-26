// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What XODK UI calls outside itself (the canvas, the gamepad events, the video encoder, debug output, the profiler),
// faked for tests/ui_host on the build machine: nothing is drawn, text is 8 units a character and 8 tall in the
// built-in fonts and 16 by 16 in any other font (a loaded one; the two after the first are 14 and 22 units), the logical screen is 854 x 480, no controller is
// plugged in, and nothing is recording. The fake canvas keeps the rectangle around the geometry it was given
// (fake_platform.h), so a test reads where a widget drew its shapes.

#include "fake_platform.h"

#include <algorithm>
#include <cstdarg>
#include <cstring>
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

// The render scale set, and the texts drawn since fake_platform::ResetDrawnBounds.
float renderScale = 1;
std::vector<fake_platform::DrawnText> drawnTexts;

// The corners of the geometry drawn since fake_platform::ResetDrawnBounds, and whether any was.
bool drawn = false;
Point drawnLow{};
Point drawnHigh{};

// The checksum of that geometry's positions and colours (FNV-1a over their bytes).
constexpr uint32_t CHECKSUM_START = 2166136261u;
uint32_t drawnChecksum = CHECKSUM_START;

// The DrawGeometry calls since fake_platform::ResetDrawnBounds, their vertices and the shaded ones among them.
fake_platform::DrawnCounts drawnCounts{};

void AddToChecksum(const void *data, size_t bytes)
{
    unsigned char copied[sizeof(Vertex)];
    std::memcpy(copied, data, bytes);
    for (size_t index = 0; index < bytes; index++)
        drawnChecksum = (drawnChecksum ^ copied[index]) * 16777619u;
}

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

void SetScale(float scale)
{
    renderScale = scale;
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

void DrawGeometry(const Texture *, const Vertex *vertices, int vertexCount, const int *, int, Blend)
{
    drawnCounts.draws++;
    drawnCounts.vertices += vertexCount;
    bool shaded = false;
    for (int index = 1; index < vertexCount; index++)
        shaded = shaded || std::memcmp(&vertices[index].colour, &vertices[0].colour, sizeof(Colour)) != 0;
    if (shaded)
        drawnCounts.shadedDraws++;
    for (int index = 0; index < vertexCount; index++) {
        Point position{vertices[index].position.x + offset.x, vertices[index].position.y + offset.y};
        drawnLow = drawn ? Point{std::min(drawnLow.x, position.x), std::min(drawnLow.y, position.y)} : position;
        drawnHigh = drawn ? Point{std::max(drawnHigh.x, position.x), std::max(drawnHigh.y, position.y)} : position;
        drawn = true;
        AddToChecksum(&vertices[index].position, sizeof(Point));
        AddToChecksum(&vertices[index].colour, sizeof(Colour));
    }
}

void FillRects(const Rect *, int, Colour, Blend)
{
}

Point GetPixelsPerLogicalUnit()
{
    return Point{static_cast<float>(GetOutputWidth()) / GetLogicalWidth(), static_cast<float>(GetOutputHeight()) / GetLogicalHeight()};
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

void DrawText(float x, float y, Colour colour, const char *text, Font font)
{
    drawnTexts.push_back(fake_platform::DrawnText{x * renderScale + offset.x, y * renderScale + offset.y, renderScale, text, colour, font});
}

float GetFontHeight(Font font)
{
    // The built-in fonts, then the loaded ones: 16 units, and the two after it 14 and 22.
    int loaded = static_cast<int>(font) - FONT_COUNT;
    if (loaded < 0)
        return 8;
    return loaded == 1 ? 14 : loaded == 2 ? 22 : 16;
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

namespace fake_platform {

void ResetDrawnBounds()
{
    xodk::graphics::canvas::drawn = false;
    xodk::graphics::canvas::drawnChecksum = xodk::graphics::canvas::CHECKSUM_START;
    xodk::graphics::canvas::drawnTexts.clear();
    xodk::graphics::canvas::drawnCounts = DrawnCounts{};
}

DrawnCounts GetDrawnCounts()
{
    return xodk::graphics::canvas::drawnCounts;
}

const std::vector<DrawnText> &GetDrawnTexts()
{
    return xodk::graphics::canvas::drawnTexts;
}

uint32_t GetDrawnChecksum()
{
    return xodk::graphics::canvas::drawnChecksum;
}

xodk::graphics::canvas::Rect GetDrawnBounds()
{
    using namespace xodk::graphics::canvas;
    if (!drawn)
        return Rect{};
    return Rect{drawnLow.x, drawnLow.y, drawnHigh.x - drawnLow.x, drawnHigh.y - drawnLow.y};
}

}  // namespace fake_platform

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
