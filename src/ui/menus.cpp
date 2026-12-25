// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Menus and navigation (ui.hpp): directions from the D-pad or the stick, the tabs' buttons, menus of large buttons, and
// the launch animation (XODK Dash's: a flash, the line, a fade to black).

#include "ui/theme_private.h"
#include <xodk/ui/ui.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>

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

// --- Directional focus

// How a target lies from the focused rectangle for a move: whether its centre is that way, past the focused one's edge
// (a control a little higher in the same row is not above it), the gap from the focused
// one's leading edge to its near edge (0 when they overlap), the gap between their spans across the move (0 when they
// overlap: it is in line) and how far apart their centres are across it.
struct FocusPlacement {
    bool ahead;
    float gapAlong;
    float gapAcross;
    float centresAcross;
};

FocusPlacement PlaceTarget(const Rect &from, const Rect &target, Direction direction)
{
    bool vertical = direction == Direction::UP || direction == Direction::DOWN;
    bool forward = direction == Direction::DOWN || direction == Direction::RIGHT;
    // Along and across in the move's own terms: start and size on each axis.
    float fromStart = vertical ? from.y : from.x;
    float fromSize = vertical ? from.h : from.w;
    float targetStart = vertical ? target.y : target.x;
    float targetSize = vertical ? target.h : target.w;
    float fromAcross = vertical ? from.x : from.y;
    float fromAcrossSize = vertical ? from.w : from.h;
    float targetAcross = vertical ? target.x : target.y;
    float targetAcrossSize = vertical ? target.w : target.h;
    float targetCentre = targetStart + targetSize / 2;
    bool ahead = forward ? targetCentre > fromStart + fromSize : targetCentre < fromStart;
    float gapAlong = forward ? targetStart - (fromStart + fromSize) : fromStart - (targetStart + targetSize);
    float gapAcross = std::max(targetAcross - (fromAcross + fromAcrossSize), fromAcross - (targetAcross + targetAcrossSize));
    float centresAcross = targetAcross + targetAcrossSize / 2 - (fromAcross + fromAcrossSize / 2);
    return FocusPlacement{ahead, std::max(gapAlong, 0.0f), std::max(gapAcross, 0.0f), std::fabs(centresAcross)};
}

int FindFocus(std::span<const Rect> targets, int focused, Direction direction)
{
    if (focused < 0 || focused >= static_cast<int>(targets.size()) || direction == Direction::NONE)
        return focused;
    const Rect &from = targets[static_cast<size_t>(focused)];
    bool vertical = direction == Direction::UP || direction == Direction::DOWN;
    // Up and down go to the nearest row that way (targets whose near edges lie within half the focused one's height of
    // the nearest), never past it to a control better in line further on; left and right stay in the focused one's row.
    float nearestGap = -1;
    for (size_t index = 0; index < targets.size(); index++) {
        if (static_cast<int>(index) == focused)
            continue;
        FocusPlacement placed = PlaceTarget(from, targets[index], direction);
        bool counts = placed.ahead && (vertical || placed.gapAcross == 0);
        if (counts && (nearestGap < 0 || placed.gapAlong < nearestGap))
            nearestGap = placed.gapAlong;
    }
    float rowReach = nearestGap + (vertical ? from.h : from.w) / 2;
    int best = focused;
    FocusPlacement bestPlaced{};
    for (size_t index = 0; index < targets.size(); index++) {
        if (static_cast<int>(index) == focused)
            continue;
        FocusPlacement placed = PlaceTarget(from, targets[index], direction);
        if (!placed.ahead)
            continue;
        bool better;
        if (nearestGap >= 0) {
            // In the row (vertical) or in line (across): the most in line, then the nearest.
            bool inRow = vertical ? placed.gapAlong <= rowReach : placed.gapAcross == 0;
            if (!inRow)
                continue;
            float distance = placed.gapAlong + placed.centresAcross;
            float bestDistance = bestPlaced.gapAlong + bestPlaced.centresAcross;
            better = best == focused || placed.gapAcross < bestPlaced.gapAcross || (placed.gapAcross == bestPlaced.gapAcross && distance < bestDistance);
        } else {
            // Nothing in line across: the nearest that way, along first, across at twice the cost.
            better = best == focused || placed.gapAlong + 2 * placed.centresAcross < bestPlaced.gapAlong + 2 * bestPlaced.centresAcross;
        }
        if (better) {
            best = static_cast<int>(index);
            bestPlaced = placed;
        }
    }
    return best;
}

int PressFocus(std::span<const Rect> targets, int focused, Button button)
{
    return FindFocus(targets, focused, GetDirection(button));
}

void DrawFocusRing(const Rect &rect, float radius)
{
    const Theme &theme = GetTheme();
    float pulse = 0.6f + 0.4f * std::sin(GetTime() * 4);
    Rect ring{rect.x - 3, rect.y - 3, rect.w + 6, rect.h + 6};
    DrawGlow(ring, radius + 3, FadeColour(theme.accent, 0.3f * pulse), 6);
    StrokeRounded(ring, radius + 3, 2, FadeColour(theme.accentPale, pulse));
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
    return Hint{PillGlyph("LT RT"), Translate("TABS")};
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

namespace {

// The body of DrawMenu for a vector of strings and a list of words alike.
template <typename Words>
void DrawMenuOf(const Rect &area, const Words &items, const MenuState &menu, float buttonHeight)
{
    float gap = buttonHeight / 2;
    auto count = static_cast<float>(items.size());
    float height = count * buttonHeight + std::max(0.0f, count - 1) * gap;
    float width = std::min(area.w, 400.0f);
    float x = area.x + (area.w - width) / 2;
    float y = area.y + std::max(0.0f, (area.h - height) / 2);
    // The theme's menu size (3 at 720p, 2 at 480p unless the theme says), smaller where the button is not tall enough;
    // DrawBoxButton makes a label smaller still where the button is too narrow for it.
    // In the menu's own font where the theme has one, else as any box button.
    const Theme &theme = GetTheme();
    RoleFontScope font(theme.ownMenuFont || theme.ownButtonFont, theme.ownMenuFont ? theme.menuFont : theme.buttonFont);
    float wanted = theme.menuTextScale > 0 ? theme.menuTextScale : graphics::canvas::GetOutputHeight() > 480 ? 3.0f : 2.0f;
    float scale = std::clamp((buttonHeight - 16) / GetTextHeight(), 1.0f, wanted);
    // One size for every label: the largest the widest label fits at (DrawBoxButton's room for a menu button).
    float room = width - 16 - (theme.hideMenuChevron ? 0 : 36);
    for (std::string_view item : items) {
        float itemWidth = MeasureText(item);
        if (itemWidth > 0)
            scale = std::max(1.0f, std::min(scale, room / itemWidth));
    }
    for (int index = 0; index < static_cast<int>(items.size()); index++) {
        DrawBoxButtonInThemeFont(Rect{x, y, width, buttonHeight}, items[static_cast<size_t>(index)], index == menu.selected, BoxButtonOptions{scale, true});
        y += buttonHeight + gap;
    }
}

}  // namespace

void DrawMenu(const Rect &area, const std::vector<std::string> &items, const MenuState &menu, float buttonHeight)
{
    return DrawMenuOf(area, items, menu, buttonHeight);
}

void DrawMenu(const Rect &area, std::initializer_list<std::string_view> items, const MenuState &menu, float buttonHeight)
{
    return DrawMenuOf(area, std::span<const std::string_view>(items.begin(), items.size()), menu, buttonHeight);
}

void PlayLaunch(const std::string &text, const DrawBehind &behind, float seconds)
{
    PlayLaunch(text, std::string(), behind, seconds);
}

void PlayLaunch(const std::string &text, const std::string &detail, const DrawBehind &behind, float seconds)
{
    const Theme &theme = GetTheme();
    // The detail wrapped once, not every frame of the animation.
    const std::vector<std::string> detailLines = WrapToWidth(detail, GetScreenArea().w - 40);
    float start = -1;
    for (;;) {
        BeginFrame();
        if (start < 0)
            start = GetTime();
        float since = GetTime() - start;
        if (behind)
            behind();
        Rect screen = GetScreenArea();
        Colour flash = FadeColour(theme.accentPale, std::max(0.0f, 0.6f - since * 3));
        FillDown(screen, flash, ShadeTo(flash, FadeColour(theme.accent, std::max(0.0f, 0.4f - since * 2))), Blend::ADD);
        float dark = SmoothStep(since / seconds);
        FillDown(screen, MakeColour(0, dark), MakeColour(0, dark));
        float scale = MeasureText(text, 2) > screen.w - 40 ? 1.0f : 2.0f;
        float shown = SmoothStep(since / 0.2f);
        // The text starts where a line at scale 2 centred on the screen starts, in any font.
        float textY = screen.h / 2 - GetTextHeight(2) / 2;
        DrawProminentText((screen.w - MeasureText(text, scale)) / 2, textY, text, FadeColour(theme.accentLight, shown), scale);
        // The detail under it, wrapped, as long as the text stands.
        float y = textY + GetTextHeight(scale) + 10;
        for (const std::string &line : detailLines) {
            DrawProminentText((screen.w - MeasureText(line)) / 2, y, line, FadeColour(theme.dimText, shown));
            y += GetTextHeight() + 4;
        }
        EndFrame();
        if (since >= seconds)
            return;
    }
}

}  // namespace xodk::ui
