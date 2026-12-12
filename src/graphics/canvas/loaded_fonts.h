// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What canvas.cpp (which draws text) and font_loading.cpp (which reads TrueType and OpenType files with FreeType) share:
// a loaded font's glyphs in an atlas. The drawing never calls FreeType, so a title that loads no font links none.

#pragma once

#include <array>
#include <cstdint>
#include <xodk/graphics/canvas.hpp>

namespace xodk::graphics::canvas {

// The characters a loaded font has glyphs for: 32 to 255 (ASCII and Latin-1); any other draws as '?'.
inline constexpr uint32_t FIRST_LOADED_CHARACTER = 32;
inline constexpr uint32_t LAST_LOADED_CHARACTER = 255;
inline constexpr size_t LOADED_CHARACTER_COUNT = LAST_LOADED_CHARACTER - FIRST_LOADED_CHARACTER + 1;

// A glyph: where it is in the atlas (texels), where it stands from the pen (left of it, above the baseline) and how far
// it moves the pen, in output pixels.
struct LoadedGlyph {
    float x;
    float y;
    float width;
    float height;
    float left;
    float top;
    float advance;
};

// A loaded font: its atlas, how many output pixels it was drawn at per canvas unit, its ascent and line height in
// canvas units, and its glyphs.
struct LoadedFont {
    Texture *atlas;
    float pixelsPerUnit;
    float ascent;
    float height;
    std::array<LoadedGlyph, LOADED_CHARACTER_COUNT> glyphs;
};

// Output pixels per canvas unit, down the screen (1.5 for 480 units on 720 lines).
[[nodiscard]] float GetPixelsPerUnit();

// Keeps font and gives it a Font value; nothing when every value is taken.
[[nodiscard]] std::optional<Font> AddLoadedFont(const LoadedFont &font);

}  // namespace xodk::graphics::canvas
