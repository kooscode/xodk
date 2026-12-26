// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ui_fonts: a TrueType font (Orbitron, assets/orbitron.ttf, OFL-1.1) loaded at three sizes with canvas::LoadFontFile and
// drawn beside the canvas's two built-in fonts; A switches every widget between Orbitron and Modern DOS through the
// theme's font, so the tabs, buttons, list, status block, hints and dialog take the loaded font without any other
// change.

#include <optional>
#include <string>
#include <vector>
#include <xodk.hpp>

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace ui = xodk::ui;
using gamepad::Button;

constexpr const char *FONT_PATH = "D:\\assets\\orbitron.ttf";

// Orbitron at the sizes the screen uses, in canvas units: the widgets' text, the fonts panel's sample, the title.
constexpr float BODY_SIZE = 12;
constexpr float LARGE_SIZE = 24;
constexpr float TITLE_SIZE = 40;

struct Fonts {
    ui::Font body;
    ui::Font large;
    ui::Font title;
};

// What the sample shows: the widgets' font, the tab, the list's selection, whether the dialog is up.
struct Showcase {
    bool loadedFont = true;
    int tab = 0;
    int selected = 0;
    bool asking = false;
    ui::TabsState tabs;
    ui::ListState list;
};

const std::vector<std::string> LEVELS = {"Level 1", "Level 2", "Level 3", "Level 4", "Level 5"};

// The theme: a violet accent, in Orbitron or in Modern DOS.
ui::Theme MakeTheme(const Fonts &fonts, bool loadedFont)
{
    ui::Theme theme = ui::PlainTheme();
    theme.accent = ui::MakeColour(0xA46CF0);
    theme.accentLight = ui::MakeColour(0xD2B6FA);
    theme.accentPale = ui::MakeColour(0xF4ECFF);
    theme.accentDark = ui::MakeColour(0x4A2486);
    theme.accentDeep = ui::MakeColour(0x1A0A33);
    theme.textOnAccent = ui::MakeColour(0x12061F);
    theme.backgroundTop = ui::MakeColour(0x120A1E);
    theme.backgroundBottom = ui::MakeColour(0x040208);
    theme.font = loadedFont ? fonts.body : ui::Font::MODERN_DOS_8X8;
    return theme;
}

void Press(Showcase &showcase, const Fonts &fonts, Button button)
{
    if (showcase.asking) {
        if (button == Button::A || button == Button::B)
            showcase.asking = false;
        return;
    }
    if (button == Button::A) {
        showcase.loadedFont = !showcase.loadedFont;
        ui::SetTheme(MakeTheme(fonts, showcase.loadedFont));
    } else if (button == Button::Y) {
        showcase.asking = true;
    } else if (button == Button::LEFT_TRIGGER || button == Button::RIGHT_TRIGGER) {
        showcase.tab = 1 - showcase.tab;
    } else if (button == Button::DPAD_UP) {
        showcase.selected = (showcase.selected + static_cast<int>(LEVELS.size()) - 1) % static_cast<int>(LEVELS.size());
    } else if (button == Button::DPAD_DOWN) {
        showcase.selected = (showcase.selected + 1) % static_cast<int>(LEVELS.size());
    }
}

// The fonts panel: each font's name drawn in that font, and a status block in the theme's font, whose lamp and lines
// are placed by the font's height.
void DrawFontsPanel(const Fonts &fonts, bool loadedFont)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(ui::Rect{20, 110, 300, 318});
    ui::DrawPanelHeading(panel, "FONTS");
    struct Sample {
        ui::Font font;
        std::string name;
    };
    for (const Sample &sample : {Sample{ui::Font::MODERN_DOS_8X8, "MODERN DOS 8X8"}, Sample{ui::Font::MODERN_DOS_8X16, "MODERN DOS 8X16"},
                                 Sample{fonts.body, "Orbitron 12"}, Sample{fonts.large, "Orbitron 24"}}) {
        ui::DrawTextInFont(panel.x, panel.y, sample.name, theme.text, 1, sample.font);
        panel.y += canvas::GetFontHeight(sample.font) + 14;
    }
    ui::DrawPanelDivider(panel);
    ui::DrawTextInFont(panel.x, panel.y, "0123456789", theme.accentLight, 1, fonts.large);
    panel.y += canvas::GetFontHeight(fonts.large) + 10;
    // The lines hold their words as strings: made once, not every frame.
    static const std::vector<ui::StatusLine> loaded{{"Orbitron 12", theme.text}};
    static const std::vector<ui::StatusLine> builtIn{{"MODERN DOS 8X8", theme.text}};
    static_cast<void>(ui::DrawStatus(panel.x, panel.y, panel.width, "THEME FONT", ui::Lamp::ON, loadedFont ? loaded : builtIn));
}

void DrawWidgets(Showcase &showcase)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawTabs(ui::Rect{336, 110, ui::GetScreenArea().w - 356, 318}, {"MENU", "LEVELS"}, showcase.tab, showcase.tabs);
    if (showcase.tab == 0) {
        float y = panel.y + 16;
        for (const char *label : {"START", "OPTIONS", "QUIT"}) {
            ui::DrawBoxButton(ui::Rect{panel.x + 20, y, panel.width - 40, 40}, label, std::string(label) == "START");
            y += 54;
        }
        return;
    }
    ui::ListView list = ui::BeginList(ui::Rect{panel.x + 8, panel.y + 4, panel.width - 8, panel.bottom - panel.y - 8}, static_cast<int>(LEVELS.size()), 30,
                                      showcase.selected, showcase.list);
    for (int index = 0; index < static_cast<int>(LEVELS.size()); index++) {
        if (!ui::IsRowVisible(list, index))
            continue;
        ui::Rect row = ui::ListRow(list, index);
        bool selected = index == showcase.selected;
        ui::DrawText(row.x + 12, row.y + (row.h - ui::GetTextHeight()) / 2, LEVELS[static_cast<size_t>(index)], selected ? theme.accentPale : theme.text);
    }
    ui::EndList(list);
}

void Draw(Showcase &showcase, const Fonts &fonts)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::BeginFrame();
    ui::Rect screen = ui::GetScreenArea();
    std::string title = "XODK FONTS";
    ui::DrawTextInFont((screen.w - canvas::MeasureText(title.c_str(), fonts.title)) / 2, 34, title, theme.accentPale, 1, fonts.title);
    DrawFontsPanel(fonts, showcase.loadedFont);
    DrawWidgets(showcase);
    std::vector<ui::Hint> hints{{ui::GamepadGlyph(Button::A), showcase.loadedFont ? "MODERN DOS" : "ORBITRON"},
                                {ui::GamepadGlyph(Button::Y), "DIALOG"},
                                {ui::PillGlyph("LT RT"), "TABS"},
                                {ui::GamepadGlyph(Button::BACK), "QUIT"}};
    ui::DrawHints(30, screen.h - 32, hints);
    if (showcase.asking) {
        ui::Dialog dialog;
        dialog.kind = ui::DialogKind::NOTICE;
        dialog.title = showcase.loadedFont ? "Orbitron" : "MODERN DOS";
        ui::DrawDialog(screen, dialog);
    }
    ui::EndFrame();
}

}  // namespace

int main()
{
    if (!ui::Open())
        return 1;
    std::optional<ui::Font> body = canvas::LoadFontFile(FONT_PATH, BODY_SIZE);
    std::optional<ui::Font> large = canvas::LoadFontFile(FONT_PATH, LARGE_SIZE);
    std::optional<ui::Font> title = canvas::LoadFontFile(FONT_PATH, TITLE_SIZE);
    if (!body || !large || !title) {
        ui::Dialog failed;
        failed.title = "THE FONT DID NOT LOAD";
        failed.detail = FONT_PATH;
        ui::Notify(failed);
        ui::Close();
        return 1;
    }
    Fonts fonts{*body, *large, *title};
    ui::SetTheme(MakeTheme(fonts, true));
    Showcase showcase;
    for (bool running = true; running;) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed && event.button == Button::BACK && !showcase.asking)
                running = false;
            else if (event.pressed)
                Press(showcase, fonts, event.button);
        }
        Draw(showcase, fonts);
    }
    ui::Close();
    return 0;
}
