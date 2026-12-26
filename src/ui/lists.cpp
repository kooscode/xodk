// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Lists that scroll to their selection, their selection bar and scrollbar, and trees (ui.hpp).

#include <xodk/ui/ui.hpp>

#include "ui/scratch_text.h"
#include "ui/theme_private.h"

#include <algorithm>
#include <cmath>

namespace xodk::ui {

namespace canvas = graphics::canvas;

namespace {

// How far each level of a tree is indented, and where a row's icon and label start after its arrow.
constexpr float TREE_INDENT = 18;
constexpr float TREE_ICON_X = 13;
constexpr float TREE_LABEL_X = 32;
// The room left of a list's rows for the selection bar's chevron, and the scrollbar's width.
constexpr float SCROLLBAR_WIDTH = 4;

// Draws one tree row in row.
void DrawTreeNode(const TreeNode &node, const Rect &row, bool selected, float selectedSince)
{
    const Theme &theme = GetTheme();
    float nodeX = row.x + TREE_INDENT * static_cast<float>(node.depth);
    float middle = row.y + row.h / 2;
    float textHeight = GetTextHeight();
    float infoWidth = MeasureText(node.info);
    float textX = nodeX + TREE_LABEL_X;
    float room = row.x + row.w - infoWidth - 12 - textX;
    if (node.expandable)
        DrawTreeArrow(nodeX + 5, middle, node.open, FadeColour(theme.accentLight, selected ? 1.0f : 0.7f));
    Colour iconColour = node.highlighted ? theme.accent : node.depth == 0 ? theme.accentLight : FadeColour(theme.accentLight, 0.7f);
    if (node.icon == TreeIcon::FOLDER)
        DrawFolderIcon(nodeX + TREE_ICON_X, middle - 6, selected ? theme.accentPale : iconColour);
    else if (node.icon == TreeIcon::FILE)
        DrawFileIcon(nodeX + TREE_ICON_X + 3, middle - 6, selected ? theme.accentPale : iconColour);
    bool large = node.labelScale > 1;
    if (large) {
        // A large label is the theme's font stretched, or the theme's treeLabelFont at scale 1 (a loaded font stretched is soft).
        RoleFontScope font(theme.ownTreeLabelFont, theme.treeLabelFont);
        float scale = theme.ownTreeLabelFont ? 1.0f : node.labelScale;
        float labelY = middle - GetTextHeight(scale) / 2;
        float labelWidth = MeasureText(node.label, scale);
        if (selected && labelWidth > room) {
            ClipScope clip(Rect{textX, row.y, room, row.h});
            DrawProminentText(textX - FindMarqueeOffset(labelWidth - room, GetTime() - selectedSince), labelY, node.label, theme.accentPale, scale);
        } else {
            static std::string shortened;
            DrawProminentText(textX, labelY, ShortenInto(node.label, room, scale, shortened), selected ? theme.accentPale : theme.text, scale);
        }
    } else {
        float labelY = middle - textHeight / 2;
        // The label, then its detail (dim) and its note (in the warning colour), as far as they fit.
        Colour labelColour = selected ? theme.accentPale : node.icon == TreeIcon::FILE ? theme.text : theme.accentLight;
        // The pieces, kept between frames so a steady tree allocates nothing.
        static std::string labelScratch;
        static std::string detailText;
        static std::string detailScratch;
        float after = node.note.empty() ? 0 : MeasureText(" ") + MeasureText(node.note);
        std::string_view label = ShortenInto(node.label, room - after, 1, labelScratch);
        DrawText(textX, labelY, label, labelColour);
        float x = textX + MeasureText(label);
        if (!node.detail.empty() && x < row.x + row.w - infoWidth - 40) {
            detailText.assign(" ");
            detailText.append(node.detail);
            std::string_view detail = ShortenInto(detailText, row.x + row.w - infoWidth - 12 - x - after, 1, detailScratch);
            DrawText(x, labelY, detail, selected ? theme.accentLight : theme.dimText);
            x += MeasureText(detail);
        }
        if (!node.note.empty())
            DrawText(x + 8, labelY, node.note, theme.warning);
    }
    if (!node.info.empty())
        DrawText(row.x + row.w - infoWidth, middle - textHeight / 2, node.info,
                 node.infoInAccent ? FadeColour(theme.accent, selected ? 1.0f : 0.7f) : theme.dimText);
}

}  // namespace

// --- Lists

void DrawSelectionBar(const Rect &row)
{
    const Theme &theme = GetTheme();
    if (DrawThemeSurface(row, 0, Surface::SELECTION_BAR, SurfaceState::LIT))
        return;
    // The band pulses around three quarters of its strength and the chevron bobs 2 units each way; a still selection
    // is drawn at the middle of both. The band fades to the right and its edge shades down; with flatShading each is
    // one colour.
    float t = GetTime();
    float pulse = theme.stillSelection ? 0.75f : 0.75f + 0.25f * std::sin(t * 4);
    Colour band = FadeColour(theme.accent, 0.38f * pulse);
    FillAcross(row, band, ShadeTo(band, FadeColour(theme.accent, 0.04f)), Blend::ADD);
    FillDown(Rect{row.x, row.y, 3, row.h}, theme.accentPale, ShadeTo(theme.accentPale, theme.accent));
    if (theme.hideSelectionChevron)
        return;
    float bob = theme.stillSelection ? 0.0f : 2 * std::sin(t * 6);
    float inset = std::min(7.0f, row.h / 3);
    FillPolygon({{row.x - 9 + bob, row.y + inset}, {row.x - 3 + bob, row.y + row.h / 2}, {row.x - 9 + bob, row.y + row.h - inset}}, theme.accentLight,
                theme.accentLight);
}

namespace {

// Where row index starts from the list's first row, and its height.
float RowOffset(const ListView &list, int index)
{
    if (list.rowHeights == nullptr)
        return list.rowHeight * static_cast<float>(index);
    float offset = 0;
    for (int row = 0; row < index && row < list.rowCount; row++)
        offset += list.rowHeights[row];
    return offset;
}

float RowHeight(const ListView &list, int index)
{
    return list.rowHeights != nullptr && index >= 0 && index < list.rowCount ? list.rowHeights[index] : list.rowHeight;
}

}  // namespace

void DrawSelectionBar(const Rect &row, ListState &state)
{
    state.barY = Approach(state.barY, row.y);
    DrawSelectionBar(Rect{row.x, state.barY, row.w, row.h});
}

namespace {

// Scrolls list to keep selected in view, clips to its area and draws the selection bar (with selectionBar).
ListView StartList(ListView list, int selected, ListState &state, bool selectionBar)
{
    const Rect &area = list.area;
    list.contentHeight = RowOffset(list, list.rowCount);
    if (selected != state.selected) {
        state.selected = selected;
        state.selectedSince = GetTime();
    }
    if (selected >= 0 && selected < list.rowCount) {
        float selectedTop = RowOffset(list, selected);
        float wanted = std::clamp(selectedTop - area.h / 2 + RowHeight(list, selected), 0.0f, std::max(0.0f, list.contentHeight - area.h));
        state.scroll = Approach(state.scroll, wanted, 0.25f);
    } else {
        state.scroll = std::clamp(state.scroll, 0.0f, std::max(0.0f, list.contentHeight - area.h));
    }
    list.top = area.y - state.scroll;
    // The area (with room left of it for the selection bar's chevron), inside the clip set before, which EndList puts back.
    SavedClip saved = BeginClip(Rect{area.x - 12, area.y, area.w + 12, area.h});
    list.hadClip = saved.hadClip;
    list.outerClip = saved.before;
    if (selectionBar && selected >= 0 && selected < list.rowCount) {
        float targetY = list.top + RowOffset(list, selected);
        state.barY = Approach(state.barY, targetY);
        float barWidth = list.contentHeight > area.h ? area.w - SCROLLBAR_WIDTH - 6 : area.w;
        DrawSelectionBar(Rect{area.x, state.barY, barWidth, RowHeight(list, selected)});
    }
    return list;
}

}  // namespace

ListView BeginList(const Rect &area, int rowCount, float rowHeight, int selected, ListState &state, bool selectionBar)
{
    return StartList(ListView{area, rowHeight, std::max(rowCount, 0), area.y, 0, nullptr, false, {}}, selected, state, selectionBar);
}

ListView BeginList(const Rect &area, std::span<const float> rowHeights, int selected, ListState &state, bool selectionBar)
{
    return StartList(ListView{area, 0, static_cast<int>(rowHeights.size()), area.y, 0, rowHeights.data(), false, {}}, selected, state, selectionBar);
}

int StepSelection(const std::vector<bool> &selectable, int selected, int step, bool wrap)
{
    int count = static_cast<int>(selectable.size());
    if (count == 0 || step == 0)
        return selected;
    int direction = step > 0 ? 1 : -1;
    int row = selected;
    for (int moved = 0; moved < std::abs(step); moved++) {
        int next = row;
        for (int tried = 0; tried < count; tried++) {
            next += direction;
            if (next < 0 || next >= count) {
                if (!wrap)
                    break;
                next = (next + count) % count;
            }
            if (selectable[static_cast<size_t>(next)]) {
                row = next;
                break;
            }
        }
    }
    if (row >= 0 && row < count && selectable[static_cast<size_t>(row)])
        return row;
    // The selection was on no selectable row: the first one.
    for (int index = 0; index < count; index++) {
        if (selectable[static_cast<size_t>(index)])
            return index;
    }
    return -1;
}

Rect ListRow(const ListView &list, int index)
{
    float width = list.contentHeight > list.area.h ? list.area.w - SCROLLBAR_WIDTH - 6 : list.area.w;
    return Rect{list.area.x, list.top + RowOffset(list, index), width, RowHeight(list, index)};
}

bool IsRowVisible(const ListView &list, int index)
{
    float y = list.top + RowOffset(list, index);
    return index >= 0 && index < list.rowCount && y > list.area.y - RowHeight(list, index) && y < list.area.y + list.area.h;
}

void EndList(const ListView &list)
{
    canvas::SetClip(list.hadClip ? &list.outerClip : nullptr);
    if (list.contentHeight > list.area.h) {
        float scroll = list.area.y - list.top;
        DrawScrollbar(Rect{list.area.x + list.area.w - SCROLLBAR_WIDTH, list.area.y, SCROLLBAR_WIDTH, list.area.h}, list.contentHeight, list.area.h, scroll);
    }
}

// --- Scroll views

ScrollView BeginScroll(const Rect &area, float contentHeight, ScrollState &state)
{
    float most = std::max(0.0f, contentHeight - area.h);
    state.target = std::clamp(state.target, 0.0f, most);
    state.scroll = std::clamp(Approach(state.scroll, state.target), 0.0f, most);
    float width = contentHeight > area.h ? area.w - SCROLLBAR_WIDTH - 6 : area.w;
    ScrollView view{area, Rect{area.x, area.y, width, contentHeight}, canvas::GetOffset(), false, {}, state.scroll};
    SavedClip saved = BeginClip(area);
    view.hadClip = saved.hadClip;
    view.outerClip = saved.before;
    canvas::SetOffset(view.offsetBefore.x, view.offsetBefore.y - state.scroll);
    return view;
}

void EndScroll(const ScrollView &view)
{
    canvas::SetOffset(view.offsetBefore.x, view.offsetBefore.y);
    EndClip(SavedClip{view.hadClip, view.outerClip});
    Rect track{view.area.x + view.area.w - SCROLLBAR_WIDTH, view.area.y, SCROLLBAR_WIDTH, view.area.h};
    DrawScrollbar(track, view.content.h, view.area.h, view.scroll);
}

void ScrollBy(ScrollState &state, float units)
{
    state.target += units;
}

void ScrollToShow(ScrollState &state, float top, float height, float visible)
{
    if (top < state.target)
        state.target = top;
    else if (top + height > state.target + visible)
        state.target = top + height - visible;
}

bool PressScroll(ScrollState &state, input::gamepad::Button button, float step, float page)
{
    using input::gamepad::Button;
    if (button == Button::DPAD_UP || button == Button::LEFT_STICK_UP)
        ScrollBy(state, -step);
    else if (button == Button::DPAD_DOWN || button == Button::LEFT_STICK_DOWN)
        ScrollBy(state, step);
    else if (button == Button::LEFT_TRIGGER)
        ScrollBy(state, -page);
    else if (button == Button::RIGHT_TRIGGER)
        ScrollBy(state, page);
    else
        return false;
    return true;
}

void DrawScrollbar(const Rect &track, float contentHeight, float visible, float scroll)
{
    const Theme &theme = GetTheme();
    if (contentHeight <= visible)
        return;
    float thumbHeight = std::max(16.0f, track.h * visible / contentHeight);
    float thumbY = track.y + (track.h - thumbHeight) * std::clamp(scroll / (contentHeight - visible), 0.0f, 1.0f);
    FillRounded(track, track.w / 2, theme.track, theme.track);
    FillRounded(Rect{track.x, thumbY, track.w, thumbHeight}, track.w / 2, ShadeTo(theme.accent, theme.accentLight), theme.accent);
}

// --- Trees

void DrawTreeArrow(float centreX, float centreY, bool open, Colour colour)
{
    if (open)
        FillPolygon({{centreX - 4, centreY - 2}, {centreX + 4, centreY - 2}, {centreX, centreY + 3}}, colour, colour);
    else
        FillPolygon({{centreX - 2, centreY - 4}, {centreX + 3, centreY}, {centreX - 2, centreY + 4}}, colour, colour);
}

void DrawFolderIcon(float x, float y, Colour colour)
{
    FillRounded(Rect{x, y, 6, 4}, 1, colour, colour);
    FillRounded(Rect{x, y + 2, 13, 9}, 2, colour, ShadeTo(colour, FadeColour(colour, 0.75f)));
}

void DrawFileIcon(float x, float y, Colour colour)
{
    // A page with its top right corner folded.
    FillPolygon({{x, y}, {x + 7, y}, {x + 10, y + 3}, {x + 10, y + 12}, {x, y + 12}}, colour, ShadeTo(colour, FadeColour(colour, 0.75f)));
    FillPolygon({{x + 7, y}, {x + 10, y + 3}, {x + 7, y + 3}}, MixColours(colour, MakeColour(0x000000), 0.85f),
                MixColours(colour, MakeColour(0x000000), 0.85f));
}

void DrawTree(const Rect &area, const std::vector<TreeNode> &nodes, int selected, ListState &state)
{
    int count = static_cast<int>(nodes.size());
    // Rows of TREE_ROW_HEIGHT, or taller where the font or a large label needs it: the tallest label and 4 units. With
    // the theme's treeRowHeight, rows that tall, or as tall as the tallest label.
    const Theme &theme = GetTheme();
    float tallest = 0;
    for (const TreeNode &node : nodes) {
        bool ownFont = node.labelScale > 1 && theme.ownTreeLabelFont;
        tallest = std::max(tallest, ownFont ? GetTextHeight(1, theme.treeLabelFont) : GetTextHeight() * std::max(node.labelScale, 1.0f));
    }
    float rowHeight = theme.treeRowHeight > 0 ? std::max(theme.treeRowHeight, tallest) : std::max(TREE_ROW_HEIGHT, tallest + 4);
    ListView list = BeginList(area, count, rowHeight, selected, state);
    for (int index = 0; index < count; index++) {
        if (!IsRowVisible(list, index))
            continue;
        Rect row = ListRow(list, index);
        DrawTreeNode(nodes[static_cast<size_t>(index)], Rect{row.x + 8, row.y, row.w - 12, row.h}, index == selected, state.selectedSince);
    }
    EndList(list);
}

}  // namespace xodk::ui
