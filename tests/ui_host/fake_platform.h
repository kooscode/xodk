// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What tests/ui_host reads back from the fake canvas (fake_platform.cpp): where the widgets drew their shapes and texts, and a checksum of the shapes.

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
// the render scale, the offset added), at which render scale, and the text.
struct DrawnText {
    float x;
    float y;
    float scale;
    std::string text;
};

// The texts drawn since ResetDrawnBounds, in order.
[[nodiscard]] const std::vector<DrawnText> &GetDrawnTexts();

// A checksum of the positions and colours of every vertex canvas::DrawGeometry was given since ResetDrawnBounds: two
// frames that drew the same shapes in the same colours have the same one.
[[nodiscard]] uint32_t GetDrawnChecksum();

}  // namespace fake_platform
