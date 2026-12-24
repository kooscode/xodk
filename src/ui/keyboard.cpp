// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Text boxes, the on-screen keyboard and toasts (ui.hpp). The keyboard's layouts and its moves over the keys are SDL's
// on-screen keyboard's (src/input/screen_keyboard), so a title gets the same keyboard with SDL or without it.

#include <xodk/ui/ui.hpp>
#include "ui/scratch_text.h"
#include "ui/theme_private.h"
#include "ui/utf8.h"

#include <algorithm>
#include <array>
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
static_assert(static_cast<int>(KeyboardLayout::ACCENTS) == static_cast<int>(layouts::LayoutKind::ACCENTS));
static_assert(static_cast<int>(KeyboardLayout::LATIN1_ACCENTS) == static_cast<int>(layouts::LayoutKind::LATIN1_ACCENTS));
static_assert(static_cast<int>(KeyboardLayout::ALPHANUMERIC) == static_cast<int>(layouts::LayoutKind::ALPHANUMERIC));

const layouts::Layout &LayoutOf(const KeyboardState &keyboard)
{
    return layouts::GetLayout(static_cast<layouts::LayoutKind>(keyboard.layout));
}

// The word for entering the text: the keyboard's own (KeyboardState::enterLabel) or ENTER, through the translator.
std::string_view EnterWordOf(const KeyboardState &keyboard)
{
    bool own = keyboard.enterLabel != nullptr && keyboard.enterLabel[0] != '\0';
    return Translate(own ? std::string_view(keyboard.enterLabel) : std::string_view("ENTER"));
}

// What a key shows: its label, else what it types (with shift, when the keyboard is shifted).
std::string_view LabelOf(const layouts::Key &key, const KeyboardState &keyboard)
{
    if (key.action == layouts::KeyAction::ENTER)
        return EnterWordOf(keyboard);
    // A key's own label (SHIFT, SPACE, DEL) is a word, through the translator; what a key types is not.
    if (!key.label.empty())
        return Translate(key.label);
    return keyboard.shifted ? key.shiftedText : key.text;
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
    std::string typed(text);
    if (box.maximumLength != 0 && CountCharacters(box.text) + CountCharacters(typed) > box.maximumLength)
        return;
    box.text.insert(box.caret, typed);
    box.caret += typed.size();
}

void Backspace(TextBoxState &box)
{
    box.caret = std::min(box.caret, box.text.size());
    if (box.caret == 0)
        return;
    size_t previous = PreviousCharacter(box.text, box.caret);
    box.text.erase(previous, box.caret - previous);
    box.caret = previous;
}

}  // namespace

// --- Text boxes

void DrawTextBox(const Rect &box, const TextBoxState &state, bool focused, std::string_view placeholder, bool password)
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
    // A password shows a star a character; the caret counts characters there.
    size_t textCaret = std::min(state.caret, state.text.size());
    static std::string stars;
    if (password)
        stars.assign(CountCharacters(state.text), '*');
    const std::string &shown = password ? stars : state.text;
    if (shown.empty() && !placeholder.empty()) {
        static std::string shortenedPlaceholder;
        DrawText(textX, textY, ShortenInto(placeholder, room, 1, shortenedPlaceholder), FadeColour(theme.dimText, 0.7f));
    }
    // Scrolled so the caret stays inside the box; what was typed is drawn as it is, never in the theme's capitals. Parts
    // of it are measured in a buffer kept from call to call, so the box allocates nothing once it has grown.
    static std::string part;
    auto width = [&theme, &shown](size_t from, size_t to) {
        part.assign(shown, from, to - from);
        return graphics::canvas::MeasureText(part.c_str(), theme.font);
    };
    size_t caret = textCaret;
    if (password)
        caret = static_cast<size_t>(std::count_if(state.text.begin(), state.text.begin() + static_cast<std::ptrdiff_t>(textCaret), [](char byte) {
            return !ContinuesCharacter(byte);
        }));
    size_t first = 0;
    while (first < caret && width(first, caret) > room - 4)
        first = NextCharacter(shown, first);
    size_t last = caret;
    while (last < shown.size() && width(first, NextCharacter(shown, last)) <= room)
        last = NextCharacter(shown, last);
    part.assign(shown, first, last - first);
    DrawTextInFont(textX, textY, part, theme.text, 1, theme.font);
    if (focused && std::fmod(GetTime(), 1.0f) < 0.6f)
        FillDown(Rect{textX + width(first, caret), textY - 2, 2, textHeight + 4}, theme.accentPale, theme.accent);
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
        case layouts::KeyAction::PAGE: {
            // The other page, its page key under the selection; the accents a built-in font can draw (Latin-1's).
            bool builtIn = GetTheme().font == Font::MODERN_DOS_8X8 || GetTheme().font == Font::MODERN_DOS_8X16;
            bool latin1 = key.page == layouts::LayoutKind::ACCENTS && builtIn;
            keyboard.layout = latin1 ? KeyboardLayout::LATIN1_ACCENTS : static_cast<KeyboardLayout>(key.page);
            keyboard.row = static_cast<int>(LayoutOf(keyboard).rows.size()) - 1;
            break;
        }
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
        box.caret = PreviousCharacter(box.text, std::min(box.caret, box.text.size()));
        break;
    case Button::RIGHT_TRIGGER:
        box.caret = NextCharacter(box.text, std::min(box.caret, box.text.size()));
        break;
    default:
        break;
    }
    return KeyboardResult::NONE;
}

void GetKeyboardHints(const KeyboardState &keyboard, std::vector<Hint> &hints)
{
    const layouts::Layout &keys = LayoutOf(keyboard);
    // The buttons and their words, then written into the hints already there.
    std::array<std::pair<Button, std::string_view>, 6> shown{};
    size_t count = 0;
    shown[count++] = {Button::A, Translate("TYPE")};
    shown[count++] = {Button::B, Translate("DELETE")};
    if (!keys.spaceText.empty())
        shown[count++] = {Button::X, Translate(keys.spaceText == " " ? "SPACE" : "DOT")};
    if (keys.shifts)
        shown[count++] = {Button::Y, Translate("SHIFT")};
    shown[count++] = {Button::START, EnterWordOf(keyboard)};
    shown[count++] = {Button::BACK, Translate("CANCEL")};
    hints.resize(count);
    for (size_t index = 0; index < count; index++)
        AssignHint(hints[index], shown[index].first, shown[index].second);
}

std::vector<Hint> GetKeyboardHints(const KeyboardState &keyboard)
{
    std::vector<Hint> hints;
    GetKeyboardHints(keyboard, hints);
    return hints;
}

namespace {

// The keyboard's hints in rows of at most width, made again only when the layout, the width or the words change, so
// drawing the keyboard allocates nothing while it stays up.
const std::vector<std::vector<Hint>> &FindHintRows(const KeyboardState &keyboard, float width)
{
    static std::vector<std::vector<Hint>> rows;
    static int madeLayout = -1;
    static float madeWidth = -1;
    static std::string madeWord;
    static std::string madeEnterWord;
    int layout = static_cast<int>(keyboard.layout);
    const std::string &word = Translate("TYPE");
    std::string_view enterWord = EnterWordOf(keyboard);
    if (layout != madeLayout || width != madeWidth || word != madeWord || enterWord != madeEnterWord) {
        rows = WrapHints(GetKeyboardHints(keyboard), width);
        madeLayout = layout;
        madeWidth = width;
        madeWord = word;
        madeEnterWord.assign(enterWord);
    }
    return rows;
}

}  // namespace

Rect PlaceKeyboard(const KeyboardState &keyboard, const Rect &within, float y, bool hints)
{
    const layouts::Layout &keys = LayoutOf(keyboard);
    float width = std::min(keys.columns > 3 ? LETTERS_WIDTH : KEYPAD_WIDTH, within.w);
    float keysHeight = static_cast<float>(keys.rows.size()) * (KEY_HEIGHT + KEY_GAP) - KEY_GAP;
    float hintRows = hints ? static_cast<float>(FindHintRows(keyboard, width - 2 * KEYBOARD_PADDING).size()) : 0;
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
            // The label in a buffer kept between keys and frames, ended by a NUL for the canvas.
            static std::string label;
            label.assign(LabelOf(key, keyboard));
            // Measured as drawn: a key's label is never put in the theme's capitals.
            float labelWidth = graphics::canvas::MeasureText(label.c_str(), theme.font);
            float scale = labelWidth * 2 <= rect.w - 6 && GetTextHeight(2) <= rect.h - 4 ? 2.0f : 1.0f;
            // A title's own enter word may be wider than the key at the font's size: it is shortened to the key.
            if (scale == 1 && labelWidth > rect.w - 6) {
                static std::string shortened;
                AsWrittenScope asWritten;
                label.assign(ShortenInto(label, rect.w - 6, 1, shortened));
                labelWidth = graphics::canvas::MeasureText(label.c_str(), theme.font);
            }
            float labelX = rect.x + (rect.w - labelWidth * scale) / 2;
            float labelY = rect.y + (rect.h - GetTextHeight(scale)) / 2;
            if (isSelected) {
                if (!DrawThemeSurface(rect, 4, Surface::KEY, SurfaceState::LIT)) {
                    DrawGlow(rect, 4, FadeColour(theme.accent, 0.3f), 6);
                    FillRounded(rect, 4, theme.accentLight, theme.accentDark);
                }
                DrawTextInFont(labelX, labelY, label, theme.textOnAccent, scale, theme.font);
            } else {
                if (!DrawThemeSurface(rect, 4, Surface::KEY, SurfaceState::NORMAL)) {
                    FillRounded(rect, 4, theme.plateTop, theme.plateBottom);
                    StrokeRounded(rect, 4, lit ? 2.0f : 1.0f, FadeColour(lit ? theme.accentLight : theme.accent, lit ? 1.0f : 0.4f));
                }
                DrawTextInFont(labelX, labelY, label, lit ? theme.accentPale : theme.text, scale, theme.font);
            }
            firstColumn += key.columns;
        }
    }
    if (!hints)
        return;
    // The hints under the keys, in as many centred rows as the width needs.
    float hintsY = area.y + KEYBOARD_PADDING + static_cast<float>(keys.rows.size()) * (KEY_HEIGHT + KEY_GAP) - KEY_GAP + 8;
    for (const std::vector<Hint> &row : FindHintRows(keyboard, inner)) {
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
