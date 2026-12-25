// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What tests/ui_host reads back from the fake canvas (fake_platform.cpp): where the widgets drew their shapes and texts, a
// checksum of the shapes, and how many draws and vertices they took.

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <xodk/graphics/canvas.hpp>

namespace fake_platform {

// Forgets the geometry drawn so far.
void ResetDrawnBounds();

// The rectangle around every vertex canvas::DrawGeometry was given since ResetDrawnBounds, in logical units with the
// offset added; all 0 when nothing was drawn. Text and plain rectangles are not in it.
[[nodiscard]] xodk::graphics::canvas::Rect GetDrawnBounds();

// A text canvas::DrawText was given since ResetDrawnBounds: where it was drawn in logical units (its position times
// the render scale, the offset added), at which render scale, the text, and its colour and font.
struct DrawnText {
    float x;
    float y;
    float scale;
    std::string text;
    xodk::graphics::canvas::Colour colour;
    xodk::graphics::canvas::Font font;
};

// The texts drawn since ResetDrawnBounds, in order.
[[nodiscard]] const std::vector<DrawnText> &GetDrawnTexts();

// A checksum of the positions and colours of every vertex canvas::DrawGeometry was given since ResetDrawnBounds: two
// frames that drew the same shapes in the same colours have the same one.
[[nodiscard]] uint32_t GetDrawnChecksum();

// The canvas::DrawGeometry calls since ResetDrawnBounds, their vertices, and how many of the calls were shaded: given
// vertices of more than one colour (a gradient, a fading rule).
struct DrawnCounts {
    int draws;
    int vertices;
    int shadedDraws;
};
[[nodiscard]] DrawnCounts GetDrawnCounts();

}  // namespace fake_platform
