// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2004 Craig Edwards
// SPDX-FileCopyrightText: 2005 Robin Mulloy
// SPDX-FileCopyrightText: 2006 Richard Osborne
// SPDX-FileCopyrightText: 2019-2021 Stefan Schmidt
// SPDX-FileCopyrightText: 2019-2020 Jannik Vogel
// SPDX-FileCopyrightText: 2020 Bennet Blischke
// SPDX-FileCopyrightText: 2020 Matthew Lawson
// SPDX-FileCopyrightText: 2021 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// The debug screen: characters from the unscii-16 font drawn into the framebuffer the video mode has now (32, 16 or 15
// bits a pixel), which is looked up again on every call since a title may change the mode between calls.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <xodk/graphics/video.hpp>
#include <xodk/debug/screen.hpp>

namespace xodk::debug::screen {

namespace {

constexpr int FONT_WIDTH = 8;
constexpr int FONT_HEIGHT = 16;
// Characters and lines are one pixel apart.
constexpr int CHARACTER_ADVANCE = FONT_WIDTH + 1;
constexpr int LINE_ADVANCE = FONT_HEIGHT + 1;
constexpr int MARGIN = 25;
constexpr size_t MESSAGE_BYTES = 512;

constexpr uint8_t FONT[] = {
#include "font_unscii_16.inc"
};

static_assert(sizeof(FONT) == 256 * FONT_HEIGHT);

// The framebuffer and its geometry as the video mode has them now.
struct Screen {
    uint8_t *pixels;
    int width;
    int height;
    int bitsPerPixel;

    int BytesPerPixel() const
    {
        return (bitsPerPixel + 7) / 8;
    }
};

// Where the next character goes.
int cursorX = MARGIN;
int cursorY = MARGIN;

// The characters' colour (0xRRGGBB) and size (font pixels drawn as scale x scale pixels).
uint32_t textColor = 0xFFFFFF;
int textScale = 1;

// The screen in the mode's framebuffer, which use keeps from being released while the text is drawn.
Screen CurrentScreen(const graphics::video::FramebufferUse &use)
{
    graphics::video::VideoMode mode = use.Mode();
    return Screen{use.Pixels(), mode.width, mode.height, mode.bitsPerPixel};
}

// textColor in the screen's pixel format (black is zero in each).
uint32_t TextColorOf(const Screen &screen)
{
    uint32_t red = (textColor >> 16) & 0xFF;
    uint32_t green = (textColor >> 8) & 0xFF;
    uint32_t blue = textColor & 0xFF;
    switch (screen.bitsPerPixel) {
    case 32:
        return textColor & 0x00FFFFFF;
    case 16:
        return ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3);
    default:
        return ((red >> 3) << 10) | ((green >> 3) << 5) | (blue >> 3);
    }
}

// Draws character with its top left at (x, y), foreground over a black background, each font pixel as textScale x
// textScale pixels.
void DrawCharacter(const Screen &screen, uint8_t character, int x, int y, uint32_t foreground)
{
    int bytesPerPixel = screen.BytesPerPixel();
    const uint8_t *glyph = &FONT[character * FONT_HEIGHT];
    for (int row = 0; row < FONT_HEIGHT * textScale; row++) {
        uint8_t *pixel = screen.pixels + ((y + row) * screen.width + x) * bytesPerPixel;
        uint8_t glyphRow = glyph[row / textScale];
        for (int column = 0; column < FONT_WIDTH * textScale; column++) {
            bool set = (glyphRow & (0x80 >> (column / textScale))) != 0;
            uint32_t color = set ? foreground : 0;
            if (bytesPerPixel == 4) {
                uint32_t value = color;
                memcpy(pixel, &value, sizeof(value));
            } else {
                auto value = static_cast<uint16_t>(color);
                memcpy(pixel, &value, sizeof(value));
            }
            pixel += bytesPerPixel;
        }
    }
}

void NewLine()
{
    cursorY += LINE_ADVANCE * textScale;
    cursorX = MARGIN;
}

void ClearScreen(const Screen &screen)
{
    memset(screen.pixels, 0, static_cast<size_t>(screen.BytesPerPixel()) * screen.width * screen.height);
    ResetCursor();
    graphics::video::FlushFramebuffer();
}

}  // namespace

void PrintArguments(const char *format, va_list arguments)
{
    char message[MESSAGE_BYTES];
    vsnprintf(message, sizeof(message), format, arguments);
    PrintText(message);
}

void PrintText(const char *message)
{
    graphics::video::FramebufferUse use;
    Screen screen = CurrentScreen(use);
    if (screen.pixels == nullptr)
        return;
    uint32_t foreground = TextColorOf(screen);
    for (const char *next = message; *next != '\0'; next++) {
        // A full screen starts a new page from the top.
        if (cursorY >= screen.height - 2 * MARGIN || cursorY + FONT_HEIGHT * textScale > screen.height - MARGIN)
            ClearScreen(screen);
        if (*next == '\n') {
            NewLine();
        } else if (*next == '\r') {
            cursorX = MARGIN;
        } else {
            if (cursorX + FONT_WIDTH * textScale > screen.width - MARGIN)
                NewLine();
            DrawCharacter(screen, static_cast<uint8_t>(*next), cursorX, cursorY, foreground);
            cursorX += CHARACTER_ADVANCE * textScale;
            if (cursorX > screen.width - 2 * MARGIN)
                NewLine();
        }
    }
    graphics::video::FlushFramebuffer();
}

void Print(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    PrintArguments(format, arguments);
    va_end(arguments);
}

void Clear()
{
    graphics::video::FramebufferUse use;
    Screen screen = CurrentScreen(use);
    if (screen.pixels == nullptr)
        return;
    ClearScreen(screen);
}

void MoveCursor(int x, int y)
{
    graphics::video::VideoMode mode = graphics::video::GetMode();
    if (x < MARGIN || x > mode.width - MARGIN - FONT_WIDTH)
        return;
    if (y < MARGIN || y > mode.height - MARGIN - FONT_HEIGHT)
        return;
    cursorX = x;
    cursorY = y;
}

void ResetCursor()
{
    cursorX = MARGIN;
    cursorY = MARGIN;
}

void SetTextColor(uint32_t redGreenBlue)
{
    textColor = redGreenBlue & 0xFFFFFF;
}

void SetTextScale(int scale)
{
    if (scale < 1 || scale > MAXIMUM_TEXT_SCALE)
        return;
    textScale = scale;
}

}  // namespace xodk::debug::screen
