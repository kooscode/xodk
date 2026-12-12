// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ui_menu: a title's start screen made with XODK's widgets (<xodk/ui/ui.hpp>): the title's name in large glowing text, a
// column of large box buttons (START, OPTIONS, CREDITS, QUIT), a toast naming the button chosen, and a question before
// quitting. The plain theme with an orange accent shows how a title makes its own look by changing the theme. Drawn on
// the canvas, read with gamepad button events; no SDL and no OpenGL.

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

// The menu's buttons, top to bottom, and where the column of them goes.
const std::vector<std::string> BUTTONS = {"START", "OPTIONS", "CREDITS", "QUIT"};
constexpr int QUIT = 3;
constexpr float BUTTON_WIDTH = 280;
constexpr float BUTTON_HEIGHT = 44;
constexpr float BUTTON_STEP = 56;
constexpr float BUTTONS_Y = 170;


// What the menu shows: the selected button, whether the quit question is up, the toast.
struct Menu {
    int selected = 0;
    bool asking = false;
    ui::Toast toast;
    bool running = true;
};

// The plain theme with its accent in five shades of orange.
ui::Theme OrangeTheme()
{
    ui::Theme theme = ui::PlainTheme();
    theme.accent = ui::MakeColour(0xE0702F);
    theme.accentLight = ui::MakeColour(0xF5B27A);
    theme.accentPale = ui::MakeColour(0xFFF0E4);
    theme.accentDark = ui::MakeColour(0x7A3510);
    theme.accentDeep = ui::MakeColour(0x2A1005);
    theme.backgroundTop = ui::MakeColour(0x140C08);
    theme.backgroundBottom = ui::MakeColour(0x050302);
    return theme;
}

void Press(Menu &menu, Button button)
{
    // While the question is up, only A (quit) and B (stay) count.
    if (menu.asking) {
        if (button == Button::A)
            menu.running = false;
        else if (button == Button::B)
            menu.asking = false;
        return;
    }
    int last = static_cast<int>(BUTTONS.size()) - 1;
    if (button == Button::DPAD_UP || button == Button::LEFT_STICK_UP)
        menu.selected = std::max(0, menu.selected - 1);
    else if (button == Button::DPAD_DOWN || button == Button::LEFT_STICK_DOWN)
        menu.selected = std::min(last, menu.selected + 1);
    else if (button == Button::A && menu.selected == QUIT)
        menu.asking = true;
    else if (button == Button::A)
        ui::ShowToast(menu.toast, BUTTONS[static_cast<size_t>(menu.selected)]);
}

void Draw(const Menu &menu)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::BeginFrame();
    const std::string name = "UI MENU";
    ui::DrawGlowingText((WIDTH - ui::MeasureText(name, 5)) / 2, 64, name, theme.accentPale, theme.accent, 5);
    float buttonX = (WIDTH - BUTTON_WIDTH) / 2;
    for (int index = 0; index < static_cast<int>(BUTTONS.size()); index++) {
        bool lit = index == menu.selected;
        ui::Rect button{buttonX, BUTTONS_Y + static_cast<float>(index) * BUTTON_STEP, BUTTON_WIDTH, BUTTON_HEIGHT};
        ui::DrawBoxButton(button, BUTTONS[static_cast<size_t>(index)], lit, ui::BoxButtonOptions{3, lit});
    }
    ui::DrawToast(menu.toast, WIDTH / 2, BUTTONS_Y + static_cast<float>(BUTTONS.size()) * BUTTON_STEP + 8);
    if (menu.asking) {
        ui::Dialog dialog;
        dialog.kind = ui::DialogKind::QUESTION;
        dialog.title = "QUIT?";
        ui::DrawDialog(ui::GetScreenArea(), dialog);
    } else {
        std::vector<ui::Hint> hints{{ui::PillGlyph("UP DOWN"), "MOVE"}, {ui::GamepadGlyph(Button::A), "SELECT"}};
        ui::DrawHints((WIDTH - ui::MeasureHints(hints)) / 2, HINTS_Y, hints);
    }
    ui::EndFrame();
}

}  // namespace

int main()
{
    if (!ui::Open(OrangeTheme()))
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Menu menu;
    while (menu.running) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                Press(menu, event.button);
        }
        Draw(menu);
    }
    ui::Close();
    return 0;
}
