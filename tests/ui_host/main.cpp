// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// XODK UI's logic on the build machine (src/ui on the fake platform in fake_platform.cpp, where text is 8 units a
// character): UTF-8 stepping (src/ui/utf8.h), FitScale and FitText, SplitColumns and Inset, FindFocus, PressForm,
// Transition and Approach, and the translator. Each check prints "ui_host: PASS name" or "ui_host: FAIL name" with
// what it got; the exit status is the number of failures.

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include <xodk/ui/ui.hpp>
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

// --- The title's own surfaces

struct SurfaceCalls {
    int counts[6][2] = {};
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

}  // namespace

int main()
{
    TestUtf8();
    TestFitText();
    TestLayout();
    TestFocus();
    TestForms();
    TestMotion();
    TestAccents();
    TestWords();
    TestSurfaces();
    std::printf("ui_host: done, %d failed\n", failures);
    return failures;
}
