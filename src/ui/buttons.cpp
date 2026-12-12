// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Button glyphs and hints (ui.hpp): pills with a button's name, round buttons with a letter or a shape, and the hints a
// legend shows ("A SELECT  B BACK").

#include <xodk/ui/ui.hpp>

#include <algorithm>

namespace xodk::ui {

namespace {

using input::gamepad::Button;

// The space between a glyph and its label, and after a hint.
constexpr float GLYPH_GAP = 6;
constexpr float HINT_GAP = 18;

// The colours of the controller's buttons.
constexpr uint32_t BUTTON_A = 0x47C83E;
constexpr uint32_t BUTTON_B = 0xE53935;
constexpr uint32_t BUTTON_X = 0x2F7FE0;
constexpr uint32_t BUTTON_Y = 0xF5C518;
constexpr uint32_t BUTTON_BLACK = 0x2A2A2A;
constexpr uint32_t BUTTON_WHITE = 0xE8E8E8;

// The shape on a round button centred at x, y, size across, in colour.
void DrawShape(ButtonShape shape, float x, float y, float size, Colour colour)
{
    float half = size / 2;
    float line = std::max(1.5f, size / 6);
    switch (shape) {
    case ButtonShape::TRIANGLE: {
        float height = size * 0.87f;
        std::vector<Point> outer{{x, y - height * 0.6f}, {x + half, y + height * 0.4f}, {x - half, y + height * 0.4f}};
        std::vector<Point> inner{{x, y - height * 0.6f + line * 1.9f}, {x + half - line * 1.7f, y + height * 0.4f - line},
                                 {x - half + line * 1.7f, y + height * 0.4f - line}};
        FillBand(outer, inner, colour);
        break;
    }
    case ButtonShape::CIRCLE:
        StrokeCircle(x, y, half - line / 2, line, colour);
        break;
    case ButtonShape::SQUARE:
        StrokeRounded(Rect{x - half, y - half, size, size}, 1, line, colour);
        break;
    case ButtonShape::CROSS: {
        float arm = half * 0.95f;
        float width = line * 0.7f;
        FillPolygon({{x - arm, y - arm + width}, {x - arm + width, y - arm}, {x + arm, y + arm - width}, {x + arm - width, y + arm}}, colour, colour);
        FillPolygon({{x + arm - width, y - arm}, {x + arm, y - arm + width}, {x - arm + width, y + arm}, {x - arm, y + arm - width}}, colour, colour);
        break;
    }
    case ButtonShape::LETTER:
        break;
    }
}

}  // namespace

ButtonGlyph PillGlyph(const std::string &label)
{
    return ButtonGlyph{false, label, ButtonShape::LETTER, Colour{1, 1, 1, 1}};
}

ButtonGlyph RoundGlyph(const std::string &letter, Colour colour)
{
    return ButtonGlyph{true, letter, ButtonShape::LETTER, colour};
}

ButtonGlyph ShapeGlyph(ButtonShape shape, Colour colour)
{
    return ButtonGlyph{true, "", shape, colour};
}

ButtonGlyph GamepadGlyph(Button button)
{
    switch (button) {
    case Button::A:
        return RoundGlyph("A", MakeColour(BUTTON_A));
    case Button::B:
        return RoundGlyph("B", MakeColour(BUTTON_B));
    case Button::X:
        return RoundGlyph("X", MakeColour(BUTTON_X));
    case Button::Y:
        return RoundGlyph("Y", MakeColour(BUTTON_Y));
    case Button::BLACK:
        return RoundGlyph("", MakeColour(BUTTON_BLACK));
    case Button::WHITE:
        return RoundGlyph("", MakeColour(BUTTON_WHITE));
    default:
        break;
    }
    return PillGlyph(input::gamepad::DescribeButton(button));
}

float DrawButtonGlyph(float x, float y, const ButtonGlyph &glyph, float size)
{
    if (!glyph.round) {
        // A grey pill as tall as the round buttons' faces, the name in dark text.
        float height = size - 3;
        float width = MeasureText(glyph.label) + 8;
        FillRounded(Rect{x, y + 2, width, height}, height / 2, MakeColour(0xD8D8D8), MakeColour(0x8A8A8A));
        DrawText(x + 4, y + 2 + (height - GetTextHeight()) / 2, glyph.label, MakeColour(0x101010));
        return width;
    }
    float radius = size / 2;
    float centreX = x + radius;
    float centreY = y + radius;
    // A coloured face with a highlight on its upper half, and a faint glow around it.
    FillCircle(centreX, centreY, radius + 1, FadeColour(glyph.colour, 0.25f), Blend::ADD);
    FillCircle(centreX, centreY, radius, glyph.colour);
    FillCircle(centreX, centreY - radius * 0.22f, radius * 0.66f, MakeColour(0xFFFFFF, 0.25f));
    bool lightFace = glyph.colour.r * 0.3f + glyph.colour.g * 0.59f + glyph.colour.b * 0.11f > 0.35f;
    Colour mark = lightFace ? MakeColour(0x000000) : MakeColour(0xFFFFFF);
    if (glyph.shape == ButtonShape::LETTER) {
        if (!glyph.label.empty()) {
            float textHeight = GetTextHeight();
            DrawText(centreX - MeasureText(glyph.label) / 2, centreY - textHeight / 2 + (textHeight > 8 ? 0 : 0.5f), glyph.label, mark);
        }
    } else {
        DrawShape(glyph.shape, centreX, centreY, size * 0.5f, mark);
    }
    return size;
}

float DrawHint(float x, float y, const Hint &hint)
{
    float used = DrawButtonGlyph(x, y, hint.glyph);
    DrawText(x + used + GLYPH_GAP, y + (18 - GetTextHeight()) / 2, hint.label, GetTheme().text);
    return x + used + GLYPH_GAP + MeasureText(hint.label) + HINT_GAP;
}

float DrawHints(float x, float y, const std::vector<Hint> &hints)
{
    for (const Hint &hint : hints)
        x = DrawHint(x, y, hint);
    return x;
}

float MeasureHints(const std::vector<Hint> &hints)
{
    float width = 0;
    for (const Hint &hint : hints) {
        float glyph = hint.glyph.round ? 18 : MeasureText(hint.glyph.label) + 8;
        width += glyph + GLYPH_GAP + MeasureText(hint.label) + HINT_GAP;
    }
    return hints.empty() ? 0 : width - HINT_GAP;
}

}  // namespace xodk::ui
