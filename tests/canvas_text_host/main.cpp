// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The canvas's pen through a loaded font's glyphs on the build machine (src/graphics/canvas/loaded_fonts.h): each glyph
// stands where FreeType's bitmap offset puts it from the pen, the pen moves by the glyph's advance, and the font's
// letter spacing adds whole output pixels after each glyph. The glyphs are Vegur Regular's F, T and P as FreeType
// renders them at 27 and 18 pixels (18 units at 720 and 480 lines): F and T stand with no pixel between them by the
// font's own metrics, and T is wider than its advance. Each check prints "canvas_text_host: PASS name" or "canvas_text_host:
// FAIL name"; the exit status is the number of failures.

#include <cstdio>
#include <string>

#include "graphics/canvas/loaded_fonts.h"

namespace {

namespace canvas = xodk::graphics::canvas;

int failures = 0;

void Check(const std::string &name, bool passed)
{
    std::printf("canvas_text_host: %s %s\n", passed ? "PASS" : "FAIL", name.c_str());
    if (!passed)
        failures++;
}

// A glyph with FreeType's advance, bitmap offset and bitmap width, in output pixels.
canvas::LoadedGlyph MakeGlyph(float advance, float left, float width)
{
    return canvas::LoadedGlyph{0, 0, width, 1, left, 0, advance};
}

// Where the ink of a glyph drawn with the pen at pen starts and ends, in output pixels.
struct Ink {
    float left;
    float right;
};

Ink FindInk(const canvas::LoadedFont &font, const canvas::LoadedGlyph &glyph, float pen)
{
    float left = pen * font.pixelsPerUnit + glyph.left;
    return Ink{left, left + glyph.width};
}

// The pixels between the ink of first and of second, drawn one after the other from a pen at 0.
float FindGap(const canvas::LoadedFont &font, const canvas::LoadedGlyph &first, const canvas::LoadedGlyph &second)
{
    return FindInk(font, second, canvas::GetPenStep(font, first)).left - FindInk(font, first, 0).right;
}

// The pen's steps and the gaps between F, T and P at 18 units on 720 lines (27 pixels) and 480 lines (18 pixels).
void TestPenSteps()
{
    canvas::LoadedFont large{};
    large.pixelsPerUnit = 1.5f;
    const canvas::LoadedGlyph largeF = MakeGlyph(12, 2, 10);
    const canvas::LoadedGlyph largeT = MakeGlyph(13, 0, 14);
    const canvas::LoadedGlyph largeP = MakeGlyph(13, 2, 11);
    Check("the pen moves by the glyph's advance", canvas::GetPenStep(large, largeF) == 12 / 1.5f && canvas::GetPenStep(large, largeT) == 13 / 1.5f);
    Check("F and T stand with no pixel between them by the font's metrics", FindGap(large, largeF, largeT) == 0);
    Check("T reaches a pixel past its advance, into a T after it", FindGap(large, largeT, largeT) == -1);
    Check("T and P keep a pixel", FindGap(large, largeT, largeP) == 1);

    large.letterSpacing = canvas::SnapLetterSpacing(0.7f, large.pixelsPerUnit);
    Check("0.7 units of letter spacing are a whole pixel at 720 lines", large.letterSpacing == 1);
    Check("the pen then moves a pixel further", canvas::GetPenStep(large, largeF) == 13 / 1.5f);
    Check("F and T are a pixel apart", FindGap(large, largeF, largeT) == 1);
    Check("T and T no longer overlap", FindGap(large, largeT, largeT) == 0);
    Check("the glyphs stay on whole pixels", FindInk(large, largeT, canvas::GetPenStep(large, largeF)).left == 13);

    canvas::LoadedFont small{};
    small.pixelsPerUnit = 1;
    const canvas::LoadedGlyph smallF = MakeGlyph(8, 1, 7);
    const canvas::LoadedGlyph smallT = MakeGlyph(9, 0, 9);
    Check("at 480 lines F and T touch as well", FindGap(small, smallF, smallT) == 0);
    small.letterSpacing = canvas::SnapLetterSpacing(0.7f, small.pixelsPerUnit);
    Check("0.7 units are a whole pixel at 480 lines too", small.letterSpacing == 1 && FindGap(small, smallF, smallT) == 1);
    Check("a spacing under half a pixel is none", canvas::SnapLetterSpacing(0.3f, 1.5f) == 0 && canvas::SnapLetterSpacing(0.4f, 1) == 0);
    Check("a negative spacing brings letters closer by whole pixels", canvas::SnapLetterSpacing(-0.7f, 1.5f) == -1);
    Check("a font keeps its own spacing by default", canvas::LoadedFont{}.letterSpacing == 0);
}

}  // namespace

int main()
{
    TestPenSteps();
    std::printf("canvas_text_host: done, %d failed\n", failures);
    return failures;
}
