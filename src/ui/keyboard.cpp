// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Text boxes, the on-screen keyboard and toasts (ui.hpp). The keyboard's layouts and its moves over the keys are SDL's
// on-screen keyboard's (src/input/screen_keyboard), so a title gets the same keyboard with SDL or without it.

#include <xodk/ui/ui.hpp>

#include <algorithm>
#include <cmath>
#include "input/screen_keyboard/screen_keyboard.h"

namespace xodk::ui {

namespace {

namespace layouts = input::screen_keyboard;
using input::gamepad::Button;

constexpr float KEY_HEIGHT = 24;
constexpr float KEY_GAP = 4;
constexpr float KEYBOARD_PADDING = 10;
constexpr float HINTS_HEIGHT = 24;
// How wide the keyboard is at most, in canvas units: the letters and the keypads, as SDL's are.
constexpr float LETTERS_WIDTH = 620;
constexpr float KEYPAD_WIDTH = 280;
// A toast's time to fade in and out.
constexpr float TOAST_FADE = 0.25f;

static_assert(static_cast<int>(KeyboardLayout::IPV4) == static_cast<int>(layouts::LayoutKind::IPV4));
static_assert(static_cast<int>(KeyboardLayout::URL) == static_cast<int>(layouts::LayoutKind::URL));

const layouts::Layout &LayoutOf(const KeyboardState &keyboard)
{
    return layouts::GetLayout(static_cast<layouts::LayoutKind>(keyboard.layout));
}

// What a key shows: its label, else what it types (with shift, when the keyboard is shifted).
std::string LabelOf(const layouts::Key &key, bool shifted)
{
    std::string_view label = !key.label.empty() ? key.label : shifted ? key.shiftedText : key.text;
    return std::string(label);
}

// hints in rows of at most width each (a hint wider than width on a row of its own).
std::vector<std::vector<Hint>> WrapHints(const std::vector<Hint> &hints, float width)
{
    std::vector<std::vector<Hint>> rows(1);
    for (const Hint &hint : hints) {
        std::vector<Hint> longer = rows.back();
        longer.push_back(hint);
        if (!rows.back().empty() && MeasureHints(longer) > width)
            rows.push_back({hint});
        else
            rows.back() = longer;
    }
    return rows;
}

// Types text into box at its caret, as far as its maximum length allows.
void Type(TextBoxState &box, std::string_view text)
{
    box.caret = std::min(box.caret, box.text.size());
    if (box.maximumLength != 0 && box.text.size() + text.size() > box.maximumLength)
        return;
    box.text.insert(box.caret, text);
    box.caret += text.size();
}

void Backspace(TextBoxState &box)
{
    box.caret = std::min(box.caret, box.text.size());
    if (box.caret == 0)
        return;
    box.text.erase(box.caret - 1, 1);
    box.caret--;
}

}  // namespace

// --- Text boxes

void DrawTextBox(const Rect &box, const TextBoxState &state, bool focused, const std::string &placeholder, bool password)
{
    const Theme &theme = GetTheme();
    float radius = theme.buttonRadius;
    FillRounded(box, radius, MixColours(theme.plateBottom, MakeColour(0x000000), 0.4f), theme.plateBottom);
    if (focused) {
        float pulse = 0.7f + 0.3f * std::sin(GetTime() * 3.2f);
        DrawGlow(box, radius, FadeColour(theme.accent, 0.25f * pulse), 8);
        StrokeRounded(box, radius, 2, FadeColour(theme.accentLight, 0.9f));
    } else {
        StrokeRounded(box, radius, 1, FadeColour(theme.accent, 0.5f));
    }
    float textHeight = GetTextHeight();
    float textY = box.y + (box.h - textHeight) / 2;
    float textX = box.x + 8;
    float room = box.w - 16;
    std::string shown = password ? std::string(state.text.size(), '*') : state.text;
    if (shown.empty() && !placeholder.empty()) {
        DrawText(textX, textY, ShortenToWidth(placeholder, room), FadeColour(theme.dimText, 0.7f));
    }
    // Scrolled so the caret stays inside the box; what was typed is drawn as it is, never in the theme's capitals.
    auto width = [&theme](const std::string &text) {
        return graphics::canvas::MeasureText(text.c_str(), theme.font);
    };
    size_t caret = std::min(state.caret, shown.size());
    size_t first = 0;
    while (first < caret && width(shown.substr(first, caret - first)) > room - 4)
        first++;
    size_t last = caret;
    while (last < shown.size() && width(shown.substr(first, last + 1 - first)) <= room)
        last++;
    DrawTextInFont(textX, textY, shown.substr(first, last - first), theme.text, 1, theme.font);
    if (focused && std::fmod(GetTime(), 1.0f) < 0.6f)
        FillDown(Rect{textX + width(shown.substr(first, caret - first)), textY - 2, 2, textHeight + 4}, theme.accentPale, theme.accent);
}

// --- The on-screen keyboard

void OpenKeyboard(KeyboardState &keyboard, KeyboardLayout layout, bool capitals)
{
    keyboard.layout = layout;
    const layouts::Layout &keys = LayoutOf(keyboard);
    keyboard.row = keys.startRow;
    keyboard.column = 0;
    keyboard.shifted = keys.shifts && capitals;
}

KeyboardResult PressKeyboard(KeyboardState &keyboard, TextBoxState &box, Button button)
{
    const layouts::Layout &keys = LayoutOf(keyboard);
    auto move = [&keyboard, &keys](layouts::Move direction) {
        layouts::Selection selection = layouts::MoveSelection(keys, layouts::Selection{keyboard.row, keyboard.column}, direction);
        keyboard.row = selection.row;
        keyboard.column = selection.column;
    };
    switch (button) {
    case Button::DPAD_UP:
    case Button::LEFT_STICK_UP:
        move(layouts::Move::UP);
        break;
    case Button::DPAD_DOWN:
    case Button::LEFT_STICK_DOWN:
        move(layouts::Move::DOWN);
        break;
    case Button::DPAD_LEFT:
    case Button::LEFT_STICK_LEFT:
        move(layouts::Move::LEFT);
        break;
    case Button::DPAD_RIGHT:
    case Button::LEFT_STICK_RIGHT:
        move(layouts::Move::RIGHT);
        break;
    case Button::A: {
        const layouts::Key &key = *layouts::KeyAt(keys, keyboard.row, keyboard.column).key;
        switch (key.action) {
        case layouts::KeyAction::TYPE:
            Type(box, keyboard.shifted ? key.shiftedText : key.text);
            break;
        case layouts::KeyAction::SHIFT:
            keyboard.shifted = !keyboard.shifted;
            break;
        case layouts::KeyAction::BACKSPACE:
            Backspace(box);
            break;
        case layouts::KeyAction::ENTER:
            return KeyboardResult::ENTER;
        }
        break;
    }
    case Button::B:
        Backspace(box);
        break;
    case Button::X:
        if (!keys.spaceText.empty())
            Type(box, keys.spaceText);
        break;
    case Button::Y:
        if (keys.shifts)
            keyboard.shifted = !keyboard.shifted;
        break;
    case Button::START:
        return KeyboardResult::ENTER;
    case Button::BACK:
        return KeyboardResult::CANCEL;
    case Button::LEFT_TRIGGER:
        box.caret = std::min(box.caret, box.text.size());
        if (box.caret > 0)
            box.caret--;
        break;
    case Button::RIGHT_TRIGGER:
        box.caret = std::min(box.caret + 1, box.text.size());
        break;
    default:
        break;
    }
    return KeyboardResult::NONE;
}

std::vector<Hint> GetKeyboardHints(const KeyboardState &keyboard)
{
    const layouts::Layout &keys = LayoutOf(keyboard);
    std::vector<Hint> hints{{GamepadGlyph(Button::A), "TYPE"}, {GamepadGlyph(Button::B), "DELETE"}};
    if (!keys.spaceText.empty())
        hints.push_back({GamepadGlyph(Button::X), keys.spaceText == " " ? "SPACE" : "DOT"});
    if (keys.shifts)
        hints.push_back({GamepadGlyph(Button::Y), "SHIFT"});
    hints.push_back({GamepadGlyph(Button::START), "ENTER"});
    hints.push_back({GamepadGlyph(Button::BACK), "CANCEL"});
    return hints;
}

Rect PlaceKeyboard(const KeyboardState &keyboard, const Rect &within, float y, bool hints)
{
    const layouts::Layout &keys = LayoutOf(keyboard);
    float width = std::min(keys.columns > 3 ? LETTERS_WIDTH : KEYPAD_WIDTH, within.w);
    float keysHeight = static_cast<float>(keys.rows.size()) * (KEY_HEIGHT + KEY_GAP) - KEY_GAP;
    float hintRows = hints ? static_cast<float>(WrapHints(GetKeyboardHints(keyboard), width - 2 * KEYBOARD_PADDING).size()) : 0;
    float height = 2 * KEYBOARD_PADDING + keysHeight + (hints ? 8 + hintRows * HINTS_HEIGHT : 0);
    return Rect{within.x + (within.w - width) / 2, y, width, height};
}

void DrawKeyboard(const Rect &area, const KeyboardState &keyboard, bool hints)
{
    const Theme &theme = GetTheme();
    const layouts::Layout &keys = LayoutOf(keyboard);
    FillRounded(area, theme.panelRadius, MixColours(theme.panelTop, MakeColour(0x000000, 1), 0.2f), theme.panelBottom);
    StrokeRounded(area, theme.panelRadius, 1, FadeColour(theme.accent, 0.6f));
    float inner = area.w - 2 * KEYBOARD_PADDING;
    float keyWidth = (inner - static_cast<float>(keys.columns - 1) * KEY_GAP) / static_cast<float>(keys.columns);
    layouts::PlacedKey selected = layouts::KeyAt(keys, keyboard.row, keyboard.column);
    for (int row = 0; row < static_cast<int>(keys.rows.size()); row++) {
        int firstColumn = 0;
        for (const layouts::Key &key : keys.rows[static_cast<size_t>(row)]) {
            float keyX = area.x + KEYBOARD_PADDING + static_cast<float>(firstColumn) * (keyWidth + KEY_GAP);
            float keyY = area.y + KEYBOARD_PADDING + static_cast<float>(row) * (KEY_HEIGHT + KEY_GAP);
            Rect rect{keyX, keyY, static_cast<float>(key.columns) * keyWidth + static_cast<float>(key.columns - 1) * KEY_GAP, KEY_HEIGHT};
            bool isSelected = row == keyboard.row && selected.key == &key;
            bool lit = key.action == layouts::KeyAction::SHIFT && keyboard.shifted;
            std::string label = LabelOf(key, keyboard.shifted);
            // Measured as drawn: a key's label is never put in the theme's capitals.
            float labelWidth = graphics::canvas::MeasureText(label.c_str(), theme.font);
            float scale = labelWidth * 2 <= rect.w - 6 && GetTextHeight(2) <= rect.h - 4 ? 2.0f : 1.0f;
            float labelX = rect.x + (rect.w - labelWidth * scale) / 2;
            float labelY = rect.y + (rect.h - GetTextHeight(scale)) / 2;
            if (isSelected) {
                DrawGlow(rect, 4, FadeColour(theme.accent, 0.3f), 6);
                FillRounded(rect, 4, theme.accentLight, theme.accentDark);
                DrawTextInFont(labelX, labelY, label, theme.textOnAccent, scale, theme.font);
            } else {
                FillRounded(rect, 4, theme.plateTop, theme.plateBottom);
                StrokeRounded(rect, 4, lit ? 2.0f : 1.0f, FadeColour(lit ? theme.accentLight : theme.accent, lit ? 1.0f : 0.4f));
                DrawTextInFont(labelX, labelY, label, lit ? theme.accentPale : theme.text, scale, theme.font);
            }
            firstColumn += key.columns;
        }
    }
    if (!hints)
        return;
    // The hints under the keys, in as many centred rows as the width needs.
    float hintsY = area.y + KEYBOARD_PADDING + static_cast<float>(keys.rows.size()) * (KEY_HEIGHT + KEY_GAP) - KEY_GAP + 8;
    for (const std::vector<Hint> &row : WrapHints(GetKeyboardHints(keyboard), inner)) {
        DrawHints(area.x + (area.w - MeasureHints(row)) / 2, hintsY + 3, row);
        hintsY += HINTS_HEIGHT;
    }
}

// --- Toasts

void ShowToast(Toast &toast, const std::string &text, float seconds)
{
    toast.text = text;
    toast.shownAt = GetTime();
    toast.seconds = seconds;
}

void DrawToast(const Toast &toast, float centreX, float y)
{
    if (toast.text.empty() || toast.shownAt < 0)
        return;
    float age = GetTime() - toast.shownAt;
    if (age > toast.seconds)
        return;
    const Theme &theme = GetTheme();
    float alpha = std::min({1.0f, age / TOAST_FADE, (toast.seconds - age) / TOAST_FADE});
    float width = MeasureText(toast.text) + 32;
    Rect plate{centreX - width / 2, y, width, GetTextHeight() + 16};
    DrawGlow(plate, plate.h / 2, FadeColour(theme.accent, 0.25f * alpha), 8);
    FillRounded(plate, plate.h / 2, FadeColour(theme.plateTop, alpha), FadeColour(theme.plateBottom, alpha));
    StrokeRounded(plate, plate.h / 2, 1, FadeColour(theme.accentLight, 0.8f * alpha));
    DrawText(plate.x + 16, plate.y + 8, toast.text, FadeColour(theme.text, alpha));
}

}  // namespace xodk::ui
