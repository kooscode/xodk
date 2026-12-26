// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What canvas.cpp (which draws text) and font_loading.cpp (which reads TrueType and OpenType files with FreeType) share:
// a loaded font's glyphs in an atlas. The drawing never calls FreeType, so a title that loads no font links none.

#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <algorithm>
#include <vector>
#include <xodk/graphics/canvas.hpp>

namespace xodk::graphics::canvas {

// The characters a loaded font has glyphs for, by their place in a table: 32 to 255 (ASCII and Latin-1). Past them, the
// ranges of EXTRA_CHARACTER_RANGES the font has glyphs for, looked up by code point; any other draws as '?'.
inline constexpr uint32_t FIRST_LOADED_CHARACTER = 32;
inline constexpr uint32_t LAST_LOADED_CHARACTER = 255;
inline constexpr size_t LOADED_CHARACTER_COUNT = LAST_LOADED_CHARACTER - FIRST_LOADED_CHARACTER + 1;

// First and last code point of each range loaded past Latin-1: Latin Extended-A (Central European letters), the
// Romanian comma letters, Greek, Cyrillic, general punctuation (dashes, curly quotes, the ellipsis, the per mille), the
// euro sign and the trade mark.
struct CharacterRange {
    uint32_t first;
    uint32_t last;
};
inline constexpr CharacterRange EXTRA_CHARACTER_RANGES[] = {
    {0x0100, 0x017F}, {0x0218, 0x021B}, {0x0384, 0x03CE}, {0x0400, 0x045F}, {0x2010, 0x2027}, {0x2030, 0x203A}, {0x20AC, 0x20AC}, {0x2122, 0x2122},
};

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

// Glyphs made on demand from another font file, for the characters a loaded font has none for (font_loading.cpp).
struct FallbackGlyphs;

// A fallback glyph and the atlas it is in; atlas null when only its advance was asked for.
struct FallbackGlyph {
    const Texture *atlas;
    LoadedGlyph glyph;
};

// A loaded font: its atlas, how many output pixels it was drawn at per canvas unit, its ascent and line height in
// canvas units, and its glyphs.
struct LoadedFont {
    Texture *atlas;
    float pixelsPerUnit;
    float ascent;
    float height;
    std::array<LoadedGlyph, LOADED_CHARACTER_COUNT> glyphs;
    // The glyphs past Latin-1 the font has, by code point in increasing order.
    std::vector<uint32_t> extraCharacters;
    std::vector<LoadedGlyph> extraGlyphs;
    // The font's fallback (SetFallbackFontFile) and font_loading.cpp's functions for it, set together, so that
    // canvas.cpp names no FreeType code and a title that loads no font links none. findFallbackGlyph gives character's
    // glyph, made now when needed and marked as used in frame (draw), or only its advance (not draw); false when the
    // fallback has no such glyph or no room for it in this frame.
    // The size in pixels the font's glyphs were drawn at (0: not from a font file), which its fallback's are drawn at too.
    float sizePixels = 0;
    // The space added after each glyph, in whole output pixels (SetLetterSpacing).
    float letterSpacing = 0;
    FallbackGlyphs *fallback = nullptr;
    bool (*findFallbackGlyph)(FallbackGlyphs *fallback, uint32_t character, uint32_t frame, bool draw, FallbackGlyph *found) = nullptr;
    void (*freeFallbackGlyphs)(FallbackGlyphs *fallback) = nullptr;
};

// Whether font itself has a glyph for character (the fallback is asked for the others past Latin-1).
[[nodiscard]] inline bool HasOwnGlyph(const LoadedFont &font, uint32_t character)
{
    if (character <= LAST_LOADED_CHARACTER)
        return true;
    return std::binary_search(font.extraCharacters.begin(), font.extraCharacters.end(), character);
}

// A letter spacing of units canvas units as output pixels: whole pixels, so glyphs drawn one texel a pixel stay on
// the pixels they were made for.
[[nodiscard]] inline float SnapLetterSpacing(float units, float pixelsPerUnit)
{
    return std::round(units * pixelsPerUnit);
}

// How far glyph moves the pen in font, in canvas units: its advance as FreeType gives it and the font's letter spacing.
[[nodiscard]] inline float GetPenStep(const LoadedFont &font, const LoadedGlyph &glyph)
{
    return (glyph.advance + font.letterSpacing) / font.pixelsPerUnit;
}

// The loaded font font names, to change it, or null (canvas.cpp).
[[nodiscard]] LoadedFont *FindLoadedFontToChange(Font font);

// The frames presented so far: a fallback glyph drawn in this frame or the one before is not replaced (canvas.cpp).
[[nodiscard]] uint32_t GetFrameNumber();

// Writes width x height pixels of 0xAARRGGBB into texture at (x, y), inside it (canvas.cpp).
void WriteTexels(Texture *texture, int x, int y, int width, int height, const uint32_t *pixels);

// Output pixels per canvas unit, down the screen (1.5 for 480 units on 720 lines).
[[nodiscard]] float GetPixelsPerUnit();

// Keeps font and gives it a Font value; nothing when every value is taken.
[[nodiscard]] std::optional<Font> AddLoadedFont(const LoadedFont &font);

}  // namespace xodk::graphics::canvas
