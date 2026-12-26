// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Screens for tools (ui.hpp, ui::Screen): a heading, printed lines that scroll, a picture behind them, and dialogs and
// a menu over them, each drawn with the widgets.

#include <xodk/ui/ui.hpp>

#include "ui/theme_private.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <utility>

namespace xodk::ui {

namespace {

// The margin round the screen's text (a TV crops its edges), the heading's row, and the space between lines.
constexpr float SAFE_MARGIN = 32;
// The room the heading's row has over the heading's own height.
constexpr float HEADING_ROW_ROOM = 12;
constexpr float LINE_GAP = 3;

}  // namespace

Screen::Screen(std::string heading) : heading(std::move(heading)) {}

void Screen::Print(const char *format, ...)
{
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    Rect screen = GetScreenArea();
    for (const std::string &line : WrapToWidth(text, screen.w - 2 * SAFE_MARGIN))
        lines.push_back(line);
    Show();
}

void Screen::Clear()
{
    lines.clear();
}

void Screen::SetHeading(std::string newHeading)
{
    heading = std::move(newHeading);
}

void Screen::SetPicture(const graphics::canvas::Texture *newPicture)
{
    picture = newPicture;
}

void Screen::Draw() const
{
    const Theme &theme = GetTheme();
    Rect screen = GetScreenArea();
    if (picture != nullptr)
        graphics::canvas::DrawTexture(picture, screen, Colour{1, 1, 1, 1}, Blend::BLEND);
    DrawHeading(SAFE_MARGIN, SAFE_MARGIN - 8, screen.w - 2 * SAFE_MARGIN, heading);
    // The newest lines that fit, the oldest scrolled off the top.
    float top = SAFE_MARGIN + GetHeadingHeight() + HEADING_ROW_ROOM;
    float lineHeight = GetTextHeight() + LINE_GAP;
    auto fit = static_cast<size_t>(std::max(1.0f, (screen.h - SAFE_MARGIN - top) / lineHeight));
    size_t first = lines.size() > fit ? lines.size() - fit : 0;
    float y = top;
    for (size_t index = first; index < lines.size(); index++) {
        if (asWritten)
            DrawTextAsWritten(SAFE_MARGIN, y, lines[index], theme.text);
        else
            DrawProminentText(SAFE_MARGIN, y, lines[index], theme.text);
        y += lineHeight;
    }
}

void Screen::Show() const
{
    BeginFrame();
    Draw();
    EndFrame();
}

bool Screen::Ask(const Dialog &dialog) const
{
    return ui::Ask(dialog, [this] {
        Draw();
    });
}

void Screen::Notify(const Dialog &dialog) const
{
    ui::Notify(dialog, [this] {
        Draw();
    });
}

bool Screen::Wait(const Dialog &dialog, const std::function<bool(Dialog &)> &step) const
{
    return ui::Wait(dialog, step, [this] {
        Draw();
    });
}

void Screen::SetTextAsWritten(bool newAsWritten)
{
    asWritten = newAsWritten;
}

input::gamepad::Button Screen::WaitForButton(const std::vector<input::gamepad::Button> &buttons, const std::vector<Hint> &hints) const
{
    for (;;) {
        input::gamepad::ButtonEvent event;
        while (input::gamepad::NextButtonEvent(&event)) {
            if (event.pressed && !event.repeat && std::find(buttons.begin(), buttons.end(), event.button) != buttons.end())
                return event.button;
        }
        BeginFrame();
        Draw();
        if (!hints.empty()) {
            Rect screen = GetScreenArea();
            DrawHints(SAFE_MARGIN, screen.h - SAFE_MARGIN, hints);
        }
        EndFrame();
    }
}

int Screen::Choose(const std::string &title, const std::vector<std::string> &items) const
{
    const Theme &theme = GetTheme();
    MenuState menu;
    for (;;) {
        input::gamepad::ButtonEvent event;
        while (input::gamepad::NextButtonEvent(&event)) {
            if (!event.pressed)
                continue;
            MenuResult result = PressMenu(menu, static_cast<int>(items.size()), event.button);
            if (result == MenuResult::CHOSEN)
                return menu.selected;
            if (result == MenuResult::CANCELLED)
                return -1;
        }
        BeginFrame();
        Draw();
        Rect screen = GetScreenArea();
        FillRounded(screen, 0, MakeColour(0x000000, 0.55f), MakeColour(0x000000, 0.55f));
        float buttonHeight = 34;
        float menuHeight = static_cast<float>(items.size()) * buttonHeight * 1.5f;
        float top = std::max(SAFE_MARGIN + GetHeadingHeight() + HEADING_ROW_ROOM, (screen.h - menuHeight) / 2);
        DrawCentredText(screen.w / 2, top - 30, title, theme.accentPale, 2);
        DrawMenu(Rect{SAFE_MARGIN, top, screen.w - 2 * SAFE_MARGIN, menuHeight}, items, menu, buttonHeight);
        std::vector<Hint> hints{{GamepadGlyph(input::gamepad::Button::A), Translate("SELECT")},
                                {GamepadGlyph(input::gamepad::Button::B), Translate("BACK")}};
        DrawHints(SAFE_MARGIN, screen.h - SAFE_MARGIN, hints);
        EndFrame();
    }
}

}  // namespace xodk::ui
