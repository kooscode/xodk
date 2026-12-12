// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Menus and navigation (ui.hpp): directions from the D-pad or the stick, the tabs' buttons, menus of large buttons, and
// the launch animation (XODK Dash's: a flash, the line, a fade to black).

#include <xodk/ui/ui.hpp>

#include <algorithm>
#include <chrono>

namespace xodk::ui {

namespace {

using input::gamepad::Button;

}  // namespace

Direction GetDirection(Button button)
{
    switch (button) {
    case Button::DPAD_UP:
    case Button::LEFT_STICK_UP:
        return Direction::UP;
    case Button::DPAD_DOWN:
    case Button::LEFT_STICK_DOWN:
        return Direction::DOWN;
    case Button::DPAD_LEFT:
    case Button::LEFT_STICK_LEFT:
        return Direction::LEFT;
    case Button::DPAD_RIGHT:
    case Button::LEFT_STICK_RIGHT:
        return Direction::RIGHT;
    default:
        break;
    }
    return Direction::NONE;
}

int PressTabs(int selected, int count, Button button)
{
    if (count <= 0)
        return selected;
    if (button == Button::LEFT_TRIGGER)
        return (selected + count - 1) % count;
    if (button == Button::RIGHT_TRIGGER)
        return (selected + 1) % count;
    return selected;
}

Hint GetTabsHint()
{
    return Hint{PillGlyph("LT RT"), "TABS"};
}

MenuResult PressMenu(MenuState &menu, int count, Button button, bool repeat)
{
    if (count <= 0)
        return MenuResult::NONE;
    Direction direction = GetDirection(button);
    if (direction == Direction::UP || direction == Direction::DOWN) {
        int step = direction == Direction::UP ? -1 : 1;
        int next = menu.selected + step;
        // A held direction stops at the ends; a fresh press wraps round.
        if (next < 0 || next >= count) {
            if (repeat)
                return MenuResult::NONE;
            next = (next + count) % count;
        }
        menu.selected = next;
        return MenuResult::MOVED;
    }
    if (button == Button::A) {
        menu.selected = std::clamp(menu.selected, 0, count - 1);
        return MenuResult::CHOSEN;
    }
    return button == Button::B ? MenuResult::CANCELLED : MenuResult::NONE;
}

void DrawMenu(const Rect &area, const std::vector<std::string> &items, const MenuState &menu, float buttonHeight)
{
    float gap = buttonHeight / 2;
    auto count = static_cast<float>(items.size());
    float height = count * buttonHeight + std::max(0.0f, count - 1) * gap;
    float width = std::min(area.w, 400.0f);
    float x = area.x + (area.w - width) / 2;
    float y = area.y + std::max(0.0f, (area.h - height) / 2);
    // The theme's menu size (3 at 720p, 2 at 480p unless the theme says), smaller where the button is not tall enough;
    // DrawBoxButton makes a label smaller still where the button is too narrow for it.
    const Theme &theme = GetTheme();
    float wanted = theme.menuTextScale > 0 ? theme.menuTextScale : graphics::canvas::GetOutputHeight() > 480 ? 3.0f : 2.0f;
    float scale = std::clamp((buttonHeight - 16) / GetTextHeight(), 1.0f, wanted);
    // One size for every label: the largest the widest label fits at (DrawBoxButton's room for a menu button).
    float room = width - 16 - 36;
    for (const std::string &item : items) {
        float itemWidth = MeasureText(item);
        if (itemWidth > 0)
            scale = std::max(1.0f, std::min(scale, room / itemWidth));
    }
    for (int index = 0; index < static_cast<int>(items.size()); index++) {
        DrawBoxButton(Rect{x, y, width, buttonHeight}, items[static_cast<size_t>(index)], index == menu.selected, BoxButtonOptions{scale, true});
        y += buttonHeight + gap;
    }
}

void PlayLaunch(const std::string &text, const DrawBehind &behind, float seconds)
{
    const Theme &theme = GetTheme();
    float start = -1;
    for (;;) {
        BeginFrame();
        if (start < 0)
            start = GetTime();
        float since = GetTime() - start;
        if (behind)
            behind();
        Rect screen = GetScreenArea();
        FillDown(screen, FadeColour(theme.accentPale, std::max(0.0f, 0.6f - since * 3)), FadeColour(theme.accent, std::max(0.0f, 0.4f - since * 2)),
                 Blend::ADD);
        float dark = SmoothStep(since / seconds);
        FillDown(screen, MakeColour(0, dark), MakeColour(0, dark));
        float scale = MeasureText(text, 2) > screen.w - 40 ? 1.0f : 2.0f;
        DrawShadowedText((screen.w - MeasureText(text, scale)) / 2, screen.h / 2 - 8, text, FadeColour(theme.accentLight, SmoothStep(since / 0.2f)), scale);
        EndFrame();
        if (since >= seconds)
            return;
    }
}

}  // namespace xodk::ui
