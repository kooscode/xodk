// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ui_settings: a title's options screen made with XODK's widgets (<xodk/ui/ui.hpp>): four tabs (VIDEO, AUDIO, CONTROLS,
// PROFILE) of rows chosen with the selection bar, with choices, radio buttons, volume bars and a player name typed on the
// on-screen keyboard; APPLY and RESET box buttons, a notice when the settings are applied, and a question before leaving
// with changes not applied. The settings are kept in memory only. Drawn on the canvas, read with gamepad button events;
// no SDL and no OpenGL.

#include <algorithm>
#include <string>
#include <vector>
#include <xodk.hpp>

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace ui = xodk::ui;
using gamepad::Button;

// The logical screen: 854 x 480 units, stretched over 720p or 480p.
constexpr float WIDTH = 854;
constexpr float HEIGHT = 480;
constexpr float HINTS_Y = HEIGHT - 32;

// The tabs, and the panel under them.
enum class Tab : uint8_t {
    VIDEO,
    AUDIO,
    CONTROLS,
    PROFILE,
};
constexpr int TAB_COUNT = 4;
const ui::Rect TABS_AREA{40, 30, WIDTH - 80, 400};

// A row's height, and how far in from the panel's inside its label and its control start.
constexpr float ROW_HEIGHT = 36;
constexpr float LABEL_INDENT = 28;
constexpr float CONTROL_INDENT = 260;

// The box buttons at the bottom of the panel.
constexpr float BUTTON_WIDTH = 160;
constexpr float BUTTON_HEIGHT = 32;
constexpr float BUTTON_GAP = 20;


// Every setting the screen changes.
struct Settings {
    int resolution = 1;       // 0: 480P, 1: 720P
    bool widescreen = true;
    int music = 8;            // tenths of full volume
    int effects = 10;
    bool vibration = true;
    bool invertY = false;
    std::string name = "PLAYER";

    bool operator==(const Settings &) const = default;
};

// What the screen shows: the settings being changed and those last applied, the tab, the selected row (past the tab's
// rows: the buttons, APPLY or RESET), the keyboard and the dialog shown.
struct Screen {
    Settings settings;
    Settings applied;
    Tab tab = Tab::VIDEO;
    int row = 0;
    int button = 0;                    // on the buttons' row: 0 APPLY, 1 RESET
    ui::TextBoxState name{"", 0, 16};  // the name being typed, kept only on ENTER
    bool typing = false;
    ui::KeyboardState keyboard;
    bool savedNotice = false;          // the SETTINGS SAVED notice is up
    bool leaveQuestion = false;        // the question about leaving without applying is up
    bool running = true;
    ui::TabsState tabs;
};

// How many rows of settings a tab has (the buttons' row comes after them).
int CountRows(Tab tab)
{
    if (tab == Tab::PROFILE)
        return 1;
    return 2;
}

// --- Input

// Changes the selected row's setting: step is -1 (left), 1 (right), or 0 (A: the next value).
void ChangeSetting(Screen &screen, int step)
{
    Settings &settings = screen.settings;
    switch (screen.tab) {
    case Tab::VIDEO:
        if (screen.row == 0)
            settings.resolution = step < 0 ? 0 : step > 0 ? 1 : 1 - settings.resolution;
        else
            settings.widescreen = step < 0 ? true : step > 0 ? false : !settings.widescreen;
        break;
    case Tab::AUDIO: {
        int &volume = screen.row == 0 ? settings.music : settings.effects;
        volume = std::clamp(volume + step, 0, 10);
        break;
    }
    case Tab::CONTROLS: {
        bool &on = screen.row == 0 ? settings.vibration : settings.invertY;
        on = step < 0 ? true : step > 0 ? false : !on;
        break;
    }
    case Tab::PROFILE:
        break;
    }
}

// Opens the keyboard on a copy of the player's name.
void StartTyping(Screen &screen)
{
    screen.name.text = screen.settings.name;
    screen.name.caret = screen.name.text.size();
    ui::OpenKeyboard(screen.keyboard, ui::KeyboardLayout::TEXT, screen.name.text.empty());
    screen.typing = true;
}

void PressKeyboard(Screen &screen, Button button)
{
    ui::KeyboardResult result = ui::PressKeyboard(screen.keyboard, screen.name, button);
    if (result == ui::KeyboardResult::NONE)
        return;
    if (result == ui::KeyboardResult::ENTER)
        screen.settings.name = ui::UpperCase(screen.name.text);
    screen.typing = false;
}

void PressButtonRow(Screen &screen, Button button)
{
    if (button == Button::DPAD_LEFT || button == Button::LEFT_STICK_LEFT) {
        screen.button = 0;
    } else if (button == Button::DPAD_RIGHT || button == Button::LEFT_STICK_RIGHT) {
        screen.button = 1;
    } else if (button == Button::A && screen.button == 0) {
        screen.applied = screen.settings;
        screen.savedNotice = true;
    } else if (button == Button::A) {
        screen.settings = screen.applied;
    }
}

void Press(Screen &screen, Button button)
{
    // While the keyboard or a dialog is up, every button is its own.
    if (screen.typing) {
        PressKeyboard(screen, button);
        return;
    }
    if (screen.savedNotice) {
        if (button == Button::A)
            screen.savedNotice = false;
        return;
    }
    if (screen.leaveQuestion) {
        if (button == Button::A)
            screen.running = false;
        else if (button == Button::B)
            screen.leaveQuestion = false;
        return;
    }
    if (button == Button::LEFT_TRIGGER || button == Button::RIGHT_TRIGGER) {
        int step = button == Button::LEFT_TRIGGER ? TAB_COUNT - 1 : 1;
        screen.tab = static_cast<Tab>((static_cast<int>(screen.tab) + step) % TAB_COUNT);
        screen.row = 0;
        return;
    }
    if (button == Button::BACK) {
        if (screen.settings == screen.applied)
            screen.running = false;
        else
            screen.leaveQuestion = true;
        return;
    }
    int rows = CountRows(screen.tab);
    if (button == Button::DPAD_UP || button == Button::LEFT_STICK_UP) {
        screen.row = std::max(0, screen.row - 1);
        return;
    }
    if (button == Button::DPAD_DOWN || button == Button::LEFT_STICK_DOWN) {
        screen.row = std::min(rows, screen.row + 1);
        return;
    }
    if (screen.row == rows) {
        PressButtonRow(screen, button);
        return;
    }
    if (screen.tab == Tab::PROFILE) {
        if (button == Button::A)
            StartTyping(screen);
        return;
    }
    if (button == Button::DPAD_LEFT || button == Button::LEFT_STICK_LEFT)
        ChangeSetting(screen, -1);
    else if (button == Button::DPAD_RIGHT || button == Button::LEFT_STICK_RIGHT)
        ChangeSetting(screen, 1);
    else if (button == Button::A && screen.tab != Tab::AUDIO)
        ChangeSetting(screen, 0);
}

// --- Drawing

// The rectangle of row index in the panel.
ui::Rect FindRow(const ui::Panel &panel, int index)
{
    return ui::Rect{panel.x + 16, panel.y + 8 + static_cast<float>(index) * ROW_HEIGHT, panel.width - 16, ROW_HEIGHT};
}

// A row's label, in the accent while it is selected, with the selection bar under it.
void DrawRowLabel(const ui::Rect &row, const std::string &label, bool selected)
{
    const ui::Theme &theme = ui::GetTheme();
    if (selected)
        ui::DrawSelectionBar(row);
    ui::DrawText(row.x + LABEL_INDENT, row.y + (ROW_HEIGHT - ui::GetTextHeight()) / 2, label, selected ? theme.accentPale : theme.text);
}

// A row of ON and OFF radio buttons, the one that is on ringed while the row is selected.
void DrawOnOffRow(const ui::Rect &row, const std::string &label, bool on, bool selected)
{
    DrawRowLabel(row, label, selected);
    float y = row.y + (ROW_HEIGHT - ui::GetTextHeight()) / 2;
    float x = ui::DrawRadio(row.x + CONTROL_INDENT, y, "ON", on, selected && on);
    ui::DrawRadio(x, y, "OFF", !on, selected && !on, true, false);
}

// A volume as a bar and its percentage.
void DrawVolumeRow(const ui::Rect &row, const std::string &label, int volume, bool selected)
{
    DrawRowLabel(row, label, selected);
    ui::DrawProgressBar(ui::Rect{row.x + CONTROL_INDENT, row.y + (ROW_HEIGHT - 10) / 2, 300, 10}, static_cast<float>(volume) / 10);
    ui::DrawText(row.x + CONTROL_INDENT + 316, row.y + (ROW_HEIGHT - ui::GetTextHeight()) / 2, std::to_string(volume * 10) + "%",
                 ui::GetTheme().text);
}

void DrawSettingRows(const Screen &screen, const ui::Panel &panel)
{
    const Settings &settings = screen.settings;
    switch (screen.tab) {
    case Tab::VIDEO: {
        ui::Rect row = FindRow(panel, 0);
        DrawRowLabel(row, "RESOLUTION", screen.row == 0);
        ui::DrawChoices(row.x + CONTROL_INDENT, row.y + 6, {"480P", "720P"}, settings.resolution, screen.row == 0 ? settings.resolution : -1);
        DrawOnOffRow(FindRow(panel, 1), "WIDESCREEN", settings.widescreen, screen.row == 1);
        break;
    }
    case Tab::AUDIO:
        DrawVolumeRow(FindRow(panel, 0), "MUSIC", settings.music, screen.row == 0);
        DrawVolumeRow(FindRow(panel, 1), "EFFECTS", settings.effects, screen.row == 1);
        break;
    case Tab::CONTROLS:
        DrawOnOffRow(FindRow(panel, 0), "VIBRATION", settings.vibration, screen.row == 0);
        DrawOnOffRow(FindRow(panel, 1), "INVERT Y", settings.invertY, screen.row == 1);
        break;
    case Tab::PROFILE: {
        ui::Rect row = FindRow(panel, 0);
        DrawRowLabel(row, "NAME", screen.row == 0);
        ui::TextBoxState shown = screen.typing ? screen.name : ui::TextBoxState{settings.name, settings.name.size(), 16};
        ui::DrawTextBox(ui::Rect{row.x + CONTROL_INDENT, row.y + 7, 260, 22}, shown, screen.typing);
        if (screen.typing) {
            float keyboardY = row.y + ROW_HEIGHT + 12;
            ui::DrawKeyboard(ui::PlaceKeyboard(screen.keyboard, ui::Rect{panel.x, keyboardY, panel.width, 0}, keyboardY, false), screen.keyboard, false);
        }
        break;
    }
    }
}

// APPLY and RESET at the bottom of the panel, lit while their row is selected.
void DrawButtons(const Screen &screen, const ui::Panel &panel)
{
    bool selected = screen.row == CountRows(screen.tab);
    float x = panel.x + (panel.width - 2 * BUTTON_WIDTH - BUTTON_GAP) / 2;
    float y = panel.bottom - BUTTON_HEIGHT;
    ui::DrawBoxButton(ui::Rect{x, y, BUTTON_WIDTH, BUTTON_HEIGHT}, "APPLY", selected && screen.button == 0);
    ui::DrawBoxButton(ui::Rect{x + BUTTON_WIDTH + BUTTON_GAP, y, BUTTON_WIDTH, BUTTON_HEIGHT}, "RESET", selected && screen.button == 1);
}

// The legend: the keyboard's while typing, else what the selected row takes.
std::vector<ui::Hint> FindHints(const Screen &screen)
{
    if (screen.typing) {
        std::vector<ui::Hint> hints = ui::GetKeyboardHints(screen.keyboard);
        hints.push_back({ui::PillGlyph("LT RT"), "CARET"});
        return hints;
    }
    std::vector<ui::Hint> hints{{ui::PillGlyph("LT RT"), "TABS"}, {ui::PillGlyph("UP DOWN"), "MOVE"}};
    if (screen.row == CountRows(screen.tab))
        hints.push_back({ui::GamepadGlyph(Button::A), "SELECT"});
    else if (screen.tab == Tab::PROFILE)
        hints.push_back({ui::GamepadGlyph(Button::A), "TYPE"});
    else
        hints.push_back({ui::PillGlyph("LEFT RIGHT"), "CHANGE"});
    hints.push_back({ui::GamepadGlyph(Button::BACK), "QUIT"});
    return hints;
}

void Draw(Screen &screen)
{
    ui::BeginFrame();
    ui::Panel panel = ui::DrawTabs(TABS_AREA, {"VIDEO", "AUDIO", "CONTROLS", "PROFILE"}, static_cast<int>(screen.tab), screen.tabs);
    if (!screen.typing)
        DrawButtons(screen, panel);
    DrawSettingRows(screen, panel);
    if (screen.savedNotice || screen.leaveQuestion) {
        ui::Dialog dialog;
        dialog.kind = screen.savedNotice ? ui::DialogKind::NOTICE : ui::DialogKind::QUESTION;
        dialog.title = screen.savedNotice ? "SETTINGS SAVED" : "EXIT WITHOUT SAVING CHANGES?";
        ui::DrawDialog(ui::GetScreenArea(), dialog);
    } else {
        ui::DrawHints(TABS_AREA.x, HINTS_Y, FindHints(screen));
    }
    ui::EndFrame();
}

}  // namespace

int main()
{
    if (!ui::Open(ui::PlainTheme()))
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Screen screen;
    while (screen.running) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                Press(screen, event.button);
        }
        Draw(screen);
    }
    ui::Close();
    return 0;
}
