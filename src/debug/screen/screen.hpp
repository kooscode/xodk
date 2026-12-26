// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2004 Craig Edwards
// SPDX-FileCopyrightText: 2005 Robin Mulloy
// SPDX-FileCopyrightText: 2019-2021 Stefan Schmidt
// SPDX-FileCopyrightText: 2026 XODK contributors

// Text on the screen without a renderer: characters (8 x 16 pixels, Latin-1, white unless SetTextColor says otherwise,
// optionally scaled up) drawn straight into the framebuffer of the current video mode, inside a 25-pixel margin,
// starting a new page from the top when the screen is full. For samples and diagnostics; titles draw text with the GPU.
// The C API is <xodk/debug/screen.h>.

#pragma once

#include <cstdarg>
#include <cstdint>

namespace xodk::debug::screen {

// Prints a printf-style message at the cursor ('\n' starts a new line, '\r' goes back to its start) and moves the cursor
// past it. A message is cut at 511 characters.
void Print(const char *format, ...) __attribute__((format(printf, 1, 2)));

// Print with its arguments in a va_list.
void PrintArguments(const char *format, va_list arguments) __attribute__((format(printf, 1, 0)));

// Prints text as it is, without formatting or the C library: usable at any IRQL, an interrupt handler's included, where
// Print's vsnprintf would reach thread-local state the interrupted context may not have.
void PrintText(const char *text);

// Blanks the screen and puts the cursor at the top left.
void Clear();

// Puts the cursor at pixel (x, y), the top left of the next character. A position outside the margins is ignored.
void MoveCursor(int x, int y);

// Puts the cursor at the top left without blanking the screen.
void ResetCursor();

// The colour of the characters printed from here on, as 0xRRGGBB (converted to the screen's format); 0xFFFFFF, white,
// at the start. Their background stays black.
void SetTextColor(uint32_t redGreenBlue);

// The size of the characters printed from here on: each pixel of the font drawn as scale x scale pixels, 1 (8 x 16, the
// start) to MAXIMUM_TEXT_SCALE; a value outside that range is ignored.
constexpr int MAXIMUM_TEXT_SCALE = 8;
void SetTextScale(int scale);

}  // namespace xodk::debug::screen
