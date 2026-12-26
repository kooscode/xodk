// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Button glyphs and hints (ui.hpp): pills with a button's name, round buttons with a letter or a shape, and the hints a
// legend shows ("A SELECT  B BACK").

#include <xodk/ui/ui.hpp>

#include "ui/scratch_text.h"

#include <algorithm>
#include <array>

namespace xodk::ui {

namespace {

using input::gamepad::Button;

// The space between a glyph and its label, and after a hint, and a hint's glyph's size at the least.
constexpr float GLYPH_GAP = 6;
constexpr float HINT_GAP = 18;
constexpr float HINT_GLYPH_SIZE = 18;

// A pill's grey at its top and its bottom, and its one grey with the theme's flatShading.
constexpr uint32_t PILL_TOP = 0xD8D8D8;
constexpr uint32_t PILL_BOTTOM = 0x8A8A8A;
constexpr uint32_t PILL_FLAT = 0xB8B8B8;

// The brightness (0 to 1) under which a flat round button's face is too dark to show on a dark panel and gets a ring,
// and the ring's width.
constexpr float DARK_FACE_BRIGHTNESS = 0.25f;
constexpr float DARK_FACE_RING_WIDTH = 1;

// The colours of the controller's buttons.
constexpr uint32_t BUTTON_A = 0x47C83E;
constexpr uint32_t BUTTON_B = 0xE53935;
constexpr uint32_t BUTTON_X = 0x2F7FE0;
constexpr uint32_t BUTTON_Y = 0xF5C518;
constexpr uint32_t BUTTON_BLACK = 0x2A2A2A;
constexpr uint32_t BUTTON_WHITE = 0xE8E8E8;

// Whether shape is one of the D-pad's arrows (or a pair of them).
bool IsArrow(ButtonShape shape)
{
    return shape >= ButtonShape::LEFT && shape <= ButtonShape::UP_DOWN;
}

// Whether shape is a pair of arrows side by side, which takes a wider pill.
bool IsArrowPair(ButtonShape shape)
{
    return shape == ButtonShape::LEFT_RIGHT || shape == ButtonShape::UP_DOWN;
}

// A solid arrow pointing in direction (LEFT, RIGHT, UP or DOWN), centred at x, y, size across.
void DrawArrow(ButtonShape direction, float x, float y, float size, Colour colour)
{
    float half = size / 2;
    float depth = size * 0.45f;
    std::array<Point, 3> points{};
    switch (direction) {
    case ButtonShape::LEFT:
        points = {{{x - depth, y}, {x + depth, y - half}, {x + depth, y + half}}};
        break;
    case ButtonShape::RIGHT:
        points = {{{x + depth, y}, {x - depth, y + half}, {x - depth, y - half}}};
        break;
    case ButtonShape::UP:
        points = {{{x, y - depth}, {x + half, y + depth}, {x - half, y + depth}}};
        break;
    default:
        points = {{{x, y + depth}, {x - half, y - depth}, {x + half, y - depth}}};
        break;
    }
    FillPolygon(points, colour, colour);
}

// The arrows of shape centred at x, y, each size across: one, or a pair side by side.
void DrawArrows(ButtonShape shape, float x, float y, float size, Colour colour)
{
    float offset = size * 0.75f;
    if (shape == ButtonShape::LEFT_RIGHT) {
        DrawArrow(ButtonShape::LEFT, x - offset, y, size, colour);
        DrawArrow(ButtonShape::RIGHT, x + offset, y, size, colour);
    } else if (shape == ButtonShape::UP_DOWN) {
        DrawArrow(ButtonShape::UP, x - offset, y, size, colour);
        DrawArrow(ButtonShape::DOWN, x + offset, y, size, colour);
    } else {
        DrawArrow(shape, x, y, size, colour);
    }
}

// A transport control centred at x, y, size across: solid shapes, each a convex polygon.
void DrawMediaShape(ButtonShape shape, float x, float y, float size, Colour colour)
{
    float half = size / 2;
    float bar = size * 0.2f;
    auto fillBar = [y, half, size, colour](float left, float width) {
        FillDown(Rect{left, y - half, width, size}, colour, colour);
    };
    // A solid triangle from its base at baseX to its tip at tipX.
    auto fillTriangle = [y, half, colour](float baseX, float tipX) {
        FillPolygon({{tipX, y}, {baseX, y + half}, {baseX, y - half}}, colour, colour);
    };
    switch (shape) {
    case ButtonShape::PLAY:
        fillTriangle(x - half * 0.75f, x + half);
        break;
    case ButtonShape::PAUSE:
        fillBar(x - half * 0.8f, size * 0.28f);
        fillBar(x + half * 0.8f - size * 0.28f, size * 0.28f);
        break;
    case ButtonShape::STOP:
        FillDown(Rect{x - half * 0.85f, y - half * 0.85f, size * 0.85f, size * 0.85f}, colour, colour);
        break;
    case ButtonShape::PREVIOUS:
        fillBar(x - half, bar);
        fillTriangle(x + half, x - half + bar);
        break;
    case ButtonShape::NEXT:
        fillBar(x + half - bar, bar);
        fillTriangle(x - half, x + half - bar);
        break;
    case ButtonShape::REWIND:
        fillTriangle(x, x - half);
        fillTriangle(x + half, x);
        break;
    case ButtonShape::FAST_FORWARD:
        fillTriangle(x - half, x);
        fillTriangle(x, x + half);
        break;
    case ButtonShape::REPEAT: {
        // A ring, and an arrow head on its top pointing the way round.
        float line = std::max(1.5f, size / 7);
        float radius = half - line / 2;
        StrokeCircle(x, y, radius, line, colour);
        float head = std::max(line * 1.6f, size * 0.24f);
        FillPolygon({{x + head, y - radius}, {x - head * 0.4f, y - radius + head}, {x - head * 0.4f, y - radius - head}}, colour, colour);
        break;
    }
    default:
        break;
    }
}

// How wide a pill glyph is: its name and a margin, or its shape.
float MeasurePill(const ButtonGlyph &glyph)
{
    if (glyph.shape != ButtonShape::LETTER)
        return IsArrowPair(glyph.shape) ? 26 : 16;
    return MeasureText(glyph.label) + 8;
}

}  // namespace

void DrawButtonShape(ButtonShape shape, float centreX, float centreY, float size, Colour colour)
{
    float x = centreX;
    float y = centreY;
    if (IsArrow(shape)) {
        DrawArrows(shape, x, y, IsArrowPair(shape) ? size * 0.6f : size, colour);
        return;
    }
    if (shape >= ButtonShape::PLAY) {
        DrawMediaShape(shape, x, y, size, colour);
        return;
    }
    float half = size / 2;
    float line = std::max(1.5f, size / 6);
    switch (shape) {
    case ButtonShape::TRIANGLE: {
        float height = size * 0.87f;
        std::array<Point, 3> outer{{{x, y - height * 0.6f}, {x + half, y + height * 0.4f}, {x - half, y + height * 0.4f}}};
        std::array<Point, 3> inner{{{x, y - height * 0.6f + line * 1.9f}, {x + half - line * 1.7f, y + height * 0.4f - line},
                                    {x - half + line * 1.7f, y + height * 0.4f - line}}};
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
    default:
        break;
    }
}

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

ButtonGlyph ArrowGlyph(ButtonShape arrows)
{
    return ButtonGlyph{false, "", arrows, Colour{1, 1, 1, 1}};
}

ButtonGlyph MediaGlyph(ButtonShape media)
{
    return ButtonGlyph{false, "", media, Colour{1, 1, 1, 1}};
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
        // A grey pill as tall as the round buttons' faces, the name (or the arrows, or the transport control) in dark.
        float height = size - 3;
        float width = MeasurePill(glyph);
        bool flat = GetTheme().flatShading;
        FillRounded(Rect{x, y + 2, width, height}, height / 2, MakeColour(flat ? PILL_FLAT : PILL_TOP), MakeColour(flat ? PILL_FLAT : PILL_BOTTOM));
        if (IsArrow(glyph.shape))
            DrawArrows(glyph.shape, x + width / 2, y + 2 + height / 2, height * 0.5f, MakeColour(0x101010));
        else if (glyph.shape != ButtonShape::LETTER)
            DrawButtonShape(glyph.shape, x + width / 2, y + 2 + height / 2, height * 0.6f, MakeColour(0x101010));
        else
            DrawText(x + 4, y + 2 + (height - GetTextHeight()) / 2, glyph.label, MakeColour(0x101010));
        return width;
    }
    float radius = size / 2;
    float centreX = x + radius;
    float centreY = y + radius;
    // A coloured face with a highlight on its upper half, and a faint glow around it; with the theme's flatShading the
    // face alone, inside a thin ring in the metal (an unlit flat lamp's) where the face is dark.
    float brightness = glyph.colour.r * 0.3f + glyph.colour.g * 0.59f + glyph.colour.b * 0.11f;
    if (GetTheme().flatShading) {
        FillCircle(centreX, centreY, radius, glyph.colour);
        if (brightness < DARK_FACE_BRIGHTNESS)
            StrokeCircle(centreX, centreY, radius - DARK_FACE_RING_WIDTH / 2, DARK_FACE_RING_WIDTH, GetTheme().metal);
    } else {
        FillCircle(centreX, centreY, radius + 1, FadeColour(glyph.colour, 0.25f), Blend::ADD);
        FillCircle(centreX, centreY, radius, glyph.colour);
        FillCircle(centreX, centreY - radius * 0.22f, radius * 0.66f, MakeColour(0xFFFFFF, 0.25f));
    }
    bool lightFace = brightness > 0.35f;
    Colour mark = lightFace ? MakeColour(0x000000) : MakeColour(0xFFFFFF);
    if (glyph.shape == ButtonShape::LETTER) {
        if (!glyph.label.empty()) {
            float textHeight = GetTextHeight();
            DrawText(centreX - MeasureText(glyph.label) / 2, centreY - textHeight / 2 + (textHeight > 8 ? 0 : 0.5f), glyph.label, mark);
        }
    } else {
        DrawButtonShape(glyph.shape, centreX, centreY, size * 0.5f, mark);
    }
    return size;
}

void AssignHint(Hint &hint, input::gamepad::Button button, std::string_view label)
{
    ButtonGlyph glyph = GamepadGlyph(button);
    hint.glyph.round = glyph.round;
    hint.glyph.label.assign(glyph.label);
    hint.glyph.shape = glyph.shape;
    hint.glyph.colour = glyph.colour;
    hint.label.assign(label);
}

float GetHintsHeight()
{
    // A pill is 3 units lower than its glyph's size: as tall as text of a built-in font, and of a taller font too.
    return std::max(HINT_GLYPH_SIZE, GetTextHeight() + 2);
}

float DrawHint(float x, float y, const Hint &hint)
{
    float size = GetHintsHeight();
    float used = DrawButtonGlyph(x, y, hint.glyph, size);
    DrawText(x + used + GLYPH_GAP, y + (size - GetTextHeight()) / 2, hint.label, GetTheme().text);
    return x + used + GLYPH_GAP + MeasureText(hint.label) + HINT_GAP;
}

float DrawHints(float x, float y, std::span<const Hint> hints)
{
    for (const Hint &hint : hints)
        x = DrawHint(x, y, hint);
    return x;
}

float MeasureHints(std::span<const Hint> hints)
{
    float width = 0;
    for (const Hint &hint : hints) {
        float glyph = hint.glyph.round ? GetHintsHeight() : MeasurePill(hint.glyph);
        width += glyph + GLYPH_GAP + MeasureText(hint.label) + HINT_GAP;
    }
    return hints.empty() ? 0 : width - HINT_GAP;
}

float DrawHints(float x, float y, std::initializer_list<Hint> hints)
{
    return DrawHints(x, y, std::span<const Hint>(hints.begin(), hints.size()));
}

float MeasureHints(std::initializer_list<Hint> hints)
{
    return MeasureHints(std::span<const Hint>(hints.begin(), hints.size()));
}

}  // namespace xodk::ui
