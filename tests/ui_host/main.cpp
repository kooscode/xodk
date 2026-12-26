// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// XODK UI's logic on the build machine (src/ui on the fake platform in fake_platform.cpp, where text is 8 units a
// character): UTF-8 stepping (src/ui/utf8.h), FitScale and FitText (in the theme's font and a given one), SplitColumns
// and Inset, FindFocus, PressForm, Transition and Approach, a dialog's answers, the translator, the sizes DrawChoices'
// options give its pills, the selection bar's motion and stillness, the theme's flat shading and text shadows, the
// sizes the widgets take from the font, the fonts of menus, dialog titles and a tree's large labels, a status
// block's spacing, and the sizes of the parts a title centres in its own rows. Each check prints "ui_host: PASS name" or "ui_host: FAIL name" with what it
// got; the exit status is the number of failures.

#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include <xodk/ui/ui.hpp>
#include "fake_platform.h"
#include "input/screen_keyboard/screen_keyboard.h"
#include "ui/utf8.h"

namespace ui = xodk::ui;
using xodk::input::gamepad::Button;

namespace {

int failures = 0;

void Check(const std::string &name, bool passed, const std::string &detail = {})
{
    if (passed) {
        std::printf("ui_host: PASS %s\n", name.c_str());
        return;
    }
    failures++;
    std::printf("ui_host: FAIL %s %s\n", name.c_str(), detail.c_str());
}

void CheckNumber(const std::string &name, double got, double wanted, double slack = 0.001)
{
    Check(name, std::fabs(got - wanted) <= slack, "(got " + std::to_string(got) + ", wanted " + std::to_string(wanted) + ")");
}

bool SameRect(const ui::Rect &a, const ui::Rect &b)
{
    return std::fabs(a.x - b.x) < 0.001f && std::fabs(a.y - b.y) < 0.001f && std::fabs(a.w - b.w) < 0.001f && std::fabs(a.h - b.h) < 0.001f;
}

// --- UTF-8

void TestUtf8()
{
    const std::string mixed = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x99\x82z";  // a, é, €, a four-byte character, z
    CheckNumber("utf8 counts characters", static_cast<double>(ui::CountCharacters(mixed)), 5);
    CheckNumber("utf8 next steps over a sequence", static_cast<double>(ui::NextCharacter(mixed, 1)), 3);
    CheckNumber("utf8 next at the end stays", static_cast<double>(ui::NextCharacter(mixed, mixed.size())), static_cast<double>(mixed.size()));
    CheckNumber("utf8 previous steps back over a sequence", static_cast<double>(ui::PreviousCharacter(mixed, 6)), 3);
    CheckNumber("utf8 previous at the start stays", static_cast<double>(ui::PreviousCharacter(mixed, 0)), 0);
    CheckNumber("utf8 bytes of characters", static_cast<double>(ui::BytesOfCharacters(mixed, 3)), 6);
    CheckNumber("utf8 bytes past the end", static_cast<double>(ui::BytesOfCharacters(mixed, 99)), static_cast<double>(mixed.size()));
    const std::string truncated = "ab\xE2\x82";  // a three-byte character cut short
    CheckNumber("utf8 truncated sequence ends the text", static_cast<double>(ui::NextCharacter(truncated, 2)), 4);
    const std::string stray = "\x82" "b";  // a continuation byte with no start
    CheckNumber("utf8 stray continuation counts as none", static_cast<double>(ui::CountCharacters(stray)), 1);
    CheckNumber("utf8 empty text", static_cast<double>(ui::CountCharacters("")), 0);
}

// --- Fitting text

void TestFitText()
{
    CheckNumber("fit scale at the largest", ui::FitScale("ABCD", 100, 3, 1), 3);                 // 32 units at 1
    CheckNumber("fit scale steps down", ui::FitScale("ABCDEFGH", 100, 3, 1), 1);                 // 64 at 1, 128 at 2
    CheckNumber("fit scale none", ui::FitScale("ABCDEFGHIJKLMNOP", 100, 2, 1), 0);               // 128 at 1
    ui::FittedText empty = ui::FitText("", 50, 2, 1);
    Check("fit empty text", empty.lines.size() == 1 && empty.lines[0].empty() && empty.scale == 2);
    ui::FittedText fits = ui::FitText("HELLO", 100, 2, 1);
    Check("fit text at the largest scale", fits.scale == 2 && fits.lines.size() == 1 && fits.lines[0] == "HELLO");
    ui::FittedText wraps = ui::FitText("ONE TWO THREE FOUR", 72, 2, 1, 3);
    Check("fit text wraps at the smallest", wraps.scale == 1 && wraps.lines.size() == 3, std::to_string(wraps.lines.size()) + " lines");
    ui::FittedText limited = ui::FitText("ONE TWO THREE FOUR FIVE SIX", 72, 1, 1, 2);
    bool shortened = limited.lines.size() == 2 && limited.lines[1].size() >= 2 && limited.lines[1].substr(limited.lines[1].size() - 2) == "..";
    Check("fit text shortens the last line kept", shortened, limited.lines.empty() ? "" : limited.lines.back());
    ui::FittedText narrow = ui::FitText("WORD", 0, 1, 1);
    Check("fit text in no width still gives lines", !narrow.lines.empty());
    ui::FittedText accented = ui::FitText("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", 24, 1, 1, 1);  // five é in three characters' room
    Check("fit text never cuts a character", ui::CountCharacters(accented.lines[0]) <= 3 && accented.lines[0].find("..") != std::string::npos,
          accented.lines[0]);
    // Fitted texts are kept: the same text fitted again is the same result, not a new one.
    const ui::FittedText &kept = ui::FitText("KEPT BETWEEN FRAMES", 72, 1, 1, 3);
    Check("fit text keeps its result", &kept == &ui::FitText("KEPT BETWEEN FRAMES", 72, 1, 1, 3));
    Check("fit text keeps results apart", &kept != &ui::FitText("KEPT BETWEEN FRAMES", 80, 1, 1, 3));
    std::vector<std::string> wrapped = ui::WrapToWidth("ONE TWO THREE FOUR", 72);
    Check("wrap to width by words", wrapped.size() == 3 && wrapped[0] == "ONE TWO" && wrapped[2] == "FOUR", wrapped.empty() ? "" : wrapped[0]);
    std::vector<std::string> lines = ui::WrapToWidth("A\n\nB", 72);
    Check("wrap to width keeps empty lines", lines.size() == 3 && lines[1].empty());
    Check("shorten to width", ui::ShortenToWidth("ABCDEFGHIJ", 48) == "ABCD.." && ui::ShortenToWidth("ABC", 48) == "ABC",
          ui::ShortenToWidth("ABCDEFGHIJ", 48));
    Check("shorten to width never cuts a character", ui::ShortenToWidth("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", 24) == "\xC3\xA9..");
}

// Fitting in a given font: the fake canvas measures a loaded font 16 units a character and 16 tall, twice the theme's.
void TestFitTextInFont()
{
    const ui::Font wide = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT);
    CheckNumber("text height in a font", ui::GetTextHeight(2, wide), 32);
    Check("shorten to width in a font", ui::ShortenToWidth("ABCDEFGHIJ", 96, 1, wide) == "ABCD.." && ui::ShortenToWidth("ABCDEFGHIJ", 96) == "ABCDEFGHIJ",
          ui::ShortenToWidth("ABCDEFGHIJ", 96, 1, wide));
    Check("shorten to width in a font never cuts a character", ui::ShortenToWidth("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", 48, 1, wide) == "\xC3\xA9..");
    std::vector<std::string> wrapped = ui::WrapToWidth("ONE TWO THREE FOUR", 144, 1, wide);
    Check("wrap to width in a font", wrapped.size() == 3 && wrapped[0] == "ONE TWO" && wrapped[1] == "THREE" && wrapped[2] == "FOUR",
          std::to_string(wrapped.size()) + " lines");
    Check("wrap to width in the theme's font is unchanged", ui::WrapToWidth("ONE TWO THREE FOUR", 144).size() == 1);
    std::vector<std::string> accents = ui::WrapToWidth("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", 32, 1, wide);
    Check("wrap to width in a font never cuts a character", accents.size() == 3 && accents[0] == "\xC3\xA9\xC3\xA9" && accents[2] == "\xC3\xA9",
          std::to_string(accents.size()) + " lines");
    CheckNumber("fit scale in a font", ui::FitScale("HELLO", 100, 2, 1, wide), 1);
    CheckNumber("fit scale in the theme's font is unchanged", ui::FitScale("HELLO", 100, 2, 1), 2);
    CheckNumber("fit scale in a font that fits at none", ui::FitScale("HELLO", 60, 2, 1, wide), 0);
    const ui::FittedText &inTheme = ui::FitText("ONE TWO THREE FOUR", 144, 1, 1, 2);
    const ui::FittedText &inFont = ui::FitText("ONE TWO THREE FOUR", 144, 1, 1, 2, wide);
    Check("fit text in a font wraps by that font's widths", inTheme.lines.size() == 1 && inFont.lines.size() == 2 && inFont.lines[0] == "ONE TWO",
          std::to_string(inFont.lines.size()) + " lines");
    Check("fit text in a font shortens the last line kept", inFont.lines.size() == 2 && inFont.lines[1] == "THREE F..",
          inFont.lines.size() == 2 ? inFont.lines[1] : "");
    Check("fit text keeps the fonts' results apart", &inFont != &inTheme && &inFont == &ui::FitText("ONE TWO THREE FOUR", 144, 1, 1, 2, wide));
    CheckNumber("fitted height in a font", ui::MeasureFittedHeight(inFont, 2, wide), 2 * 16 + 2);
    CheckNumber("fitted height in the theme's font", ui::MeasureFittedHeight(inFont, 2), 2 * 8 + 2);
    CheckNumber("drawing fitted text in a font returns its height", ui::DrawFittedText(0, 0, inFont, ui::GetTheme().text, 2, wide), 2 * 16 + 2);
    CheckNumber("drawing it centred returns the same", ui::DrawFittedTextCentred(100, 0, inFont, ui::GetTheme().text, 2, wide), 2 * 16 + 2);
    CheckNumber("the theme's font is back afterwards", ui::MeasureText("AB"), 16);
}

// --- Layout

void TestLayout()
{
    std::vector<ui::Rect> equal = ui::SplitColumns(ui::Rect{0, 10, 100, 20}, 4, 0);
    Check("split equal columns", equal.size() == 4 && SameRect(equal[1], ui::Rect{25, 10, 25, 20}));
    const float weights[] = {1, 3};
    std::vector<ui::Rect> weighted = ui::SplitColumns(ui::Rect{0, 0, 110, 10}, weights, 10);
    Check("split weighted columns with a gap", SameRect(weighted[0], ui::Rect{0, 0, 25, 10}) && SameRect(weighted[1], ui::Rect{35, 0, 75, 10}));
    const float zero[] = {0, 0};
    std::vector<ui::Rect> none = ui::SplitColumns(ui::Rect{0, 0, 100, 10}, zero, 0);
    Check("split with no weight gives empty columns", none.size() == 2 && none[0].w == 0 && none[1].w == 0);
    std::vector<ui::Rect> tight = ui::SplitColumns(ui::Rect{0, 0, 10, 10}, 3, 20);
    Check("split narrower than its gaps gives empty columns", tight.size() == 3 && tight[0].w == 0 && tight[2].w == 0);
    ui::Rect into[2];
    ui::SplitColumns(ui::Rect{0, 0, 110, 10}, weights, 10, into);
    Check("split into storage matches", SameRect(into[1], weighted[1]));
    Check("inset", SameRect(ui::Inset(ui::Rect{10, 10, 100, 50}, 5), ui::Rect{15, 15, 90, 40}));
    Check("inset past the middle is empty", ui::Inset(ui::Rect{0, 0, 10, 10}, 8).w == 0);
    ui::Stack rows(ui::Rect{0, 0, 100, 50}, 5);
    ui::Rect first = rows.Row(20);
    ui::Rect second = rows.Row(20);
    Check("stack rows with a gap", SameRect(first, ui::Rect{0, 0, 100, 20}) && SameRect(second, ui::Rect{0, 25, 100, 20}) && rows.Rest().h == 0);
    CheckNumber("centre in a row", ui::CentreIn(ui::Rect{0, 10, 50, 30}, 10), 20);
}

// --- Focus

void TestFocus()
{
    // Four controls in a square, a fifth far to the right of the top row.
    const std::vector<ui::Rect> targets{{0, 0, 10, 10}, {20, 0, 10, 10}, {0, 20, 10, 10}, {20, 20, 10, 10}, {200, 0, 10, 10}};
    Check("focus right", ui::FindFocus(targets, 0, ui::Direction::RIGHT) == 1);
    Check("focus down", ui::FindFocus(targets, 0, ui::Direction::DOWN) == 2);
    Check("focus left", ui::FindFocus(targets, 3, ui::Direction::LEFT) == 2);
    Check("focus up", ui::FindFocus(targets, 3, ui::Direction::UP) == 1);
    Check("focus with nothing that way stays", ui::FindFocus(targets, 0, ui::Direction::UP) == 0);
    Check("focus prefers what lies in line", ui::FindFocus(targets, 1, ui::Direction::RIGHT) == 4);
    Check("focus out of range stays", ui::FindFocus(targets, 9, ui::Direction::RIGHT) == 9 && ui::FindFocus(targets, -1, ui::Direction::LEFT) == -1);
    // ui_gallery's WIDGETS tab at 854 units: a selector at the right of one row, two radio buttons and choices at the
    // left of the next, two halves below, a slider under them. Up and down never skip a row.
    const std::vector<ui::Rect> rows{{560, 1, 110, 22}, {36, 30, 70, 20}, {106, 30, 70, 20}, {232, 26, 210, 24},
                                     {32, 64, 385, 28}, {427, 64, 385, 28}, {32, 138, 730, 12}};
    Check("focus up from the right half goes to the row above", ui::FindFocus(rows, 5, ui::Direction::UP) == 3);
    Check("focus up from the left half goes to the row above", ui::FindFocus(rows, 4, ui::Direction::UP) == 2);
    Check("focus down from the selector goes to the next row", ui::FindFocus(rows, 0, ui::Direction::DOWN) == 3);
    Check("focus up from the slider goes to the halves", ui::FindFocus(rows, 6, ui::Direction::UP) == 4);
    Check("focus up from the radio row goes to the selector", ui::FindFocus(rows, 1, ui::Direction::UP) == 0);
    Check("focus right stays in its row", ui::FindFocus(rows, 2, ui::Direction::RIGHT) == 3);
    Check("focus right at a row's end stays", ui::FindFocus(rows, 5, ui::Direction::RIGHT) == 5);
    Check("focus down from the choices goes to the half under them", ui::FindFocus(rows, 3, ui::Direction::DOWN) == 4);
    // A sidebar beside content that starts lower: right still reaches the content.
    const std::vector<ui::Rect> sidebar{{0, 0, 100, 20}, {0, 30, 100, 20}, {150, 100, 200, 30}};
    Check("focus right with nothing in line takes the nearest", ui::FindFocus(sidebar, 0, ui::Direction::RIGHT) == 2);
    const std::vector<ui::Rect> tie{{0, 0, 10, 10}, {20, -5, 10, 10}, {20, 5, 10, 10}};
    Check("focus tie takes the first", ui::FindFocus(tie, 0, ui::Direction::RIGHT) == 1);
    Check("press focus reads the D-pad", ui::PressFocus(targets, 0, Button::DPAD_RIGHT) == 1 && ui::PressFocus(targets, 0, Button::A) == 0);
}

// --- Forms

void TestForms()
{
    bool on = false;
    int choice = 0;
    int level = 9;
    bool greyed = false;
    ui::TextBoxState text{"NAME", 4, 16};
    std::vector<ui::Field> fields{
        ui::Field{.kind = ui::FieldKind::SWITCH, .label = "SWITCH", .on = &on},
        ui::Field{.kind = ui::FieldKind::SWITCH, .label = "GREYED", .on = &greyed, .usable = false},
        ui::Field{.kind = ui::FieldKind::CHOICE, .label = "CHOICE", .value = &choice, .choices = {"A", "B", "C"}},
        ui::Field{.kind = ui::FieldKind::SLIDER, .label = "SLIDER", .value = &level, .minimum = 0, .maximum = 10},
        ui::Field{.kind = ui::FieldKind::TEXT, .label = "TEXT", .text = &text},
    };
    ui::FormState form;
    ui::FormPress press = ui::PressForm(fields, form, Button::DPAD_RIGHT);
    Check("form switch on with right", on && press.result == ui::FormResult::CHANGED);
    press = ui::PressForm(fields, form, Button::DPAD_RIGHT);
    Check("form switch already on is no change", press.result == ui::FormResult::NONE);
    press = ui::PressForm(fields, form, Button::A);
    Check("form A turns a switch over", !on && press.result == ui::FormResult::CHANGED);
    press = ui::PressForm(fields, form, Button::DPAD_UP);
    Check("form up on the first field", press.result == ui::FormResult::PAST_START && form.selected == 0);
    press = ui::PressForm(fields, form, Button::DPAD_DOWN);
    Check("form down passes a greyed field", form.selected == 2 && press.result == ui::FormResult::NONE);
    press = ui::PressForm(fields, form, Button::DPAD_LEFT);
    Check("form choice stops at its first", choice == 0 && press.result == ui::FormResult::NONE);
    static_cast<void>(ui::PressForm(fields, form, Button::A));
    static_cast<void>(ui::PressForm(fields, form, Button::A));
    static_cast<void>(ui::PressForm(fields, form, Button::A));
    Check("form A takes the next choice round", choice == 0);
    static_cast<void>(ui::PressForm(fields, form, Button::DPAD_DOWN));
    static_cast<void>(ui::PressForm(fields, form, Button::DPAD_RIGHT));
    press = ui::PressForm(fields, form, Button::DPAD_RIGHT);
    Check("form slider stops at its maximum", level == 10 && press.result == ui::FormResult::NONE);
    static_cast<void>(ui::PressForm(fields, form, Button::DPAD_DOWN));
    press = ui::PressForm(fields, form, Button::A);
    Check("form A on text asks the title", press.result == ui::FormResult::ACTIVATED && press.field == 4);
    press = ui::PressForm(fields, form, Button::DPAD_DOWN);
    Check("form down on the last field", press.result == ui::FormResult::PAST_END && form.selected == 4);
    form.selected = 99;
    press = ui::PressForm(fields, form, Button::B);
    Check("form selection out of range comes back", form.selected == 4 && press.result == ui::FormResult::NONE);
    ui::FormState empty;
    Check("form with no fields", ui::PressForm({}, empty, Button::A).result == ui::FormResult::NONE);
}

// --- Motion

void TestMotion()
{
    // A frame's time past half a second, so a transition can have started half a second ago (a start below 0 means
    // none).
    ui::BeginFrame();
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    ui::BeginFrame();
    float now = ui::GetTime();
    ui::Transition instant{0, 5, now, 0, ui::Ease::SMOOTH};
    CheckNumber("transition of no time is at its end", ui::GetTransitionValue(instant), 5);
    ui::Transition past{0, 5, now - 10, 0.25f, ui::Ease::LINEAR};
    CheckNumber("transition past its time stays at its end", ui::GetTransitionValue(past), 5);
    Check("transition past its time is done", ui::IsTransitionDone(past));
    ui::Transition idle;
    CheckNumber("transition not started is at its target", ui::GetTransitionValue(idle), 0);
    for (auto [ease, wanted, name] : {std::tuple{ui::Ease::LINEAR, 0.5, "linear"}, std::tuple{ui::Ease::SMOOTH, 0.5, "smooth"},
                                      std::tuple{ui::Ease::OUT, 0.75, "out"}}) {
        ui::Transition half{0, 1, now - 0.5f, 1.0f, ease};
        CheckNumber(std::string("transition half way, ") + name, ui::GetTransitionValue(half), wanted, 0.02);
    }
    // Approach takes its step for each 60th of a second the frame took.
    ui::BeginFrame();
    std::this_thread::sleep_for(std::chrono::milliseconds(33));
    ui::BeginFrame();
    float seconds = ui::GetFrameSeconds();
    double wanted = 1.0 - std::pow(0.7, seconds * 60.0);
    CheckNumber("approach follows the frame's time", ui::Approach(0, 1, 0.3f), wanted, 0.0005);
    Check("approach jumps from below 0", ui::Approach(-1, 4) == 4);
}

// --- The keyboard's accented letters

void TestAccents()
{
    // A loaded font's value (past the built-in ones) in the theme: the full accents page.
    ui::Theme theme = ui::PlainTheme();
    theme.font = static_cast<ui::Font>(2);
    ui::SetTheme(theme);
    ui::KeyboardState keyboard;
    ui::OpenKeyboard(keyboard, ui::KeyboardLayout::TEXT);
    ui::TextBoxState box{"", 0, 16};
    // TEXT's page key is on its bottom row, after SHIFT.
    keyboard.row = 4;
    keyboard.column = 2;
    static_cast<void>(ui::PressKeyboard(keyboard, box, Button::A));
    Check("keyboard page key shows the accents", keyboard.layout == ui::KeyboardLayout::ACCENTS && keyboard.row == 5);
    keyboard.row = 2;
    keyboard.column = 1;
    static_cast<void>(ui::PressKeyboard(keyboard, box, Button::A));
    Check("keyboard types an accented letter", box.text == "\xC3\xB6" && box.caret == 2, box.text);
    static_cast<void>(ui::PressKeyboard(keyboard, box, Button::Y));
    keyboard.row = 3;
    keyboard.column = 3;
    static_cast<void>(ui::PressKeyboard(keyboard, box, Button::A));
    Check("keyboard types a Central European capital", box.text == "\xC3\xB6\xC5\x81", box.text);
    static_cast<void>(ui::PressKeyboard(keyboard, box, Button::B));
    Check("keyboard deletes a whole letter", box.text == "\xC3\xB6" && box.caret == 2, box.text);
    keyboard.row = 5;
    keyboard.column = 2;
    static_cast<void>(ui::PressKeyboard(keyboard, box, Button::A));
    Check("keyboard page key goes back", keyboard.layout == ui::KeyboardLayout::TEXT && keyboard.row == 4);
    ui::TextBoxState full{"\xC3\xA9\xC3\xA9", 4, 2};
    keyboard.row = 1;
    keyboard.column = 0;
    static_cast<void>(ui::PressKeyboard(keyboard, full, Button::A));
    Check("keyboard counts its limit in characters", full.text == "\xC3\xA9\xC3\xA9", full.text);
    // B deletes and BACK cancels, unless the keyboard has B cancel: then B deletes nothing and the hints say so.
    auto hasHint = [](const ui::KeyboardState &state, Button button, std::string_view label) {
        for (const ui::Hint &hint : ui::GetKeyboardHints(state)) {
            if (hint.label == label)
                return hint.glyph.round == ui::GamepadGlyph(button).round && hint.glyph.label == ui::GamepadGlyph(button).label;
        }
        return false;
    };
    ui::KeyboardState keypad;
    ui::OpenKeyboard(keypad, ui::KeyboardLayout::IPV4);
    ui::TextBoxState address{"10.0.2.15", 9, 15};
    Check("B deletes by default", ui::PressKeyboard(keypad, address, Button::B) == ui::KeyboardResult::NONE && address.text == "10.0.2.1", address.text);
    Check("BACK cancels", ui::PressKeyboard(keypad, address, Button::BACK) == ui::KeyboardResult::CANCEL);
    Check("the hints name B DELETE and BACK CANCEL", hasHint(keypad, Button::B, "DELETE") && hasHint(keypad, Button::BACK, "CANCEL"));
    keypad.cancelWithB = true;
    Check("with cancelWithB, B cancels and deletes nothing",
          ui::PressKeyboard(keypad, address, Button::B) == ui::KeyboardResult::CANCEL && address.text == "10.0.2.1", address.text);
    Check("BACK still cancels", ui::PressKeyboard(keypad, address, Button::BACK) == ui::KeyboardResult::CANCEL);
    Check("the hints then name B CANCEL alone", hasHint(keypad, Button::B, "CANCEL") && !hasHint(keypad, Button::B, "DELETE")
                                                    && !hasHint(keypad, Button::BACK, "CANCEL"));
    keypad.row = 3;
    keypad.column = 2;
    Check("the DEL key still deletes", ui::PressKeyboard(keypad, address, Button::A) == ui::KeyboardResult::NONE && address.text == "10.0.2.", address.text);
    ui::SetTheme(ui::PlainTheme());
    keyboard.row = 4;
    keyboard.column = 2;
    static_cast<void>(ui::PressKeyboard(keyboard, box, Button::A));
    Check("keyboard with a built-in font shows Latin-1's accents", keyboard.layout == ui::KeyboardLayout::LATIN1_ACCENTS && keyboard.row == 3);
}

// --- Words

void TestWords()
{
    Check("words are English without a translator", ui::Translate("YES") == "YES");
    xodk::runtime::files::ini::Document words = xodk::runtime::files::ini::Document::ParseText("[de]\nYES = JA\n");
    ui::SetTranslator(ui::MakeIniTranslator(words, "de"));
    Check("words through a translator", ui::Translate("YES") == "JA" && ui::Translate("NO") == "NO");
    Check("words keep their translation", &ui::Translate("YES") == &ui::Translate("YES"));
    ui::SetTranslator({});
    Check("words back to English", ui::Translate("YES") == "YES");
    // Past 512 different words, more are answered without being kept: the cache stops growing.
    for (int word = 0; word < 600; word++)
        static_cast<void>(ui::Translate("WORD " + std::to_string(word)));
    const std::string &passing = ui::Translate("ONE MORE WORD");
    Check("words past the kept ones still translate", passing == "ONE MORE WORD" && ui::Translate("YES") == "YES");
    // The transport controls: a pill glyph of each is as wide as a single arrow's, and a hint with one measures as it
    // draws.
    bool pills = true;
    for (int shape = static_cast<int>(ui::ButtonShape::PLAY); shape <= static_cast<int>(ui::ButtonShape::REPEAT); shape++) {
        ui::ButtonGlyph media = ui::MediaGlyph(static_cast<ui::ButtonShape>(shape));
        pills = pills && !media.round && media.shape == static_cast<ui::ButtonShape>(shape) && ui::DrawButtonGlyph(0, 0, media) == 16;
    }
    Check("media glyphs are pills as wide as an arrow's", pills && ui::DrawButtonGlyph(0, 0, ui::ArrowGlyph(ui::ButtonShape::LEFT)) == 16);
    Check("a pair of arrows keeps its wider pill", ui::DrawButtonGlyph(0, 0, ui::ArrowGlyph(ui::ButtonShape::LEFT_RIGHT)) == 26);
    ui::ButtonGlyph roundPause = ui::ShapeGlyph(ui::ButtonShape::PAUSE, ui::GetTheme().accent);
    CheckNumber("a round media glyph is as wide as its size", ui::DrawButtonGlyph(0, 0, roundPause, 24), 24);
    std::vector<ui::Hint> mediaHints{{ui::MediaGlyph(ui::ButtonShape::PLAY), "RESUME"}, {ui::MediaGlyph(ui::ButtonShape::NEXT), "SKIP"}};
    CheckNumber("hints with media glyphs measure as they draw", ui::DrawHints(10, 0, mediaHints) - 10, ui::MeasureHints(mediaHints) + 18);
    Check("the media shapes follow the arrows", static_cast<int>(ui::ButtonShape::PLAY) == static_cast<int>(ui::ButtonShape::UP_DOWN) + 1
                                                    && static_cast<int>(ui::ButtonShape::REPEAT) == static_cast<int>(ui::ButtonShape::PLAY) + 7);
    // A braced list draws as the vector does.
    std::vector<ui::Hint> hints{{ui::GamepadGlyph(Button::A), "SELECT"}, {ui::PillGlyph("LT RT"), "TABS"}};
    CheckNumber("hints from a braced list measure as from a vector",
                ui::MeasureHints({{ui::GamepadGlyph(Button::A), "SELECT"}, {ui::PillGlyph("LT RT"), "TABS"}}), ui::MeasureHints(hints));
    std::array<ui::Rect, 4> split{};
    ui::SplitColumns(ui::Rect{0, 0, 100, 10}, split, 4);
    std::vector<ui::Rect> equal = ui::SplitColumns(ui::Rect{0, 0, 100, 10}, 4, 4);
    Check("equal split into storage matches", SameRect(split[3], equal[3]) && SameRect(split[1], equal[1]));
    // Hints into a kept list match the ones returned, and reuse the list.
    ui::KeyboardState keyboard;
    ui::OpenKeyboard(keyboard, ui::KeyboardLayout::TEXT);
    std::vector<ui::Hint> kept;
    ui::GetKeyboardHints(keyboard, kept);
    std::vector<ui::Hint> returned = ui::GetKeyboardHints(keyboard);
    bool sameHints = kept.size() == returned.size();
    for (size_t index = 0; sameHints && index < kept.size(); index++)
        sameHints = kept[index].label == returned[index].label && kept[index].glyph.label == returned[index].glyph.label;
    Check("keyboard hints into a kept list", sameHints && kept.size() == 6);
    ui::Dialog dialog;
    dialog.confirm = "A LONG CONFIRM LABEL";
    dialog.timeoutAnswer = ui::DialogAnswer::CONFIRM;
    dialog.showCountdown = true;
    dialog.secondsLeft = 4.2f;
    ui::GetDialogHints(dialog, kept);
    Check("dialog hints into a kept list", kept.size() == 2 && kept[0].label == "A LONG CONFIRM LABEL 5" && kept[1].label == "NO", kept[0].label);
    dialog.kind = ui::DialogKind::NOTICE;
    dialog.showCountdown = false;
    ui::GetDialogHints(dialog, kept);
    Check("dialog hints shrink with the dialog", kept.size() == 1 && kept[0].label == "OK" && ui::GetDialogHints(dialog).size() == 1);
}

// --- The keyboard's letters-and-digits layout and its enter word

void TestKeyboardLayouts()
{
    ui::KeyboardState keyboard;
    ui::OpenKeyboard(keyboard, ui::KeyboardLayout::ALPHANUMERIC, true);
    Check("the alphanumeric keyboard opens on its letters, shifted", keyboard.row == 1 && keyboard.column == 0 && keyboard.shifted);
    ui::TextBoxState box;
    // Every key pressed, with and without shift: whatever is typed is a letter or a digit.
    int enters = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int row = 0; row < 5; row++) {
            for (int column = 0; column < 10; column++) {
                keyboard.row = row;
                keyboard.column = column;
                bool shifted = keyboard.shifted;
                if (ui::PressKeyboard(keyboard, box, Button::A) == ui::KeyboardResult::ENTER)
                    enters++;
                keyboard.shifted = shifted;
            }
        }
        keyboard.shifted = !keyboard.shifted;
    }
    bool onlyLettersAndDigits = !box.text.empty();
    for (char character : box.text)
        onlyLettersAndDigits = onlyLettersAndDigits && std::isalnum(static_cast<unsigned char>(character)) != 0;
    Check("its keys type letters and digits only", onlyLettersAndDigits, box.text);
    Check("its letters follow shift and its digits do not", box.text.find('A') != std::string::npos && box.text.find('a') != std::string::npos
                                                               && box.text.find('!') == std::string::npos);
    Check("its enter key spans half the bottom row", enters == 2 * 5, std::to_string(enters));
    std::string before = box.text;
    static_cast<void>(ui::PressKeyboard(keyboard, box, Button::X));
    Check("X types nothing on it", box.text == before);
    static_cast<void>(ui::PressKeyboard(keyboard, box, Button::B));
    Check("B still deletes", ui::CountCharacters(box.text) + 1 == ui::CountCharacters(before));
    std::vector<ui::Hint> hints = ui::GetKeyboardHints(keyboard);
    bool noSpaceHint = hints.size() == 5;
    for (const ui::Hint &hint : hints)
        noSpaceHint = noSpaceHint && hint.label != "SPACE" && hint.label != "DOT";
    Check("its hints name no space", noSpaceHint, std::to_string(hints.size()) + " hints");
    Check("START enters and BACK cancels on it", ui::PressKeyboard(keyboard, box, Button::START) == ui::KeyboardResult::ENTER
                                                     && ui::PressKeyboard(keyboard, box, Button::BACK) == ui::KeyboardResult::CANCEL);
    ui::Rect placed = ui::PlaceKeyboard(keyboard, ui::Rect{0, 0, 854, 480}, 100);
    CheckNumber("it is as wide as the letters' layouts", placed.w, 620);

    // The enter word: on START's hint, translated, kept when the keyboard is opened again, ENTER when there is none.
    ui::KeyboardState text;
    ui::OpenKeyboard(text, ui::KeyboardLayout::TEXT);
    Check("the enter word is ENTER by itself", ui::GetKeyboardHints(text)[4].label == "ENTER", ui::GetKeyboardHints(text)[4].label);
    text.enterLabel = "SIGN IN";
    Check("a keyboard's own enter word is on START's hint", ui::GetKeyboardHints(text)[4].label == "SIGN IN", ui::GetKeyboardHints(text)[4].label);
    ui::OpenKeyboard(text, ui::KeyboardLayout::EMAIL);
    Check("opening another layout keeps the enter word", ui::GetKeyboardHints(text)[4].label == "SIGN IN");
    ui::SetTranslator([](std::string_view english) {
        return std::string(english == "SIGN IN" ? "ANMELDEN" : english);
    });
    Check("the enter word is translated", ui::GetKeyboardHints(text)[4].label == "ANMELDEN", ui::GetKeyboardHints(text)[4].label);
    ui::SetTranslator({});
    text.enterLabel = "";
    Check("an empty enter word is ENTER", ui::GetKeyboardHints(text)[4].label == "ENTER");
    // Drawn with a word wider than its key: the keyboard still places and draws.
    text.enterLabel = "A VERY LONG WORD FOR THE ENTER KEY";
    ui::BeginFrame();
    ui::DrawKeyboard(ui::PlaceKeyboard(text, ui::Rect{0, 0, 300, 480}, 100), text);
    ui::EndFrame();
    Check("the enter key still enters with its own word", ui::PressKeyboard(text, box, Button::START) == ui::KeyboardResult::ENTER);
}

// --- A dialog's answers

// Each pad button's answer on dialog, as "A B X Y START" answers in a row of digits (DialogAnswer's values).
std::string AnswersOf(const ui::Dialog &dialog)
{
    std::string answers;
    for (Button button : {Button::A, Button::B, Button::X, Button::Y, Button::START})
        answers += static_cast<char>('0' + static_cast<int>(ui::PressDialog(dialog, button)));
    return answers;
}

void TestDialogAnswers()
{
    ui::Dialog question;
    question.title = "SAVE CHANGES?";
    Check("a question answers A and B only", AnswersOf(question) == "12000", AnswersOf(question));
    Check("a question without an alternative has two hints", ui::GetDialogHints(question).size() == 2);

    question.alternative = "DON'T SAVE";
    Check("an alternative answers on X", AnswersOf(question) == "12300", AnswersOf(question));
    std::vector<ui::Hint> hints = ui::GetDialogHints(question);
    Check("its hint stands between confirm and cancel",
          hints.size() == 3 && hints[0].label == "YES" && hints[1].label == "DON'T SAVE" && hints[1].glyph.label == "X" && hints[2].label == "NO",
          hints.size() == 3 ? hints[1].label : "");
    question.alternativeButton = Button::Y;
    Check("an alternative on Y answers on Y and no longer on X", AnswersOf(question) == "12030", AnswersOf(question));
    Check("its hint shows Y", ui::GetDialogHints(question)[1].glyph.label == "Y");
    question.alternativeButton = Button::START;
    Check("a button other than X or Y gives the alternative X", AnswersOf(question) == "12300", AnswersOf(question));

    question.alternativeButton = Button::X;
    question.canConfirm = false;
    Check("without confirm the alternative and cancel remain", AnswersOf(question) == "02300" && ui::GetDialogHints(question).size() == 2,
          AnswersOf(question));
    question.canConfirm = true;
    question.kind = ui::DialogKind::WARNING;
    Check("a warning takes an alternative too", AnswersOf(question) == "12300", AnswersOf(question));
    question.kind = ui::DialogKind::NOTICE;
    Check("a notice has no alternative", AnswersOf(question) == "12000" && ui::GetDialogHints(question).size() == 1, AnswersOf(question));
    question.kind = ui::DialogKind::WAIT;
    question.cancellable = true;
    Check("a wait has no alternative", AnswersOf(question) == "02000" && ui::GetDialogHints(question).size() == 1, AnswersOf(question));

    // The alternative's label is a word of the title's, translated as the others are; the countdown stands beside
    // the answer the time runs to.
    ui::SetTranslator([](std::string_view english) {
        return std::string(english == "DON'T SAVE" ? "NE PAS ENREGISTRER" : english);
    });
    question.kind = ui::DialogKind::QUESTION;
    question.timeoutAnswer = ui::DialogAnswer::ALTERNATIVE;
    question.showCountdown = true;
    question.secondsLeft = 2.5f;
    hints = ui::GetDialogHints(question);
    Check("the alternative's label is translated and counts down", hints.size() == 3 && hints[1].label == "NE PAS ENREGISTRER 3",
          hints.size() == 3 ? hints[1].label : "");
    ui::SetTranslator({});
}

// --- The title's own surfaces

struct SurfaceCalls {
    int counts[8][4] = {};
    ui::Rect last{};
    bool draws = true;
};

bool CountSurface(const ui::Rect *rect, float, ui::Surface surface, ui::SurfaceState state, void *context)
{
    auto *calls = static_cast<SurfaceCalls *>(context);
    calls->counts[static_cast<int>(surface)][static_cast<int>(state)]++;
    calls->last = *rect;
    return calls->draws;
}

void TestSurfaces()
{
    ui::Theme saved = ui::GetTheme();
    ui::Theme theme = saved;
    SurfaceCalls calls;
    theme.drawSurface = CountSurface;
    theme.drawSurfaceContext = &calls;
    ui::SetTheme(theme);
    auto count = [&](ui::Surface surface, ui::SurfaceState state) {
        return calls.counts[static_cast<int>(surface)][static_cast<int>(state)];
    };
    ui::BeginFrame();
    ui::DrawBoxButton(ui::Rect{10, 20, 200, 40}, "START", false);
    Check("an unlit button asks for a normal button surface", count(ui::Surface::BUTTON, ui::SurfaceState::NORMAL) == 1);
    ui::DrawBoxButton(ui::Rect{10, 20, 200, 40}, "START", true);
    Check("a lit button asks for a lit one with its rectangle",
          count(ui::Surface::BUTTON, ui::SurfaceState::LIT) == 1 && SameRect(calls.last, ui::Rect{10, 20, 200, 40}));
    ui::DrawSelectionBar(ui::Rect{0, 100, 300, 18});
    Check("a selection bar asks with its row",
          count(ui::Surface::SELECTION_BAR, ui::SurfaceState::LIT) == 1 && SameRect(calls.last, ui::Rect{0, 100, 300, 18}));
    static_cast<void>(ui::DrawPanel(ui::Rect{5, 5, 100, 80}));
    Check("a panel asks with its rectangle", count(ui::Surface::PANEL, ui::SurfaceState::NORMAL) == 1 && SameRect(calls.last, ui::Rect{5, 5, 100, 80}));
    calls.draws = false;
    ui::DrawBoxButton(ui::Rect{10, 20, 200, 40}, "START", true);
    Check("a drawer that leaves a surface to the widget is still asked", count(ui::Surface::BUTTON, ui::SurfaceState::LIT) == 2);
    ui::EndFrame();

    // A font and colours for buttons: the label is measured in the button's font, and the theme's font is back after.
    theme.drawSurface = nullptr;
    theme.ownButtonFont = true;
    theme.buttonFont = ui::Font::MODERN_DOS_8X16;
    theme.font = ui::Font::MODERN_DOS_8X8;
    ui::SetTheme(theme);
    ui::BeginFrame();
    ui::DrawBoxButton(ui::Rect{10, 20, 200, 40}, "START", true);
    ui::EndFrame();
    Check("the theme's font is back after a button in its own font", ui::GetTheme().font == ui::Font::MODERN_DOS_8X8);
    ui::SetTheme(saved);
}

// --- Choices

// A row of choices at x, y with options, none highlighted: the x after it, and the rectangle around its pills as the
// fake canvas saw them (on its pixels: within a unit of the layout).
struct ChoicesReading {
    float after;
    ui::Rect pills;
};

ChoicesReading ReadChoices(float x, float y, const ui::ChoicesOptions &options)
{
    fake_platform::ResetDrawnBounds();
    float after = ui::DrawChoices(x, y, {"LOW", "MEDIUM"}, 0, -1, options);
    return ChoicesReading{after, fake_platform::GetDrawnBounds()};
}

// DrawChoices' options set a pill's height, the labels' font and the gap, each keeping today's size at 0, and
// GetChoicesHeight is the row a layout reserves: a pill and the ring's room above and below it.
void TestChoices()
{
    const ui::Font wide = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT);
    // LOW is 24 units and MEDIUM 48 in the theme's font: pills of 44 and 68 with 12 between and after them.
    CheckNumber("choices without options end where they did", ui::DrawChoices(100, 50, {"LOW", "MEDIUM"}, 0, -1), 100 + 44 + 12 + 68 + 12);
    std::vector<std::string> labels{"LOW", "MEDIUM"};
    CheckNumber("choices from a vector end there too", ui::DrawChoices(100, 50, labels, 0, 1), 236);
    ChoicesReading plain = ReadChoices(100, 50, {});
    CheckNumber("default options change nothing", plain.after, 236);
    Check("default pills start 3 below y and are the text height + 10 tall",
          std::fabs(plain.pills.y - 53) <= 1 && std::fabs(plain.pills.h - 18) <= 1 && std::fabs(plain.pills.x - 100) <= 1
              && std::fabs(plain.pills.w - 124) <= 1,
          "(" + std::to_string(plain.pills.y) + ", " + std::to_string(plain.pills.h) + ")");
    CheckNumber("the default row is a pill and the ring's room", ui::GetChoicesHeight(), 8 + 10 + 6);
    ChoicesReading tall = ReadChoices(100, 50, {.height = 30});
    Check("a height makes the pills that tall, still 3 below y", std::fabs(tall.pills.y - 53) <= 1 && std::fabs(tall.pills.h - 30) <= 1,
          "(" + std::to_string(tall.pills.y) + ", " + std::to_string(tall.pills.h) + ")");
    CheckNumber("a height changes no width", tall.after, 236);
    CheckNumber("the row's height follows the pills'", ui::GetChoicesHeight({.height = 30}), 36);
    ChoicesReading apart = ReadChoices(100, 50, {.gap = 20});
    CheckNumber("a gap spaces the pills", apart.after, 100 + 44 + 20 + 68 + 20);
    CheckNumber("a gap changes no height", ui::GetChoicesHeight({.gap = 20}), 24);
    // The fake canvas measures a loaded font 16 units a character and 16 tall.
    ChoicesReading inFont = ReadChoices(100, 50, {.font = wide});
    CheckNumber("a font sizes the labels", inFont.after, 100 + (48 + 20) + 12 + (96 + 20) + 12);
    Check("and the pills' height", std::fabs(inFont.pills.h - 26) <= 1, "(" + std::to_string(inFont.pills.h) + ")");
    CheckNumber("the row's height follows the font", ui::GetChoicesHeight({.font = wide}), 16 + 10 + 6);
    CheckNumber("a height overrides the font's", ui::GetChoicesHeight({.height = 20, .font = wide}), 26);
    CheckNumber("the theme's font is back after choices in a font", ui::MeasureText("AB"), 16);
}

// DrawToast's options set the plate's size, the text's place, font and scale and the fades, each keeping the plain
// toast at its default, and GetToastHeight is the plate's height.
void TestToastOptions()
{
    const ui::Font wide = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT);
    ui::Toast toast;
    ui::ShowToast(toast, "SAVED", 3);
    // SAVED is 40 units wide and 8 tall in the theme's font: a plate of 72 by 24 without the glow, centred on 200.
    fake_platform::ResetDrawnBounds();
    ui::DrawToast(toast, 200, 50, {.hideGlow = true});
    xodk::graphics::canvas::Rect plain = fake_platform::GetDrawnBounds();
    Check("a plain toast's plate is its text and 16 each side, the text's height + 16 tall",
          std::fabs(plain.x - 164) <= 1 && std::fabs(plain.w - 72) <= 1 && std::fabs(plain.y - 50) <= 1 && std::fabs(plain.h - 24) <= 1,
          "(" + std::to_string(plain.x) + ", " + std::to_string(plain.y) + ", " + std::to_string(plain.w) + ", " + std::to_string(plain.h) + ")");
    Check("its text starts 16 in and 8 down", !fake_platform::GetDrawnTexts().empty() && std::fabs(fake_platform::GetDrawnTexts().back().x - 180) <= 0.5f
                                                    && std::fabs(fake_platform::GetDrawnTexts().back().y - 58) <= 0.5f);
    uint32_t fadedChecksum = fake_platform::GetDrawnChecksum();
    CheckNumber("the default height is the text's + 16", ui::GetToastHeight(), 24);
    fake_platform::ResetDrawnBounds();
    ui::DrawToast(toast, 200, 50, {.height = 20, .sidePadding = 30, .hideGlow = true});
    xodk::graphics::canvas::Rect sized = fake_platform::GetDrawnBounds();
    Check("a height and a side padding size the plate", std::fabs(sized.x - 150) <= 1 && std::fabs(sized.w - 100) <= 1 && std::fabs(sized.h - 20) <= 1,
          "(" + std::to_string(sized.x) + ", " + std::to_string(sized.w) + ", " + std::to_string(sized.h) + ")");
    Check("and the text stays centred in the height", std::fabs(fake_platform::GetDrawnTexts().back().x - 180) <= 0.5f
                                                           && std::fabs(fake_platform::GetDrawnTexts().back().y - 56) <= 0.5f);
    CheckNumber("the height follows the option", ui::GetToastHeight({.height = 20}), 20);
    CheckNumber("the height follows the scale", ui::GetToastHeight({.textScale = 2}), 32);
    // The fake canvas measures a loaded font 16 units a character and 16 tall.
    CheckNumber("the height follows the font", ui::GetToastHeight({.font = wide}), 32);
    fake_platform::ResetDrawnBounds();
    ui::DrawToast(toast, 200, 50, {.font = wide, .hideGlow = true});
    float wideWidth = fake_platform::GetDrawnBounds().w;
    Check("a font sizes the plate", std::fabs(wideWidth - (5 * 16 + 32)) <= 1, "(" + std::to_string(wideWidth) + ")");
    CheckNumber("the theme's font is back after a toast in a font", ui::MeasureText("AB"), 16);
    // At its first frame a toast is transparent; with no fade in it is whole at once, which the colours show.
    fake_platform::ResetDrawnBounds();
    ui::DrawToast(toast, 200, 50, {.fadeInSeconds = 0, .hideGlow = true});
    Check("a fade in of 0 shows the toast at once", fake_platform::GetDrawnChecksum() != fadedChecksum);
    fake_platform::ResetDrawnBounds();
    ui::DrawToast(toast, 200, 50, {.fillTop = ui::MakeColour(0xFFC080), .fadeInSeconds = 0, .hideGlow = true});
    uint32_t filled = fake_platform::GetDrawnChecksum();
    fake_platform::ResetDrawnBounds();
    ui::DrawToast(toast, 200, 50, {.fadeInSeconds = 0, .hideGlow = true});
    Check("a fill colours the plate", fake_platform::GetDrawnChecksum() != filled);
}

// A drawer written before choices had a surface: it draws buttons and leaves every other surface to the widgets.
bool DrawButtonsOnly(const ui::Rect *, float, ui::Surface surface, ui::SurfaceState, void *)
{
    return surface == ui::Surface::BUTTON;
}

// The checksum of a row of three choices drawn in a frame of its own, the first chosen.
uint32_t ReadChoicesChecksum(int highlighted, const ui::ChoicesOptions &options = {})
{
    ui::BeginFrame();
    fake_platform::ResetDrawnBounds();
    ui::DrawChoices(100, 50, {"LOW", "MEDIUM", "HIGH"}, 0, highlighted, options);
    uint32_t checksum = fake_platform::GetDrawnChecksum();
    ui::EndFrame();
    return checksum;
}

// A theme's drawSurface gets each pill of DrawChoices once, with the focus as a state, and the widget then draws no
// pill, edge or ring; a drawer that leaves pills alone gets the theme's; hideBorder and stillRing change the theme's.
void TestChoiceSurfaces()
{
    ui::Theme saved = ui::GetTheme();
    uint32_t plain = ReadChoicesChecksum(-1);
    ui::Theme theme = saved;
    SurfaceCalls calls;
    theme.drawSurface = CountSurface;
    theme.drawSurfaceContext = &calls;
    ui::SetTheme(theme);
    auto count = [&](ui::SurfaceState state) {
        return calls.counts[static_cast<int>(ui::Surface::CHOICE)][static_cast<int>(state)];
    };
    fake_platform::ResetDrawnBounds();
    ui::DrawChoices(100, 50, {"LOW", "MEDIUM", "HIGH"}, 0, 1);
    Check("each pill asks once: the chosen lit, the highlighted focused, the other normal",
          count(ui::SurfaceState::LIT) == 1 && count(ui::SurfaceState::FOCUSED_NORMAL) == 1 && count(ui::SurfaceState::NORMAL) == 1
              && count(ui::SurfaceState::FOCUSED_LIT) == 0);
    // HIGH is the third pill: after pills of 44 and 68 units and two gaps of 12, 3 below y, 18 tall.
    Check("a pill asks with its rectangle", SameRect(calls.last, ui::Rect{100 + 44 + 12 + 68 + 12, 53, 52, 18}),
          "(" + std::to_string(calls.last.x) + ", " + std::to_string(calls.last.w) + ")");
    Check("a drawer that draws the pills leaves the widget no pill, edge or ring", fake_platform::GetDrawnBounds().w == 0);
    ui::DrawChoices(100, 50, {"LOW", "MEDIUM", "HIGH"}, 1, 1);
    Check("the chosen pill with the focus asks as focused and lit", count(ui::SurfaceState::FOCUSED_LIT) == 1);
    calls.draws = false;
    fake_platform::ResetDrawnBounds();
    ui::DrawChoices(100, 50, {"LOW", "MEDIUM", "HIGH"}, 0, 1);
    ui::Rect drawn = fake_platform::GetDrawnBounds();
    Check("a drawer that leaves the pills gets the theme's, the ring's glow around the highlighted one", drawn.w > 185 && drawn.y < 45,
          "(" + std::to_string(drawn.y) + ", " + std::to_string(drawn.w) + ")");
    theme.drawSurface = DrawButtonsOnly;
    ui::SetTheme(theme);
    Check("a drawer that knows no choices changes nothing", ReadChoicesChecksum(-1) == plain);
    ui::SetTheme(saved);

    Check("hiding the border draws other shapes", ReadChoicesChecksum(-1, {.hideBorder = true}) != plain);
    uint32_t pulsing = ReadChoicesChecksum(1);
    uint32_t still = ReadChoicesChecksum(1, {.stillRing = true});
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    Check("the highlighted pill's ring pulses by default", ReadChoicesChecksum(1) != pulsing);
    Check("a still ring draws the same a quarter of a second later", ReadChoicesChecksum(1, {.stillRing = true}) == still);
    Check("options without a highlighted pill and without a border to hide change nothing", ReadChoicesChecksum(-1, {.stillRing = true}) == plain);
}

// --- Box buttons' labels

// The scale the last text with these words was drawn at since the fake canvas was reset; 0 when it was not drawn.
float FindTextScale(std::string_view words)
{
    float scale = 0;
    for (const fake_platform::DrawnText &drawn : fake_platform::GetDrawnTexts()) {
        if (drawn.text == words)
            scale = drawn.scale;
    }
    return scale;
}

// The scale a box button draws its label at.
float ReadButtonScale(const ui::Rect &button, std::string_view label, const ui::BoxButtonOptions &options = {})
{
    fake_platform::ResetDrawnBounds();
    ui::DrawBoxButton(button, label, true, options);
    return FindTextScale(label);
}

// The first rectangle a drawer was asked to draw a button in.
bool RecordButton(const ui::Rect *rect, float, ui::Surface surface, ui::SurfaceState, void *context)
{
    auto *buttons = static_cast<std::vector<ui::Rect> *>(context);
    if (surface == ui::Surface::BUTTON)
        buttons->push_back(*rect);
    return false;
}

// A box button's label is no taller than the button less 3 units above and below, whatever fits its width; the
// theme's buttonTextScale is the size where the options give none; a form's button is as wide as its label needs.
void TestButtonLabels()
{
    // Text is 8 units tall and 8 a character at scale 1 on the fake canvas.
    CheckNumber("a label that fits the width at 2 is drawn at 2 in a tall button", ReadButtonScale(ui::Rect{0, 0, 200, 40}, "RESET"), 2);
    CheckNumber("and at 1 in a button too low for it", ReadButtonScale(ui::Rect{0, 0, 200, 20}, "RESET"), 1);
    CheckNumber("a button 22 tall takes text 16 tall", ReadButtonScale(ui::Rect{0, 0, 200, 22}, "RESET"), 2);
    CheckNumber("a scale asked for is lowered for the height too", ReadButtonScale(ui::Rect{0, 0, 300, 22}, "RESET", {.textScale = 3}), 2);
    CheckNumber("and for the width, as before", ReadButtonScale(ui::Rect{0, 0, 60, 40}, "RESET"), 1);
    CheckNumber("fit scale in a box: the height decides", ui::FitScaleInBox("RESET", 200, 20, 3, 1), 2);
    CheckNumber("fit scale in a box: the width decides", ui::FitScaleInBox("RESET", 50, 40, 3, 1), 1);
    CheckNumber("fit scale in a box too low for any scale takes the smallest", ui::FitScaleInBox("RESET", 200, 4, 3, 1), 1);
    CheckNumber("fit scale in a box too narrow is none", ui::FitScaleInBox("RESET", 30, 40, 3, 1), 0);

    ui::Theme saved = ui::GetTheme();
    ui::Theme theme = saved;
    Check("the plain theme leaves the label's scale automatic", saved.buttonTextScale == 0);
    theme.buttonTextScale = 1;
    ui::SetTheme(theme);
    CheckNumber("the theme's scale is the label's where the options give none", ReadButtonScale(ui::Rect{0, 0, 200, 40}, "RESET"), 1);
    CheckNumber("the options' scale comes before the theme's", ReadButtonScale(ui::Rect{0, 0, 200, 40}, "RESET", {.textScale = 2}), 2);
    theme.buttonTextScale = 3;
    ui::SetTheme(theme);
    CheckNumber("a larger theme scale is taken where the button has the room", ReadButtonScale(ui::Rect{0, 0, 200, 40}, "RESET"), 3);
    CheckNumber("and lowered where it has not", ReadButtonScale(ui::Rect{0, 0, 200, 22}, "RESET"), 2);
    CheckNumber("a button's width for its label at the theme's scale", ui::MeasureBoxButton("RESET", 40), 5 * 8 * 3 + 16);
    ui::SetTheme(saved);
    CheckNumber("a button's width: the label at 2 and the room beside it", ui::MeasureBoxButton("RESET", 22), 5 * 8 * 2 + 16);
    CheckNumber("a low button's width: the label at 1", ui::MeasureBoxButton("RESET", 20), 5 * 8 + 16);
    CheckNumber("a button's width with a chevron", ui::MeasureBoxButton("RESET", 22, {.chevron = true}), 5 * 8 * 2 + 16 + 36);

    // A form 300 wide: the control's column is the right 200. Rows 30 tall make buttons 22 tall.
    std::vector<ui::Rect> buttons;
    theme = saved;
    theme.drawSurface = RecordButton;
    theme.drawSurfaceContext = &buttons;
    ui::SetTheme(theme);
    const std::vector<ui::Field> fields{ui::Field{.kind = ui::FieldKind::BUTTON, .label = "RESET"},
                                        ui::Field{.kind = ui::FieldKind::BUTTON, .label = "RESTORE EVERY DEFAULT SETTING"}};
    ui::FormState form;
    ui::BeginFrame();
    fake_platform::ResetDrawnBounds();
    ui::DrawForm(ui::Rect{0, 0, 300, 100}, fields, form, 30);
    ui::EndFrame();
    Check("a form's button is as wide as its label needs, at the control column's left",
          buttons.size() == 2 && SameRect(buttons[0], ui::Rect{100, 4, 96, 22}), buttons.empty() ? "" : std::to_string(buttons[0].w));
    Check("a long label's button is the control's column wide", buttons.size() == 2 && SameRect(buttons[1], ui::Rect{100, 34, 200, 22}));
    CheckNumber("and its label is shortened at scale 1", FindTextScale("RESTORE EVERY DEFAULT.."), 1);
    ui::SetTheme(saved);
}

// --- The selector and a form's highlights

// The checksum of the shapes of a form with a switch, a choice and a slider, the row given selected, in a frame of its
// own.
uint32_t ReadFormChecksum(int selected, const ui::FormOptions &options = {})
{
    static bool on = true;
    static int choice = 1;
    static int level = 5;
    static const std::vector<ui::Field> fields{
        ui::Field{.kind = ui::FieldKind::SWITCH, .label = "WIDE", .on = &on},
        ui::Field{.kind = ui::FieldKind::CHOICE, .label = "MODE", .value = &choice, .choices = {"480P", "720P", "1080I"}},
        ui::Field{.kind = ui::FieldKind::SLIDER, .label = "MUSIC", .value = &level},
    };
    ui::FormState form;
    form.selected = selected;
    ui::BeginFrame();
    fake_platform::ResetDrawnBounds();
    ui::DrawForm(ui::Rect{0, 0, 300, 120}, fields, form, 30, true, options);
    uint32_t checksum = fake_platform::GetDrawnChecksum();
    ui::EndFrame();
    return checksum;
}

// A selector's plate goes through the theme's drawSurface, lit on a form's selected row; the theme's selector colours
// and the options' height change the theme's own plate; and a form's selected switch or slider has no ring of its own
// unless the form's options ask for it.
void TestSelector()
{
    ui::Theme saved = ui::GetTheme();
    ui::BeginFrame();
    fake_platform::ResetDrawnBounds();
    CheckNumber("a selector with default options is as wide as before", ui::DrawSelector(10, 20, "720P", true, true, ui::SelectorOptions{}),
                ui::MeasureSelector("720P"));
    uint32_t withOptions = fake_platform::GetDrawnChecksum();
    ui::Rect plain = fake_platform::GetDrawnBounds();
    fake_platform::ResetDrawnBounds();
    ui::DrawSelector(10, 20, "720P", true, true);
    Check("and draws the same shapes", fake_platform::GetDrawnChecksum() == withOptions);
    CheckNumber("a selector's height by default", ui::GetSelectorHeight(ui::SelectorOptions{}), ui::GetSelectorHeight());
    CheckNumber("a selector's height from its options", ui::GetSelectorHeight({.height = 22}), 22);
    fake_platform::ResetDrawnBounds();
    ui::DrawSelector(10, 20, "720P", true, true, {.height = 22});
    Check("a taller selector's plate is that tall", std::fabs(fake_platform::GetDrawnBounds().h - 22) <= 1 && std::fabs(plain.h - 14) <= 1,
          "(" + std::to_string(fake_platform::GetDrawnBounds().h) + ", " + std::to_string(plain.h) + ")");

    ui::Theme theme = saved;
    theme.selectorFill = ui::MakeColour(0x202830);
    ui::SetTheme(theme);
    fake_platform::ResetDrawnBounds();
    ui::DrawSelector(10, 20, "720P", true, true);
    uint32_t filled = fake_platform::GetDrawnChecksum();
    Check("the theme's selector fill draws another plate", filled != withOptions);
    theme.selectorArrows = ui::MakeColour(0xFFFFFF);
    ui::SetTheme(theme);
    fake_platform::ResetDrawnBounds();
    ui::DrawSelector(10, 20, "720P", true, true);
    Check("the theme's arrow colour draws other arrows", fake_platform::GetDrawnChecksum() != filled);
    uint32_t themed = fake_platform::GetDrawnChecksum();
    fake_platform::ResetDrawnBounds();
    ui::DrawSelector(10, 20, "720P", true, true, {.colour = saved.warning});
    uint32_t amber = fake_platform::GetDrawnChecksum();
    ui::SetTheme(saved);
    fake_platform::ResetDrawnBounds();
    ui::DrawSelector(10, 20, "720P", true, true, saved.warning);
    Check("a colour given comes before the theme's selector colours", amber == fake_platform::GetDrawnChecksum() && amber != themed);

    SurfaceCalls calls;
    theme = saved;
    theme.drawSurface = CountSurface;
    theme.drawSurfaceContext = &calls;
    ui::SetTheme(theme);
    auto count = [&](ui::SurfaceState state) {
        return calls.counts[static_cast<int>(ui::Surface::SELECTOR)][static_cast<int>(state)];
    };
    ui::DrawSelector(10, 20, "720P", true, true);
    // The plate: after the left arrow's 12 units, the text and 6 units each side wide, the text's height + 6 tall.
    Check("a selector asks for its plate", count(ui::SurfaceState::NORMAL) == 1 && SameRect(calls.last, ui::Rect{22, 20, 44, 14}),
          "(" + std::to_string(calls.last.x) + ", " + std::to_string(calls.last.w) + ")");
    ui::DrawSelector(10, 20, "720P", true, true, {.highlighted = true});
    Check("a highlighted selector asks for a lit one", count(ui::SurfaceState::LIT) == 1);
    ui::EndFrame();
    static_cast<void>(ReadFormChecksum(0));
    Check("a form's selector on a row not selected asks for a normal plate", count(ui::SurfaceState::NORMAL) == 2 && count(ui::SurfaceState::LIT) == 1);
    static_cast<void>(ReadFormChecksum(1));
    Check("and for a lit one on the selected row", count(ui::SurfaceState::LIT) == 2);
    theme.drawSurface = DrawButtonsOnly;
    ui::SetTheme(theme);
    ui::BeginFrame();
    fake_platform::ResetDrawnBounds();
    ui::DrawSelector(10, 20, "720P", true, true);
    Check("a drawer that knows no selector changes nothing", fake_platform::GetDrawnChecksum() == withOptions);
    ui::EndFrame();

    // With a still selection bar, what moves in a form's selected row is its control's ring.
    theme = saved;
    theme.stillSelection = true;
    ui::SetTheme(theme);
    for (int row : {0, 2}) {
        const char *control = row == 0 ? "switch" : "slider";
        uint32_t quiet = ReadFormChecksum(row);
        uint32_t ringed = ReadFormChecksum(row, {.controlRings = true});
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        Check(std::string("a form's selected ") + control + " has no pulsing ring of its own", ReadFormChecksum(row) == quiet && ringed != quiet);
        Check(std::string("and has one with the form's controlRings: ") + control, ReadFormChecksum(row, {.controlRings = true}) != ringed);
    }
    Check("a form's selector height changes its plate", ReadFormChecksum(0, {.selectorHeight = 24}) != ReadFormChecksum(0));
    ui::SetTheme(saved);
}

// --- A form's columns

// Where a form 300 wide with one switch drew its label and its switch: the label's x, and the switch's left.
struct FormColumns {
    float label;
    float control;
};

FormColumns ReadFormColumns(const ui::FormOptions &options = {})
{
    static bool on = false;
    static const std::vector<ui::Field> fields{ui::Field{.kind = ui::FieldKind::SWITCH, .label = "WIDE", .on = &on}};
    ui::FormState form;
    ui::BeginFrame();
    fake_platform::ResetDrawnBounds();
    // No selection: the only shapes are the switch's.
    ui::DrawForm(ui::Rect{0, 0, 300, 60}, fields, form, 30, false, options);
    FormColumns columns{-1, fake_platform::GetDrawnBounds().x};
    for (const fake_platform::DrawnText &drawn : fake_platform::GetDrawnTexts()) {
        if (drawn.text == "WIDE")
            columns.label = drawn.x;
    }
    ui::EndFrame();
    return columns;
}

// A form's labels start 28 units in, or 12 where the theme hides the selection bar's chevron, or where the options
// say; its controls start a third of the way across, or at the options' share.
void TestFormColumns()
{
    ui::Theme saved = ui::GetTheme();
    FormColumns plain = ReadFormColumns();
    CheckNumber("a form's labels start 28 units in", plain.label, 28);
    Check("and its controls a third of the way across", std::fabs(plain.control - 100) <= 1, std::to_string(plain.control));
    CheckNumber("a label indent of the options'", ReadFormColumns({.labelIndent = 6}).label, 6);
    CheckNumber("a label indent of none", ReadFormColumns({.labelIndent = 0}).label, 0);
    Check("a label share of a half starts the controls halfway", std::fabs(ReadFormColumns({.labelShare = 0.5f}).control - 150) <= 1);
    Check("a label share changes no indent", ReadFormColumns({.labelShare = 0.5f}).label == 28);
    Check("a label share past nine tenths is nine tenths", std::fabs(ReadFormColumns({.labelShare = 2}).control - 270) <= 1);
    ui::Theme theme = saved;
    theme.hideSelectionChevron = true;
    ui::SetTheme(theme);
    CheckNumber("without the selection bar's chevron the labels start 12 units in", ReadFormColumns().label, 12);
    CheckNumber("unless the options say where", ReadFormColumns({.labelIndent = 20}).label, 20);
    ui::SetTheme(saved);
}

// --- Detached tabs

// The tabs a drawer was asked for in a frame: their rectangles and states, the panel, and the clip at each tab.
struct TabCalls {
    std::vector<ui::Rect> tabs;
    std::vector<ui::SurfaceState> states;
    std::vector<xodk::graphics::canvas::ClipRect> clips;
    ui::Rect panel{};
    int panels = 0;
};

bool RecordTabs(const ui::Rect *rect, float, ui::Surface surface, ui::SurfaceState state, void *context)
{
    auto *calls = static_cast<TabCalls *>(context);
    if (surface == ui::Surface::PANEL) {
        calls->panel = *rect;
        calls->panels++;
    }
    if (surface != ui::Surface::TAB)
        return true;
    calls->tabs.push_back(*rect);
    calls->states.push_back(state);
    xodk::graphics::canvas::ClipRect clip{};
    static_cast<void>(xodk::graphics::canvas::GetClip(&clip));
    calls->clips.push_back(clip);
    return true;
}

// A detached row of tabs: the panel starts a gap under a row of the height given and is closed, every tab is a whole
// rectangle of that height, and the clip at a tab reaches down to the panel. Without options the row is as it was.
void TestDetachedTabs()
{
    const ui::Rect area{20, 40, 600, 300};
    const ui::TabsOptions pills{.detached = true, .gap = 8, .height = 26};
    Check("the panel under joined tabs starts a row down", SameRect(ui::GetTabsPanelArea(area), ui::Rect{20, 62, 600, 278}));
    Check("the panel under detached tabs starts a row and a gap down", SameRect(ui::GetTabsPanelArea(area, pills), ui::Rect{20, 74, 600, 266}));
    Check("a height alone makes a taller joined row", SameRect(ui::GetTabsPanelArea(area, {.height = 30}), ui::Rect{20, 70, 600, 270}));
    Check("a gap without detached is none", SameRect(ui::GetTabsPanelArea(area, {.gap = 8}), ui::Rect{20, 62, 600, 278}));

    ui::Theme saved = ui::GetTheme();
    ui::Theme theme = saved;
    TabCalls calls;
    theme.drawSurface = RecordTabs;
    theme.drawSurfaceContext = &calls;
    ui::SetTheme(theme);
    ui::TabsState joinedState;
    ui::BeginFrame();
    ui::Panel joined = ui::DrawTabs(area, {"ONE", "TWO", "THREE"}, 1, joinedState);
    ui::EndFrame();
    bool joinedTabs = calls.tabs.size() == 3 && calls.states[2] == ui::SurfaceState::LIT && SameRect(joined.rect, ui::Rect{20, 62, 600, 278});
    for (size_t index = 0; joinedTabs && index < 3; index++) {
        const xodk::graphics::canvas::ClipRect &clip = calls.clips[index];
        joinedTabs = clip.y + clip.h == 62 && calls.tabs[index].y + calls.tabs[index].h == 62;
    }
    Check("joined tabs end at the row's foot, where their clip ends", joinedTabs);

    calls = TabCalls{};
    ui::TabsState state;
    ui::BeginFrame();
    ui::Panel panel = ui::DrawTabs(area, {"ONE", "TWO", "THREE"}, 1, state, pills);
    ui::EndFrame();
    Check("a detached row's panel is the area under the gap", SameRect(panel.rect, ui::Rect{20, 74, 600, 266}) && SameRect(calls.panel, panel.rect)
                                                                  && calls.panels == 1);
    bool whole = calls.tabs.size() == 3;
    int lit = 0;
    for (size_t index = 0; whole && index < 3; index++) {
        const xodk::graphics::canvas::ClipRect &clip = calls.clips[index];
        whole = calls.tabs[index].y == 40 && calls.tabs[index].h == 26 && clip.y <= 40 && clip.y + clip.h == 74;
        lit += calls.states[index] == ui::SurfaceState::LIT ? 1 : 0;
    }
    Check("every detached tab is a whole rectangle of the row's height, its clip open down to the panel", whole);
    Check("one of them is lit, drawn last", lit == 1 && calls.states.size() == 3 && calls.states[2] == ui::SurfaceState::LIT);
    Check("the tabs fill the row between the panel's corners",
          whole && std::fabs(calls.tabs[0].x - (20 + theme.panelRadius)) < 0.01f
              && std::fabs(calls.tabs[1].x + calls.tabs[1].w - (620 - theme.panelRadius)) < 0.01f);

    // More tabs than fit: the row scrolls to the selected one, as joined.
    std::vector<std::string> many;
    for (int index = 0; index < 30; index++)
        many.push_back("A LONG TAB " + std::to_string(index));
    calls = TabCalls{};
    ui::BeginFrame();
    static_cast<void>(ui::DrawTabs(area, many, 20, state, pills));
    ui::EndFrame();
    Check("a detached row scrolls to the selected tab", state.scroll > 0 && state.scroll <= 20 && calls.tabs.size() < 30 && !calls.tabs.empty());
    Check("and the new tab's contents slide in", ui::GetTabSlide(state) != 0);

    // The theme's own look: the detached row and panel draw other shapes than the joined ones, inside the area.
    ui::SetTheme(saved);
    ui::TabsState plainState;
    ui::BeginFrame();
    fake_platform::ResetDrawnBounds();
    static_cast<void>(ui::DrawTabs(area, {"ONE", "TWO", "THREE"}, 1, plainState));
    uint32_t joinedShapes = fake_platform::GetDrawnChecksum();
    fake_platform::ResetDrawnBounds();
    static_cast<void>(ui::DrawTabs(area, {"ONE", "TWO", "THREE"}, 1, plainState, pills));
    ui::Rect drawn = fake_platform::GetDrawnBounds();
    ui::EndFrame();
    Check("the theme's detached tabs draw other shapes, inside the area", fake_platform::GetDrawnChecksum() != joinedShapes
                                                                              && std::fabs(drawn.y - 40) <= 1 && std::fabs(drawn.y + drawn.h - 340) <= 1,
          "(" + std::to_string(drawn.y) + ", " + std::to_string(drawn.h) + ")");
}

// --- The still selection

// A selection bar drawn in a frame of its own: the rectangle around it and its chevron, and the checksum of its shapes.
struct BarReading {
    ui::Rect bounds;
    uint32_t checksum;
};

BarReading ReadSelectionBar(const ui::Rect &row)
{
    ui::BeginFrame();
    fake_platform::ResetDrawnBounds();
    ui::DrawSelectionBar(row);
    BarReading reading{fake_platform::GetDrawnBounds(), fake_platform::GetDrawnChecksum()};
    ui::EndFrame();
    return reading;
}

// The selection bar pulses and its chevron bobs with the frame's time; with the theme's stillSelection two frames a
// quarter of a second apart draw the same shapes in the same colours, the chevron at the middle of its bob.
void TestStillSelection()
{
    const ui::Rect row{40, 100, 300, 18};
    ui::Theme saved = ui::GetTheme();
    Check("the plain theme's selection moves", !saved.stillSelection);
    BarReading moving = ReadSelectionBar(row);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    BarReading moved = ReadSelectionBar(row);
    Check("the selection bar moves between frames by default", moving.checksum != moved.checksum);
    ui::Theme theme = saved;
    theme.stillSelection = true;
    ui::SetTheme(theme);
    BarReading still = ReadSelectionBar(row);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    BarReading later = ReadSelectionBar(row);
    Check("a still selection draws the same a quarter of a second later", still.checksum == later.checksum && SameRect(still.bounds, later.bounds));
    Check("its chevron is at the middle of its bob, 9 units left of the row", SameRect(still.bounds, ui::Rect{row.x - 9, row.y, row.w + 9, row.h}),
          "(" + std::to_string(still.bounds.x) + ", " + std::to_string(still.bounds.w) + ")");
    // Without its chevron the bar is the row alone; the menu's chevron flag does not touch it.
    theme.hideSelectionChevron = true;
    ui::SetTheme(theme);
    BarReading bare = ReadSelectionBar(row);
    Check("a selection bar without its chevron draws the row alone", SameRect(bare.bounds, row) && bare.checksum != still.checksum,
          "(" + std::to_string(bare.bounds.x) + ", " + std::to_string(bare.bounds.w) + ")");
    theme.stillSelection = false;
    ui::SetTheme(theme);
    BarReading pulsing = ReadSelectionBar(row);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    BarReading pulsed = ReadSelectionBar(row);
    Check("without its chevron the bar still pulses unless it is still", SameRect(pulsing.bounds, row) && pulsing.checksum != pulsed.checksum);
    theme = saved;
    theme.stillSelection = true;
    theme.hideMenuChevron = true;
    ui::SetTheme(theme);
    Check("hiding the menu's chevron leaves the selection bar's", ReadSelectionBar(row).checksum == still.checksum);
    ui::SetTheme(saved);
    Check("the plain theme shows the chevron", !saved.hideSelectionChevron);
    Check("the selection moves again without the flag", ReadSelectionBar(row).checksum != still.checksum);
}


// --- Flat shading and text shadows

// A part a widget draws by itself, for the flat shading checks.
struct WidgetPart {
    const char *name;
    void (*draw)();
    bool shadedByDefault;  // the plain theme draws it with a gradient or a fading rule
};

// What the fake canvas saw of one part.
struct PartReading {
    fake_platform::DrawnCounts counts;
    uint32_t checksum;
};

PartReading ReadPart(const WidgetPart &part)
{
    fake_platform::ResetDrawnBounds();
    part.draw();
    return PartReading{fake_platform::GetDrawnCounts(), fake_platform::GetDrawnChecksum()};
}

const ui::Rect PART_AREA{20, 20, 400, 300};

const WidgetPart WIDGET_PARTS[] = {
    {"a panel", [] { static_cast<void>(ui::DrawPanel(PART_AREA)); }, true},
    {"a heading", [] { ui::DrawHeading(20, 20, 300, "STATUS"); }, true},
    {"a section heading", [] { ui::DrawSectionHeading(20, 20, 300, "STORAGE"); }, true},
    {"a divider", [] { ui::DrawDivider(20, 20, 300); }, true},
    {"a lamp that is on", [] { ui::DrawLamp(40, 40, ui::Lamp::ON); }, false},
    {"a lamp that waits", [] { ui::DrawLamp(40, 40, ui::Lamp::WAITING); }, false},
    {"a lamp that failed", [] { ui::DrawLamp(40, 40, ui::Lamp::FAILED); }, false},
    {"a lamp that is off", [] { ui::DrawLamp(40, 40, ui::Lamp::OFF); }, false},
    {"a radio button", [] { static_cast<void>(ui::DrawRadio(20, 20, "ON", true, true)); }, false},
    {"choices", [] { static_cast<void>(ui::DrawChoices(20, 20, {"LOW", "HIGH"}, 0, 1)); }, true},
    {"an unlit box button", [] { ui::DrawBoxButton(ui::Rect{20, 20, 200, 40}, "APPLY", false); }, true},
    {"a lit box button", [] { ui::DrawBoxButton(ui::Rect{20, 20, 200, 40}, "APPLY", true); }, true},
    {"a lit menu button", [] { ui::DrawBoxButton(ui::Rect{20, 20, 200, 40}, "START", true, ui::BoxButtonOptions{.shine = true}); }, true},
    {"a progress bar", [] { ui::DrawProgressBar(ui::Rect{20, 20, 200, 10}, 0.5f); }, true},
    {"a progress bar in the warning colour", [] { ui::DrawProgressBar(ui::Rect{20, 20, 200, 10}, 0.5f, true); }, true},
    {"a sweep bar", [] { ui::DrawSweepBar(ui::Rect{20, 20, 200, 10}); }, true},
    {"a badge", [] { static_cast<void>(ui::DrawBadge(20, 20, "NEW", ui::GetTheme().accent)); }, true},
    {"a check box", [] { static_cast<void>(ui::DrawCheckBox(20, 20, "MUTE", true, true)); }, true},
    {"a switch that is on", [] { static_cast<void>(ui::DrawSwitch(20, 20, true, true)); }, true},
    {"a switch that is off", [] { static_cast<void>(ui::DrawSwitch(20, 20, false)); }, true},
    {"a slider", [] { ui::DrawSlider(ui::Rect{20, 20, 200, 12}, 0.5f, true); }, true},
    {"a selector", [] { static_cast<void>(ui::DrawSelector(20, 20, "2 OF 8", true, true)); }, true},
    {"a warning sign", [] { ui::DrawWarningSign(20, 20, 22, ui::GetTheme().error); }, true},
    {"a pill glyph", [] { static_cast<void>(ui::DrawButtonGlyph(20, 20, ui::PillGlyph("START"))); }, true},
    {"a round glyph", [] { static_cast<void>(ui::DrawButtonGlyph(20, 20, ui::GamepadGlyph(Button::A))); }, false},
    {"a selection bar", [] { ui::DrawSelectionBar(ui::Rect{40, 100, 300, 18}); }, true},
    {"a scrollbar", [] { ui::DrawScrollbar(ui::Rect{400, 20, 4, 200}, 600, 200, 100); }, true},
    {"a folder icon", [] { ui::DrawFolderIcon(20, 20, ui::GetTheme().accentLight); }, true},
    {"a file icon", [] { ui::DrawFileIcon(20, 20, ui::GetTheme().accentLight); }, true},
    {"a focused text box",
     [] {
         static const ui::TextBoxState state{"NAME", 4, 0};
         ui::DrawTextBox(ui::Rect{20, 20, 200, 22}, state, true);
     },
     true},
    {"a keyboard",
     [] {
         static const ui::KeyboardState keyboard;
         ui::DrawKeyboard(ui::PlaceKeyboard(keyboard, PART_AREA, 20, false), keyboard, false);
     },
     true},
    {"a toast",
     [] {
         static ui::Toast toast;
         ui::ShowToast(toast, "SAVED");
         ui::DrawToast(toast, 200, 20);
     },
     true},
    {"a dialog",
     [] {
         static const ui::Dialog dialog{.kind = ui::DialogKind::WARNING, .title = "DELETE SAVE?"};
         ui::DrawDialog(PART_AREA, dialog);
     },
     true},
    {"joined tabs",
     [] {
         static ui::TabsState state;
         static_cast<void>(ui::DrawTabs(PART_AREA, {"VIDEO", "AUDIO"}, 0, state));
     },
     true},
    {"detached tabs",
     [] {
         static ui::TabsState state;
         static_cast<void>(ui::DrawTabs(PART_AREA, {"VIDEO", "AUDIO"}, 0, state, ui::TabsOptions{.detached = true, .gap = 6}));
     },
     true},
};

// With the theme's flatShading and no glow (a glow fades outwards) every part a widget draws by itself is in one colour
// a draw, in no more draws and vertices than the shaded part; the plain theme leaves it off and draws as before once it is off again. Every part is
// read inside one frame, so the pulses stand still between the readings.
void TestFlatShading()
{
    ui::Theme saved = ui::GetTheme();
    Check("the plain theme shades its widgets", !ui::PlainTheme().flatShading);
    ui::Theme flat = saved;
    flat.flatShading = true;
    flat.glow = 0;
    ui::BeginFrame();
    for (const WidgetPart &part : WIDGET_PARTS) {
        std::string name = part.name;
        ui::SetTheme(saved);
        PartReading shaded = ReadPart(part);
        ui::SetTheme(flat);
        PartReading drawnFlat = ReadPart(part);
        ui::SetTheme(saved);
        PartReading again = ReadPart(part);
        Check(name + " is shaded by default", (shaded.counts.shadedDraws > 0) == part.shadedByDefault, "(" + std::to_string(shaded.counts.shadedDraws) + ")");
        Check(name + " has one colour a draw when flat", drawnFlat.counts.shadedDraws == 0, "(" + std::to_string(drawnFlat.counts.shadedDraws) + ")");
        Check(name + " differs when flat", drawnFlat.checksum != shaded.checksum);
        Check(name + " takes no more draws and vertices when flat",
              drawnFlat.counts.draws <= shaded.counts.draws && drawnFlat.counts.vertices <= shaded.counts.vertices,
              "(" + std::to_string(drawnFlat.counts.draws) + " draws, " + std::to_string(drawnFlat.counts.vertices) + " vertices against "
                  + std::to_string(shaded.counts.draws) + ", " + std::to_string(shaded.counts.vertices) + ")");
        Check(name + " is as before with the flag off again", again.checksum == shaded.checksum);
    }
    // A flat lamp is a ring 7 units in radius, alone when off; lit, the same ring round a disc, in every lit state:
    // two draws where the shaded lamp without its halo takes four, and fewer vertices.
    ui::SetTheme(flat);
    fake_platform::ResetDrawnBounds();
    ui::DrawLamp(40, 40, ui::Lamp::OFF);
    fake_platform::DrawnCounts ring = fake_platform::GetDrawnCounts();
    uint32_t offChecksum = fake_platform::GetDrawnChecksum();
    Check("a flat lamp that is off is one ring 7 units in radius", ring.draws == 1 && SameRect(fake_platform::GetDrawnBounds(), ui::Rect{33, 33, 14, 14}));
    ui::Theme noGlow = saved;
    noGlow.glow = 0;
    ui::SetTheme(noGlow);
    fake_platform::ResetDrawnBounds();
    ui::DrawLamp(40, 40, ui::Lamp::ON);
    fake_platform::DrawnCounts shadedLamp = fake_platform::GetDrawnCounts();
    ui::SetTheme(flat);
    for (ui::Lamp state : {ui::Lamp::ON, ui::Lamp::WAITING, ui::Lamp::FAILED}) {
        fake_platform::ResetDrawnBounds();
        ui::DrawLamp(40, 40, state);
        fake_platform::DrawnCounts lit = fake_platform::GetDrawnCounts();
        Check("a flat lamp that is lit is a disc inside the ring, as large as the lamp that is off (state " + std::to_string(static_cast<int>(state)) + ")",
              lit.draws == 2 && lit.vertices == ring.vertices + ring.vertices / 2 && lit.shadedDraws == 0
                  && SameRect(fake_platform::GetDrawnBounds(), ui::Rect{33, 33, 14, 14}) && fake_platform::GetDrawnChecksum() != offChecksum,
              "(" + std::to_string(lit.draws) + " draws, " + std::to_string(lit.vertices) + " vertices)");
        Check("it takes fewer draws and vertices than the shaded lamp's four discs", lit.draws < shadedLamp.draws && lit.vertices < shadedLamp.vertices,
              "(" + std::to_string(shadedLamp.draws) + " draws, " + std::to_string(shadedLamp.vertices) + " vertices shaded)");
    }
    // Every button shape, on a round button, on a pill and alone, and the controller's own glyphs: one colour a draw,
    // the round button its face alone.
    bool shapesFlat = true;
    bool facesAlone = true;
    for (int value = static_cast<int>(ui::ButtonShape::TRIANGLE); value <= static_cast<int>(ui::ButtonShape::REPEAT); value++) {
        auto shape = static_cast<ui::ButtonShape>(value);
        ui::SetTheme(saved);
        fake_platform::ResetDrawnBounds();
        static_cast<void>(ui::DrawButtonGlyph(20, 20, ui::ShapeGlyph(shape, saved.accent)));
        int shadedDraws = fake_platform::GetDrawnCounts().draws;
        ui::SetTheme(flat);
        fake_platform::ResetDrawnBounds();
        static_cast<void>(ui::DrawButtonGlyph(20, 20, ui::ShapeGlyph(shape, saved.accent)));
        facesAlone = facesAlone && fake_platform::GetDrawnCounts().draws == shadedDraws - 2;
        static_cast<void>(ui::DrawButtonGlyph(60, 20, shape >= ui::ButtonShape::PLAY ? ui::MediaGlyph(shape) : ui::ArrowGlyph(shape)));
        ui::DrawButtonShape(shape, 100, 30, 18, saved.accent);
        shapesFlat = shapesFlat && fake_platform::GetDrawnCounts().shadedDraws == 0;
    }
    Check("every button shape is flat on a round button, on a pill and alone", shapesFlat);
    Check("a flat round button is its face alone, without the halo and the highlight", facesAlone);
    fake_platform::ResetDrawnBounds();
    for (int value = 0; value < xodk::input::gamepad::BUTTON_COUNT; value++)
        static_cast<void>(ui::DrawButtonGlyph(20, 20, ui::GamepadGlyph(static_cast<Button>(value))));
    Check("every controller button's glyph is flat", fake_platform::GetDrawnCounts().shadedDraws == 0);
    // The lit lamp's ring is the text colour unless the theme's litLampRing is set, which leaves the unlit lamp's alone.
    ui::Theme ringed = flat;
    ringed.litLampRing = ui::MakeColour(0x7A8894);
    uint32_t lampChecksums[2][4] = {};
    for (int own = 0; own < 2; own++) {
        ui::SetTheme(own == 1 ? ringed : flat);
        for (int state = 0; state < 4; state++) {
            fake_platform::ResetDrawnBounds();
            ui::DrawLamp(40, 40, static_cast<ui::Lamp>(state));
            lampChecksums[own][state] = fake_platform::GetDrawnChecksum();
        }
    }
    int off = static_cast<int>(ui::Lamp::OFF);
    bool litDiffer = true;
    for (int state = 0; state < 4; state++)
        litDiffer = litDiffer && (state == off || lampChecksums[0][state] != lampChecksums[1][state]);
    Check("litLampRing colours the ring of a lamp that is on, waiting or failed", litDiffer);
    Check("the lamp that is off keeps its ring in the metal", lampChecksums[0][off] == lampChecksums[1][off]);
    ringed.litLampRing = flat.text;
    ui::SetTheme(ringed);
    fake_platform::ResetDrawnBounds();
    ui::DrawLamp(40, 40, ui::Lamp::ON);
    Check("an unset litLampRing is the text colour", fake_platform::GetDrawnChecksum() == lampChecksums[0][static_cast<int>(ui::Lamp::ON)]);
    Check("the plain theme leaves litLampRing unset", ui::PlainTheme().litLampRing.a == 0);
    // onLampFill colours the lamp that is on, shaded and flat, and no other state; unset, it is the accent.
    for (const ui::Theme &base : {saved, flat}) {
        std::string look = base.flatShading ? "flat" : "shaded";
        ui::Theme own = base;
        own.onLampFill = ui::MakeColour(0x47C83E);
        uint32_t checksums[2][4] = {};
        for (int set = 0; set < 2; set++) {
            ui::SetTheme(set == 1 ? own : base);
            for (int state = 0; state < 4; state++) {
                fake_platform::ResetDrawnBounds();
                ui::DrawLamp(40, 40, static_cast<ui::Lamp>(state));
                checksums[set][state] = fake_platform::GetDrawnChecksum();
            }
        }
        int on = static_cast<int>(ui::Lamp::ON);
        bool othersSame = true;
        for (int state = 0; state < 4; state++)
            othersSame = othersSame && (state == on || checksums[0][state] == checksums[1][state]);
        Check("onLampFill colours the " + look + " lamp that is on", checksums[0][on] != checksums[1][on]);
        Check("it leaves the " + look + " lamps that are off, waiting and failed", othersSame);
        own.onLampFill = base.accent;
        ui::SetTheme(own);
        fake_platform::ResetDrawnBounds();
        ui::DrawLamp(40, 40, ui::Lamp::ON);
        // Set to the accent, the flat lamp is the unset one; the shaded one differs only by its rim, darkened from the fill.
        Check("an unset onLampFill is the accent (" + look + ")", !base.flatShading || fake_platform::GetDrawnChecksum() == checksums[0][on]);
        fake_platform::ResetDrawnBounds();
        static_cast<void>(ui::DrawStatus(20, 100, 300, "NETWORK", ui::Lamp::ON, {}));
        uint32_t statusOwn = fake_platform::GetDrawnChecksum();
        ui::SetTheme(base);
        fake_platform::ResetDrawnBounds();
        static_cast<void>(ui::DrawStatus(20, 100, 300, "NETWORK", ui::Lamp::ON, {}));
        own.onLampFill = ui::MakeColour(0x47C83E);
        ui::SetTheme(own);
        fake_platform::ResetDrawnBounds();
        static_cast<void>(ui::DrawStatus(20, 100, 300, "NETWORK", ui::Lamp::ON, {}));
        Check("a status block's lamp follows onLampFill (" + look + ")", fake_platform::GetDrawnChecksum() != statusOwn);
    }
    Check("the plain theme leaves onLampFill unset", ui::PlainTheme().onLampFill.a == 0);
    ui::SetTheme(flat);
    // A dark face (BLACK's, or a title's own) gets a ring as large as the face, one more draw; a light face none.
    auto readGlyph = [](const ui::ButtonGlyph &glyph, float size) {
        fake_platform::ResetDrawnBounds();
        static_cast<void>(ui::DrawButtonGlyph(20, 20, glyph, size));
        return PartReading{fake_platform::GetDrawnCounts(), fake_platform::GetDrawnChecksum()};
    };
    for (float size : {18.0f, 36.0f}) {
        PartReading light = readGlyph(ui::GamepadGlyph(Button::WHITE), size);
        PartReading black = readGlyph(ui::GamepadGlyph(Button::BLACK), size);
        ui::Rect ringed = fake_platform::GetDrawnBounds();
        PartReading dark = readGlyph(ui::ShapeGlyph(ui::ButtonShape::SQUARE, ui::MakeColour(0x202830)), size);
        PartReading mid = readGlyph(ui::ShapeGlyph(ui::ButtonShape::SQUARE, ui::MakeColour(0x2F7FE0)), size);
        std::string at = " at " + std::to_string(static_cast<int>(size)) + " units";
        Check("a flat light face has no ring" + at, light.counts.draws == 1);
        Check("the flat BLACK button has a ring within its face" + at,
              black.counts.draws == 2 && black.counts.shadedDraws == 0 && SameRect(ringed, ui::Rect{20, 20, size, size}));
        Check("a title's dark face has the ring, a brighter one none" + at, dark.counts.draws == mid.counts.draws + 1);
    }
    ui::SetTheme(saved);
    fake_platform::ResetDrawnBounds();
    static_cast<void>(ui::DrawButtonGlyph(20, 20, ui::GamepadGlyph(Button::BLACK)));
    Check("the shaded BLACK button has no ring", fake_platform::GetDrawnCounts().draws == 3);
    ui::SetTheme(flat);
    // The spinner keeps its faint ring under the arc, so it is shaded either way; flat, the arc is at one strength.
    ui::SetTheme(saved);
    fake_platform::ResetDrawnBounds();
    ui::DrawSpinner(40, 40, 8, saved.accent);
    uint32_t fadingSpinner = fake_platform::GetDrawnChecksum();
    fake_platform::DrawnCounts fadingCounts = fake_platform::GetDrawnCounts();
    ui::SetTheme(flat);
    fake_platform::ResetDrawnBounds();
    ui::DrawSpinner(40, 40, 8, saved.accent);
    Check("a flat spinner differs and takes the same vertices",
          fake_platform::GetDrawnChecksum() != fadingSpinner && fake_platform::GetDrawnCounts().vertices == fadingCounts.vertices);

    // A surface the title draws stays the title's: the drawer is asked as before and the widget adds no fill of its own.
    SurfaceCalls calls;
    ui::Theme own = flat;
    own.drawSurface = CountSurface;
    own.drawSurfaceContext = &calls;
    ui::SetTheme(own);
    fake_platform::ResetDrawnBounds();
    static_cast<void>(ui::DrawPanel(PART_AREA));
    ui::DrawSelectionBar(ui::Rect{40, 100, 300, 18});
    Check("a flat theme's own surfaces are asked for and drawn by the title alone",
          calls.counts[static_cast<int>(ui::Surface::PANEL)][static_cast<int>(ui::SurfaceState::NORMAL)] == 1
              && calls.counts[static_cast<int>(ui::Surface::SELECTION_BAR)][static_cast<int>(ui::SurfaceState::LIT)] == 1
              && fake_platform::GetDrawnCounts().draws == 0);
    ui::SetTheme(saved);
    ui::EndFrame();
}

// How often the fake canvas was given text since ResetDrawnBounds, and how often in black (a shadow).
struct TextReading {
    int drawn = 0;
    int black = 0;
};

TextReading ReadText(const std::string &text)
{
    TextReading reading;
    for (const fake_platform::DrawnText &drawn : fake_platform::GetDrawnTexts()) {
        if (drawn.text != text)
            continue;
        reading.drawn++;
        if (drawn.colour.r == 0 && drawn.colour.g == 0 && drawn.colour.b == 0)
            reading.black++;
    }
    return reading;
}

// The widgets draw their prominent text plain unless the theme's textShadows is set, which puts DrawShadowedText's
// shadow under it; DrawShadowedText itself always draws its shadow.
void TestTextShadows()
{
    ui::Theme saved = ui::GetTheme();
    Check("the plain theme draws no text shadows", !ui::PlainTheme().textShadows);
    static const ui::Dialog dialog{.kind = ui::DialogKind::NOTICE, .title = "SETTINGS SAVED"};
    static const std::vector<ui::TreeNode> nodes{ui::TreeNode{.label = "RACING", .labelScale = 2}};
    auto drawAll = [] {
        static ui::TabsState tabs;
        static ui::ListState tree;
        fake_platform::ResetDrawnBounds();
        static_cast<void>(ui::DrawStatus(20, 20, 200, "NETWORK", ui::Lamp::ON, {}));
        static_cast<void>(ui::DrawTabs(PART_AREA, {"VIDEO", "AUDIO"}, 0, tabs));
        static_cast<void>(ui::DrawTabs(PART_AREA, {"GAME", "SOUND"}, 0, tabs, ui::TabsOptions{.detached = true}));
        ui::DrawDialog(PART_AREA, dialog);
        ui::DrawTree(PART_AREA, nodes, -1, tree);
    };
    const char *const prominent[] = {"NETWORK", "VIDEO", "GAME", "SETTINGS SAVED", "RACING"};
    ui::BeginFrame();
    drawAll();
    for (const char *text : prominent) {
        TextReading reading = ReadText(text);
        Check(std::string(text) + " is drawn once, without a shadow, by default", reading.drawn == 1 && reading.black == 0,
              "(" + std::to_string(reading.drawn) + ", " + std::to_string(reading.black) + " black)");
    }
    ui::Theme shadowed = saved;
    shadowed.textShadows = true;
    ui::SetTheme(shadowed);
    drawAll();
    for (const char *text : prominent) {
        TextReading reading = ReadText(text);
        Check(std::string(text) + " is drawn over a shadow with textShadows", reading.drawn == 2 && reading.black == 1,
              "(" + std::to_string(reading.drawn) + ", " + std::to_string(reading.black) + " black)");
    }
    Check("the tab not selected has no shadow either way", ReadText("AUDIO").drawn == 1);
    ui::SetTheme(saved);
    fake_platform::ResetDrawnBounds();
    ui::DrawShadowedText(20, 20, "TITLE", saved.text);
    const std::vector<fake_platform::DrawnText> &texts = fake_platform::GetDrawnTexts();
    Check("DrawShadowedText draws its shadow whatever the theme", texts.size() == 2 && ReadText("TITLE").black == 1 && texts[0].x == 21 && texts[0].y == 21);
    ui::EndFrame();
}


// --- Sizes from the font

// The widgets place their marks and size their rows from the font's height: a status block's lamp sits on its name's
// line and its lines follow under it, hints, headings, tabs, tree rows and keys grow with a font taller than the
// built-in ones, and with the built-in fonts every size is the constant it was.
void TestFontSizes()
{
    const ui::Font fourteen = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT + 1);
    const ui::Font twentyTwo = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT + 2);
    ui::Theme saved = ui::GetTheme();
    static const ui::KeyboardState keyboard;
    static const std::vector<ui::TreeNode> nodes{ui::TreeNode{.label = "FIRST"}, ui::TreeNode{.label = "SECOND", .labelScale = 1.5f}};
    struct Sizes {
        const char *name;
        ui::Font font;
        float text;     // the font's height
        float hints;
        float heading;
        float section;
        float tabs;
        float key;
        float treeRow;
    };
    const Sizes sizes[] = {{"the built-in font", saved.font, 8, 18, 22, 14, 22, 24, 20},
                           {"a 14-unit font", fourteen, 14, 18, 22, 20, 22, 24, 25},
                           {"a 22-unit font", twentyTwo, 22, 24, 28, 28, 28, 26, 37}};
    ui::BeginFrame();
    for (const Sizes &wanted : sizes) {
        std::string name = wanted.name;
        ui::Theme theme = saved;
        theme.font = wanted.font;
        theme.glow = 0;
        ui::SetTheme(theme);
        // The lamp's centre is the middle of the name's line, 4 units under y; the first line is 6 under the name.
        fake_platform::ResetDrawnBounds();
        float after = ui::DrawStatus(20, 100, 600, "NETWORK", ui::Lamp::ON, {{"IP: 192.0.2.10", theme.text}});
        ui::Rect lamp = fake_platform::GetDrawnBounds();
        const std::vector<fake_platform::DrawnText> &texts = fake_platform::GetDrawnTexts();
        CheckNumber(name + ": a status lamp is centred on its name's line", lamp.y + lamp.h / 2, 104 + wanted.text / 2);
        Check(name + ": the name and the first line are a text height and 6 units apart",
              texts.size() == 2 && texts[0].y == 104 && texts[1].y == 104 + wanted.text + 6);
        CheckNumber(name + ": a status block ends 6 units under its last line", after, 104 + wanted.text + 6 + wanted.text + 4 + 6);
        CheckNumber(name + ": hints height", ui::GetHintsHeight(), wanted.hints);
        CheckNumber(name + ": heading height", ui::GetHeadingHeight(), wanted.heading);
        CheckNumber(name + ": section height", ui::GetSectionHeight(), wanted.section);
        CheckNumber(name + ": the panel starts under the tabs' row", ui::GetTabsPanelArea(ui::Rect{0, 0, 400, 300}).y, wanted.tabs);
        ui::Panel panel{ui::Rect{0, 0, 400, 300}, 10, 10, 380, 290};
        ui::DrawPanelHeading(panel, "STATUS");
        CheckNumber(name + ": a panel's heading moves the cursor by its row and 6 units", panel.y, 10 + wanted.heading + 6);
        // A hint's label is centred in the hints' height.
        fake_platform::ResetDrawnBounds();
        static_cast<void>(ui::DrawHint(20, 200, ui::Hint{ui::GamepadGlyph(Button::A), "SELECT"}));
        const fake_platform::DrawnText &label = fake_platform::GetDrawnTexts().back();
        CheckNumber(name + ": a hint's label is centred on its glyph", label.y + wanted.text / 2, 200 + wanted.hints / 2);
        // The keyboard is as tall as its rows of keys and the padding round them.
        float rows = static_cast<float>(xodk::input::screen_keyboard::GetLayout(xodk::input::screen_keyboard::LayoutKind::TEXT).rows.size());
        CheckNumber(name + ": key height", (ui::PlaceKeyboard(keyboard, ui::Rect{0, 0, 854, 0}, 0, false).h - 20 + 4) / rows - 4, wanted.key);
        // The second row of a tree starts a row under the first: its label is centred in it.
        static ui::ListState tree;
        tree = ui::ListState{};
        fake_platform::ResetDrawnBounds();
        ui::DrawTree(ui::Rect{0, 0, 400, 200}, nodes, -1, tree);
        float secondMiddle = 0;
        for (const fake_platform::DrawnText &drawn : fake_platform::GetDrawnTexts()) {
            if (drawn.text == "SECOND")
                secondMiddle = drawn.y + wanted.text * 1.5f / 2;
        }
        CheckNumber(name + ": tree row height", secondMiddle, wanted.treeRow * 1.5f);
    }
    ui::SetTheme(saved);
    ui::EndFrame();
}


// --- Fonts of the larger parts

// The font, the render scale and the top the fake canvas was given text at since ResetDrawnBounds; scale 0 when it was
// not drawn.
struct FontReading {
    ui::Font font{};
    float scale = 0;
    float y = 0;
};

FontReading ReadFont(const std::string &text)
{
    for (const fake_platform::DrawnText &drawn : fake_platform::GetDrawnTexts()) {
        if (drawn.text == text)
            return FontReading{drawn.font, drawn.scale, drawn.y};
    }
    return FontReading{};
}

// A menu's labels and a dialog's title are drawn larger than the text around them: stretched from the theme's font
// unless the theme gives them a font of their own, which is then drawn at the scale the theme sets (1), with the rest
// of the dialog and other box buttons in their own fonts.
void TestRoleFonts()
{
    const ui::Font body = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT + 1);
    const ui::Font large = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT + 2);
    const ui::Font button = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT);
    ui::Theme saved = ui::GetTheme();
    static const ui::Dialog dialog{.kind = ui::DialogKind::WAIT, .title = "LOADING", .detail = "SLOT 2", .body = "WAIT"};
    static const ui::MenuState menu;
    auto drawAll = [] {
        fake_platform::ResetDrawnBounds();
        ui::DrawMenu(ui::Rect{0, 0, 400, 200}, {"START", "QUIT"}, menu);
        ui::DrawBoxButton(ui::Rect{0, 300, 300, 40}, "APPLY", false);
        ui::DrawDialog(ui::Rect{0, 0, 854, 480}, dialog);
    };
    ui::Theme theme = saved;
    theme.font = body;
    theme.glow = 0;
    ui::SetTheme(theme);
    ui::BeginFrame();
    drawAll();
    Check("a menu's labels are the theme's font stretched by default", ReadFont("START").font == body && ReadFont("START").scale > 1);
    Check("a dialog's title is the theme's font stretched by default", ReadFont("LOADING").font == body && ReadFont("LOADING").scale > 1);
    CheckNumber("the detail starts a stretched title line and its gaps under the title", ReadFont("SLOT 2").y - ReadFont("LOADING").y, 28 + 4 + 8);

    theme.ownButtonFont = true;
    theme.buttonFont = button;
    ui::SetTheme(theme);
    drawAll();
    Check("without a menu font a menu's labels take the button font", ReadFont("START").font == button && ReadFont("APPLY").font == button);

    theme.ownMenuFont = true;
    theme.menuFont = large;
    theme.menuTextScale = 1;
    theme.ownDialogTitleFont = true;
    theme.dialogTitleFont = large;
    theme.dialogTitleScale = 1;
    ui::SetTheme(theme);
    drawAll();
    Check("a menu font draws the menu's labels at scale 1", ReadFont("START").font == large && ReadFont("START").scale == 1 && ReadFont("QUIT").font == large);
    Check("other box buttons keep the button font", ReadFont("APPLY").font == button);
    Check("a dialog title font draws the title and a wait's body at scale 1",
          ReadFont("LOADING").font == large && ReadFont("LOADING").scale == 1 && ReadFont("WAIT").font == large);
    Check("the dialog's detail stays in the theme's font", ReadFont("SLOT 2").font == body && ReadFont("SLOT 2").scale == 1);
    Check("the theme's font is back after them", ui::GetTheme().font == body);
    CheckNumber("the dialog is laid out by the title font's height", ReadFont("SLOT 2").y - ReadFont("LOADING").y, 22 + 4 + 8);
    // A title too long for one line in the title font goes down to the theme's font before it takes more lines.
    static const ui::Dialog longTitle{.kind = ui::DialogKind::QUESTION, .title = "DELETE LONG_FOLDER_NAME?", .detail = "SLOT 3"};
    fake_platform::ResetDrawnBounds();
    ui::DrawDialog(ui::Rect{0, 0, 854, 480}, longTitle);
    Check("a title too long for the title font is drawn whole in the theme's font",
          ReadFont("DELETE LONG_FOLDER_NAME?").font == body && ReadFont("DELETE LONG_FOLDER_NAME?").scale == 1);
    CheckNumber("the dialog is then laid out by the theme's font's height", ReadFont("SLOT 3").y - ReadFont("DELETE LONG_FOLDER_NAME?").y, 14 + 4 + 8);
    ui::SetTheme(saved);
    ui::EndFrame();
}

// Shortening and capitals into storage the caller keeps give what the allocating versions give, and leave text that
// already fits where it is.
void TestKeptStorage()
{
    ui::Theme saved = ui::GetTheme();
    ui::SetTheme(ui::PlainTheme());
    std::string storage;
    const std::string_view fits = "SHORT";
    std::string_view shown = ui::ShortenToWidth(fits, 200, 1, storage);
    Check("text that fits is returned as it is, storage untouched", shown.data() == fits.data() && shown == fits && storage.empty());
    const std::string_view longText = "A NAME MUCH TOO LONG FOR ITS ROOM";
    shown = ui::ShortenToWidth(longText, 80, 1, storage);
    Check("text too long is shortened into storage as ShortenToWidth shortens it", shown == ui::ShortenToWidth(longText, 80) && shown.data() == storage.data(),
          std::string(shown));
    size_t room = storage.capacity();
    shown = ui::ShortenToWidth("ANOTHER NAME TOO LONG AS WELL", 80, 1, storage);
    Check("storage keeps its room from call to call", storage.capacity() == room && shown == ui::ShortenToWidth("ANOTHER NAME TOO LONG AS WELL", 80));
    const ui::Font wide = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT + 2);
    Check("shortened in another font as ShortenToWidth shortens it in that font",
          ui::ShortenToWidth(longText, 200, 1, wide, storage) == ui::ShortenToWidth(longText, 200, 1, wide) && storage.size() < longText.size(), storage);
    std::string capitals;
    Check("capitals into storage are UpperCase's", ui::UpperCase("oxos_gdb \xC3\xA9", capitals) == ui::UpperCase(std::string("oxos_gdb \xC3\xA9")),
          capitals);
    ui::SetTheme(saved);
}

// A status block's lines stand 6 units under its name and 4 apart, with 6 under the last, unless the theme sets the
// two spaces.
void TestStatusSpacing()
{
    ui::Theme saved = ui::GetTheme();
    ui::Theme theme = saved;
    theme.glow = 0;
    ui::SetTheme(theme);
    ui::BeginFrame();
    float textHeight = ui::GetTextHeight();
    fake_platform::ResetDrawnBounds();
    float after = ui::DrawStatus(10, 100, 300, "SERVER", ui::Lamp::ON, {{"FIRST", theme.text}, {"SECOND", theme.text}});
    CheckNumber("a status block's first line is 6 units under its name", ReadFont("FIRST").y - ReadFont("SERVER").y, textHeight + 6);
    CheckNumber("its lines are 4 units apart", ReadFont("SECOND").y - ReadFont("FIRST").y, textHeight + 4);
    CheckNumber("it ends 6 units under its last line", after - ReadFont("SECOND").y, textHeight + 4 + 6);

    theme.statusLineGap = 1;
    theme.statusBlockGap = 5;
    ui::SetTheme(theme);
    fake_platform::ResetDrawnBounds();
    after = ui::DrawStatus(10, 100, 300, "SERVER", ui::Lamp::ON, {{"FIRST", theme.text}, {"SECOND", theme.text}});
    CheckNumber("statusLineGap is the space under the name", ReadFont("FIRST").y - ReadFont("SERVER").y, textHeight + 1);
    CheckNumber("and between two lines", ReadFont("SECOND").y - ReadFont("FIRST").y, textHeight + 1);
    CheckNumber("statusBlockGap is the space under the last line", after - ReadFont("SECOND").y, textHeight + 1 + 5);
    Check("the plain theme leaves a status block's spacing unset", ui::PlainTheme().statusLineGap == 0 && ui::PlainTheme().statusBlockGap == 0);
    ui::SetTheme(saved);
    ui::EndFrame();
}

// A tree's large labels are the theme's font stretched by their labelScale unless the theme gives them a font of
// their own, which is drawn at scale 1 and sizes the rows; the other rows keep the theme's font.
void TestTreeLabelFont()
{
    const ui::Font body = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT + 1);
    const ui::Font large = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT + 2);
    ui::Theme saved = ui::GetTheme();
    static const std::vector<ui::TreeNode> nodes{ui::TreeNode{.label = "FOLDER"}, ui::TreeNode{.label = "TITLE", .labelScale = 1.5f},
                                                 ui::TreeNode{.label = "FILE"}};
    static ui::ListState tree;
    ui::Theme theme = saved;
    theme.font = body;
    theme.glow = 0;
    ui::SetTheme(theme);
    ui::BeginFrame();
    fake_platform::ResetDrawnBounds();
    ui::DrawTree(ui::Rect{0, 0, 600, 300}, nodes, -1, tree);
    Check("a tree's large label is the theme's font stretched by default", ReadFont("TITLE").font == body && ReadFont("TITLE").scale == 1.5f);
    CheckNumber("its rows are the stretched label and 4 units tall", ReadFont("FILE").y - ReadFont("FOLDER").y, 2 * (14 * 1.5f + 4));

    theme.ownTreeLabelFont = true;
    theme.treeLabelFont = large;
    ui::SetTheme(theme);
    fake_platform::ResetDrawnBounds();
    ui::DrawTree(ui::Rect{0, 0, 600, 300}, nodes, -1, tree);
    Check("a tree label font draws the large label at scale 1", ReadFont("TITLE").font == large && ReadFont("TITLE").scale == 1);
    Check("the other rows keep the theme's font", ReadFont("FOLDER").font == body && ReadFont("FILE").font == body);
    CheckNumber("the rows are the tree label font and 4 units tall", ReadFont("FILE").y - ReadFont("FOLDER").y, 2 * (22 + 4));
    CheckNumber("the large label is centred in its row", ReadFont("TITLE").y - ReadFont("FOLDER").y, 26 - (22 - 14) / 2.0f);
    Check("the theme's font is back after the tree", ui::GetTheme().font == body);
    theme.treeRowHeight = 30;
    ui::SetTheme(theme);
    fake_platform::ResetDrawnBounds();
    ui::DrawTree(ui::Rect{0, 0, 600, 300}, nodes, -1, tree);
    CheckNumber("treeRowHeight is the rows' height", ReadFont("FILE").y - ReadFont("FOLDER").y, 2 * 30);
    theme.treeRowHeight = 10;
    ui::SetTheme(theme);
    fake_platform::ResetDrawnBounds();
    ui::DrawTree(ui::Rect{0, 0, 600, 300}, nodes, -1, tree);
    CheckNumber("rows are never lower than their tallest label", ReadFont("FILE").y - ReadFont("FOLDER").y, 2 * 22);
    Check("the plain theme has no tree label font", !ui::PlainTheme().ownTreeLabelFont);
    ui::SetTheme(saved);
    ui::EndFrame();
}


// --- Sizes of parts

// The sizes a title centres parts by in a row of its own are what the widgets draw: a badge's plate, a lamp, the radio
// button's and the check box's marks (centred on their labels' lines) and a slider's knob (as tall as its track).
void TestPartSizes()
{
    const ui::Font fourteen = static_cast<ui::Font>(xodk::graphics::canvas::FONT_COUNT + 1);
    ui::Theme saved = ui::GetTheme();
    ui::BeginFrame();
    for (ui::Font font : {saved.font, fourteen}) {
        std::string name = font == fourteen ? "a 14-unit font: " : "the built-in font: ";
        ui::Theme theme = saved;
        theme.font = font;
        theme.glow = 0;
        theme.flatShading = true;
        ui::SetTheme(theme);
        float textHeight = ui::GetTextHeight();
        CheckNumber(name + "a badge is its text's height and 6 units", ui::GetBadgeHeight(), textHeight + 6);
        fake_platform::ResetDrawnBounds();
        static_cast<void>(ui::DrawBadge(20, 50, "NEW", theme.accent));
        ui::Rect badge = fake_platform::GetDrawnBounds();
        Check(name + "DrawBadge draws its plate that tall", std::fabs(badge.y - 50) < 0.5f && std::fabs(badge.h - ui::GetBadgeHeight()) < 0.5f,
              "(" + std::to_string(badge.y) + ", " + std::to_string(badge.h) + ")");
        CheckNumber(name + "a selector is as tall as a badge", ui::GetSelectorHeight(), ui::GetBadgeHeight());
        fake_platform::ResetDrawnBounds();
        ui::DrawLamp(100, 100, ui::Lamp::OFF);
        Check(name + "a lamp is GetLampSize across", SameRect(fake_platform::GetDrawnBounds(), ui::Rect{93, 93, ui::GetLampSize(), ui::GetLampSize()}));
        // The marks are centred on the label's line, whose top the title gives.
        fake_platform::ResetDrawnBounds();
        static_cast<void>(ui::DrawRadio(20, 200, "ON", false, false));
        ui::Rect radio = fake_platform::GetDrawnBounds();
        Check(name + "a radio button's mark is GetRadioMarkSize across, on its label's line",
              SameRect(radio, ui::Rect{20, 200 + textHeight / 2 - ui::GetRadioMarkSize() / 2, ui::GetRadioMarkSize(), ui::GetRadioMarkSize()}),
              "(" + std::to_string(radio.y) + ", " + std::to_string(radio.h) + ")");
        fake_platform::ResetDrawnBounds();
        static_cast<void>(ui::DrawCheckBox(20, 300, "MUTE", false, false));
        ui::Rect box = fake_platform::GetDrawnBounds();
        float boxTop = 300 + (textHeight - ui::GetCheckBoxMarkSize()) / 2;
        Check(name + "a check box's mark is GetCheckBoxMarkSize a side, on its label's line",
              std::fabs(box.y - boxTop) < 0.5f && std::fabs(box.h - ui::GetCheckBoxMarkSize()) < 0.5f && std::fabs(box.w - ui::GetCheckBoxMarkSize()) < 0.5f,
              "(" + std::to_string(box.y) + ", " + std::to_string(box.h) + ")");
        fake_platform::ResetDrawnBounds();
        ui::DrawSlider(ui::Rect{20, 400, 200, 12}, 0.5f);
        ui::Rect slider = fake_platform::GetDrawnBounds();
        Check(name + "a slider's knob is as tall as its track", std::fabs(slider.y - 400) < 0.01f && std::fabs(slider.h - 12) < 0.01f);
    }
    CheckNumber("a lamp is 14 units across", ui::GetLampSize(), 14);
    CheckNumber("a radio button's mark is 12 units across", ui::GetRadioMarkSize(), 12);
    CheckNumber("a check box's mark is 12 units a side", ui::GetCheckBoxMarkSize(), 12);
    ui::SetTheme(saved);
    ui::EndFrame();
}

}  // namespace

int main()
{
    TestUtf8();
    TestFitText();
    TestLayout();
    TestFocus();
    TestForms();
    TestMotion();
    TestFitTextInFont();
    TestDialogAnswers();
    TestKeyboardLayouts();
    TestAccents();
    TestWords();
    TestSurfaces();
    TestChoices();
    TestToastOptions();
    TestChoiceSurfaces();
    TestDetachedTabs();
    TestButtonLabels();
    TestSelector();
    TestFormColumns();
    TestStillSelection();
    TestFlatShading();
    TestTextShadows();
    TestFontSizes();
    TestRoleFonts();
    TestTreeLabelFont();
    TestStatusSpacing();
    TestKeptStorage();
    TestPartSizes();
    std::printf("ui_host: done, %d failed\n", failures);
    return failures;
}
