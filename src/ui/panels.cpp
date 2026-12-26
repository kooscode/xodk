// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Panels, their headings, sections and dividers, and tabs joined to their panel (ui.hpp).

#include <xodk/ui/ui.hpp>

#include "ui/scratch_text.h"
#include "ui/theme_private.h"

#include <algorithm>
#include <cmath>

namespace xodk::ui {

namespace {

// How far a section's heading and a centred heading sit below the cursor, and a divider's rule.
constexpr float SECTION_TEXT_OFFSET = 0;
constexpr float DIVIDER_RULE_OFFSET = 3;

// The gap between tabs, and how much lower an unselected tab stands than the selected one.
constexpr float TAB_GAP = 3;
// The room a tab leaves on each side of its label when the tabs scroll, and the room at each end of a scrolling row for
// its arrow.
constexpr float TAB_PADDING = 12;
constexpr float ARROW_ROOM = 14;
constexpr float UNSELECTED_DROP = 3;

// Draws with the clip narrowed to rect (within the clip set before), then puts the clip back.
template <typename Draw>
void DrawClipped(const Rect &rect, Draw draw)
{
    ClipScope clip(rect);
    draw();
}

}  // namespace

// --- Panels

Panel DrawPanel(const Rect &rect, float padding)
{
    const Theme &theme = GetTheme();
    if (!DrawThemeSurface(rect, theme.panelRadius, Surface::PANEL, SurfaceState::NORMAL)) {
        FillRounded(rect, theme.panelRadius, theme.panelTop, ShadeTo(theme.panelTop, theme.panelBottom));
        StrokeRounded(rect, theme.panelRadius, 1, FadeColour(theme.accent, 0.45f));
    }
    return Panel{rect, rect.x + padding, rect.y + padding / 3, rect.w - 2 * padding, rect.y + rect.h - padding / 2};
}

void DrawHeading(float x, float y, float width, std::string_view heading)
{
    const Theme &theme = GetTheme();
    RoleFontScope font(theme.ownHeadingFont, theme.headingFont);
    float ruleY = y + GetHeadingHeight() / 2;
    // The rule fades out to both sides from the middle; with flatShading it is solid.
    Colour rule = FadeColour(theme.accent, 0.6f);
    Colour ruleEnd = ShadeTo(rule, FadeColour(theme.accent, 0));
    FillAcross(Rect{x, ruleY, width / 2, 1}, ruleEnd, rule);
    FillAcross(Rect{x + width / 2, ruleY, width / 2, 1}, rule, ruleEnd);
    // A space's width each side, and shortened to the width when it does not fit (FitScale, then ShortenToWidth), so a
    // narrow panel's heading stays inside it.
    float space = MeasureText(" ");
    float room = std::max(0.0f, width - 8 - 2 * space);
    static std::string shortened;
    std::string_view shown = FitScale(heading, room) > 0 ? heading : ShortenInto(heading, room, 1, shortened);
    float textWidth = MeasureText(shown) + 2 * space;
    float textHeight = GetTextHeight();
    FillRounded(Rect{x + (width - textWidth) / 2 - 4, ruleY - textHeight / 2 - 2, textWidth + 8, textHeight + 4}, 3, theme.headingPlate,
                theme.headingPlate);
    DrawText(x + (width - textWidth) / 2 + space, ruleY - textHeight / 2 + 1, shown, theme.accentLight);
}

void DrawSectionHeading(float x, float y, float width, std::string_view heading, std::string_view note, std::string_view right)
{
    const Theme &theme = GetTheme();
    RoleFontScope font(theme.ownHeadingFont, theme.headingFont);
    y += SECTION_TEXT_OFFSET;
    // The right-hand text keeps its room; the heading, then the note, are shortened into what is left.
    float rightWidth = right.empty() ? 0 : MeasureText(right) + 8;
    float room = std::max(0.0f, width - rightWidth);
    static std::string headingScratch;
    static std::string noteScratch;
    std::string_view shownHeading = ShortenInto(heading, room, 1, headingScratch);
    float headingWidth = MeasureText(shownHeading);
    DrawText(x, y, shownHeading, theme.accentLight);
    float space = MeasureText(" ");
    float textWidth = headingWidth;
    if (!note.empty()) {
        float noteRoom = room - headingWidth - space;
        if (noteRoom > MeasureText("..")) {
            std::string_view shownNote = ShortenInto(note, noteRoom, 1, noteScratch);
            DrawText(x + headingWidth + space, y, shownNote, theme.warning);
            textWidth = headingWidth + space + MeasureText(shownNote);
        }
    }
    if (!right.empty())
        DrawText(x + width - MeasureText(right), y, right, theme.dimText);
    float ruleY = y + GetTextHeight() / 2;
    float ruleWidth = width - textWidth - 8 - rightWidth;
    // The rule fades out to the right unless text ends it there; with flatShading it is solid.
    if (ruleWidth > 0) {
        Colour rule = FadeColour(theme.accent, 0.5f);
        FillAcross(Rect{x + textWidth + 8, ruleY, ruleWidth, 1}, rule, right.empty() ? ShadeTo(rule, FadeColour(theme.accent, 0)) : rule);
    }
}

void DrawDivider(float x, float y, float width)
{
    const Theme &theme = GetTheme();
    Colour rule = FadeColour(theme.accent, 0.4f);
    FillAcross(Rect{x, y + DIVIDER_RULE_OFFSET, width, 1}, rule, ShadeTo(rule, FadeColour(theme.accent, 0)));
}

float GetHeadingHeight()
{
    const Theme &theme = GetTheme();
    RoleFontScope font(theme.ownHeadingFont, theme.headingFont);
    return std::max(HEADING_HEIGHT, GetTextHeight() + 6);
}

float GetSectionHeight()
{
    const Theme &theme = GetTheme();
    RoleFontScope font(theme.ownHeadingFont, theme.headingFont);
    return std::max(SECTION_HEIGHT, GetTextHeight() + 6);
}

void DrawPanelHeading(Panel &panel, std::string_view heading)
{
    DrawHeading(panel.x, panel.y, panel.width, heading);
    panel.y += GetHeadingHeight() + 6;
}

void DrawPanelSection(Panel &panel, std::string_view heading, std::string_view note, std::string_view right)
{
    DrawSectionHeading(panel.x, panel.y, panel.width, heading, note, right);
    panel.y += GetSectionHeight();
}

void DrawPanelDivider(Panel &panel)
{
    DrawDivider(panel.x, panel.y, panel.width);
    panel.y += DIVIDER_HEIGHT;
}

// --- Tabs

namespace {

// The height of the tabs' row with options: the height given, else TAB_HEIGHT, or more for a font taller than the
// built-in ones.
float TabsRowHeight(const TabsOptions &options)
{
    return options.height > 0 ? options.height : std::max(TAB_HEIGHT, GetTextHeight() + 6);
}

// How far under area's top the panel starts: the row, and the gap under a detached one.
float TabsPanelOffset(const TabsOptions &options)
{
    return TabsRowHeight(options) + (options.detached ? std::max(0.0f, options.gap) : 0.0f);
}

}  // namespace

Rect GetTabsPanelArea(const Rect &area, const TabsOptions &options)
{
    float offset = TabsPanelOffset(options);
    return Rect{area.x, area.y + offset, area.w, area.h - offset};
}

float GetTabSlide(const TabsState &state)
{
    return GetTransitionValue(state.slide);
}

namespace {

// The body of DrawTabs for a vector of strings and a list of words alike.
template <typename Words>
Panel DrawTabsOf(const Rect &area, const Words &labels, int selected, TabsState &state, const TabsOptions &options)
{
    const Theme &theme = GetTheme();
    const float rowHeight = TabsRowHeight(options);
    const bool detached = options.detached;
    float left = area.x + theme.panelRadius;
    float right = area.x + area.w - theme.panelRadius;
    int count = static_cast<int>(labels.size());
    selected = count > 0 ? std::clamp(selected, 0, count - 1) : -1;
    // A new tab's contents slide in from the side of the tab before it (GetTabSlide).
    constexpr float SLIDE_DISTANCE = 30;
    if (state.shown >= 0 && selected != state.shown)
        state.slide = Transition{selected > state.shown ? SLIDE_DISTANCE : -SLIDE_DISTANCE, 0, GetTime(), 0.3f, Ease::OUT};
    state.shown = selected;
    float gaps = TAB_GAP * static_cast<float>(std::max(count - 1, 0));
    float labelsWidth = 0;
    for (std::string_view label : labels)
        labelsWidth += MeasureText(label);
    float natural = labelsWidth + 2 * TAB_PADDING * static_cast<float>(count) + gaps;

    // When the tabs fit, each is as wide as its label and an equal share of the room left. When they do not, each keeps
    // its label whole and the row scrolls between arrows at its ends to keep the selected tab in view.
    bool scrolls = natural > right - left;
    float viewLeft = scrolls ? left + ARROW_ROOM : left;
    float viewRight = scrolls ? right - ARROW_ROOM : right;
    float extra = !scrolls && count > 0 ? (right - left - gaps - labelsWidth) / static_cast<float>(count) : 2 * TAB_PADDING;
    // Kept from call to call, so drawing tabs allocates nothing once made.
    static std::vector<Rect> tabs;
    tabs.clear();
    float x = viewLeft;
    for (std::string_view label : labels) {
        float width = MeasureText(label) + extra;
        tabs.push_back(Rect{x, area.y, width, rowHeight});
        x += width + TAB_GAP;
    }
    // A row that scrolls shows whole tabs only, from a first tab that keeps the selected one in view (state.scroll holds
    // it); the tabs before it and past the room are hidden, with an arrow at each end that hides some.
    int first = 0;
    int last = count - 1;
    if (scrolls) {
        first = std::clamp(static_cast<int>(state.scroll < 0 ? 0 : state.scroll), 0, std::max(count - 1, 0));
        auto spanWidth = [](int from, int to) {
            return tabs[static_cast<size_t>(to)].x + tabs[static_cast<size_t>(to)].w - tabs[static_cast<size_t>(from)].x;
        };
        if (selected >= 0 && selected < first)
            first = selected;
        while (selected >= 0 && first < selected && spanWidth(first, selected) > viewRight - viewLeft)
            first++;
        // As many tabs before it as still fit, so the row is full.
        while (first > 0 && spanWidth(first - 1, count - 1) <= viewRight - viewLeft)
            first--;
        state.scroll = static_cast<float>(first);
        float shift = tabs[static_cast<size_t>(first)].x - viewLeft;
        for (Rect &tab : tabs)
            tab.x -= shift;
        last = first;
        while (last + 1 < count && tabs[static_cast<size_t>(last + 1)].x + tabs[static_cast<size_t>(last + 1)].w <= viewRight)
            last++;
        // The tabs shown share the room left at the row's end, so the row is full.
        float leftover = viewRight - (tabs[static_cast<size_t>(last)].x + tabs[static_cast<size_t>(last)].w);
        float share = leftover / static_cast<float>(last - first + 1);
        float placeX = viewLeft;
        for (int index = first; index <= last; index++) {
            Rect &tab = tabs[static_cast<size_t>(index)];
            tab.x = placeX;
            tab.w += share;
            placeX += tab.w + TAB_GAP;
        }
        for (int index = 0; index < count; index++) {
            if (index < first || index > last)
                tabs[static_cast<size_t>(index)].x = -100000;
        }
    } else {
        state.scroll = 0;
    }
    // The row shows only what is in view. Joined tabs end at the row's foot, where the panel begins; under a detached
    // row the view reaches down to the panel, so what a title's surface draws round a tab shows in the gap.
    float bodyTop = area.y + TabsPanelOffset(options);
    Rect view{viewLeft, area.y - 10, viewRight - viewLeft, bodyTop - area.y + 10};

    float radius = theme.buttonRadius;
    Rect body{area.x, bodyTop, area.w, area.y + area.h - bodyTop};
    float textY = (rowHeight - GetTextHeight()) / 2;
    Colour edge = FadeColour(theme.accent, 0.55f);

    // Joined, the unselected tabs stand a little lower, behind the panel's edge, and have no edge at their foot;
    // detached, each is a whole rounded shape of the row's height.
    DrawClipped(view, [&] {
        for (int index = 0; index < count; index++) {
            const Rect &tab = tabs[static_cast<size_t>(index)];
            if (index == selected || index < first || index > last)
                continue;
            std::string_view label = labels[static_cast<size_t>(index)];
            if (detached) {
                if (!DrawThemeSurface(tab, radius, Surface::TAB, SurfaceState::NORMAL)) {
                    FillRounded(tab, radius, theme.plateTop, ShadeTo(theme.plateTop, theme.plateBottom));
                    StrokeRounded(tab, radius, 1, FadeColour(theme.accent, 0.35f));
                }
                DrawText(tab.x + (tab.w - MeasureText(label)) / 2, tab.y + textY, label, theme.tabText);
                continue;
            }
            Rect plate{tab.x, tab.y + UNSELECTED_DROP, tab.w, rowHeight - UNSELECTED_DROP};
            if (!DrawThemeSurface(plate, radius, Surface::TAB, SurfaceState::NORMAL)) {
                FillRoundedTop(plate, radius, theme.plateTop, ShadeTo(theme.plateTop, theme.plateBottom));
                DrawClipped(Rect{plate.x - 1, plate.y - 1, plate.w + 2, plate.h + 1}, [&] {
                    StrokeRounded(Rect{plate.x, plate.y, plate.w, plate.h + radius}, radius, 1, FadeColour(theme.accent, 0.35f));
                });
            }
            DrawText(tab.x + (tab.w - MeasureText(label)) / 2, tab.y + UNSELECTED_DROP / 2 + textY + 1, label, theme.tabText);
        }
    });

    // The panel and the selected tab in the same glass, as one shape: the panel's top edge is left out under the tab (as
    // far as it is in view), and the tab has no edge at its foot.
    auto drawJoined = [&] {
        bool ownBody = DrawThemeSurface(body, theme.panelRadius, Surface::PANEL, SurfaceState::NORMAL);
        if (!ownBody)
            FillRounded(body, theme.panelRadius, theme.panelTop, ShadeTo(theme.panelTop, theme.panelBottom));
        if (selected < 0) {
            if (!ownBody)
                StrokeRounded(body, theme.panelRadius, 1, edge);
        } else {
            const Rect &tab = tabs[static_cast<size_t>(selected)];
            float openLeft = std::max(tab.x, viewLeft);
            float openRight = std::min(tab.x + tab.w, viewRight);
            if (!ownBody) {
                DrawClipped(Rect{area.x - 1, bodyTop - 1, openLeft + 1 - area.x + 1, 2}, [&] {
                    StrokeRounded(body, theme.panelRadius, 1, edge);
                });
                DrawClipped(Rect{openRight - 1, bodyTop - 1, area.x + area.w - openRight + 2, 2}, [&] {
                    StrokeRounded(body, theme.panelRadius, 1, edge);
                });
                DrawClipped(Rect{area.x - 1, bodyTop + 1, area.w + 2, body.h + 1}, [&] {
                    StrokeRounded(body, theme.panelRadius, 1, edge);
                });
            }
            DrawClipped(view, [&] {
                if (!DrawThemeSurface(tab, radius, Surface::TAB, SurfaceState::LIT)) {
                    // Lit at its top and the panel's glass at its foot; with flatShading the panel's colour, the two one shape.
                    FillRoundedTop(tab, radius, theme.flatShading ? theme.panelTop : MixColours(theme.panelTop, theme.accent, 0.12f), theme.panelTop);
                    DrawClipped(Rect{tab.x - 1, tab.y - 1, tab.w + 2, rowHeight + 1}, [&] {
                        StrokeRounded(Rect{tab.x, tab.y, tab.w, rowHeight + radius}, radius, 1, edge);
                    });
                }
                // The selected tab's label in the theme's selectedTabText, brighter than the others.
                std::string_view label = labels[static_cast<size_t>(selected)];
                DrawProminentText(tab.x + (tab.w - MeasureText(label)) / 2, tab.y + textY + 1, label, theme.selectedTabText);
            });
        }
    };

    // Detached: a closed panel, and the selected tab a whole shape in the lit glass.
    auto drawDetached = [&] {
        if (!DrawThemeSurface(body, theme.panelRadius, Surface::PANEL, SurfaceState::NORMAL)) {
            FillRounded(body, theme.panelRadius, theme.panelTop, ShadeTo(theme.panelTop, theme.panelBottom));
            StrokeRounded(body, theme.panelRadius, 1, edge);
        }
        if (selected < 0)
            return;
        const Rect &tab = tabs[static_cast<size_t>(selected)];
        DrawClipped(view, [&] {
            if (!DrawThemeSurface(tab, radius, Surface::TAB, SurfaceState::LIT)) {
                Colour lit = MixColours(theme.panelTop, theme.accent, 0.12f);
                FillRounded(tab, radius, lit, ShadeTo(lit, theme.panelTop));
                StrokeRounded(tab, radius, 1, edge);
            }
            std::string_view label = labels[static_cast<size_t>(selected)];
            DrawProminentText(tab.x + (tab.w - MeasureText(label)) / 2, tab.y + textY, label, theme.selectedTabText);
        });
    };
    if (detached)
        drawDetached();
    else
        drawJoined();

    // Arrows at the row's ends where tabs are out of view, pulsing.
    if (scrolls) {
        float pulse = 0.55f + 0.45f * std::sin(GetTime() * 4);
        Colour arrow = FadeColour(theme.accentLight, pulse);
        float middle = area.y + rowHeight / 2 + (detached ? 0.0f : 1.0f);
        float arrowLeft = left + (ARROW_ROOM - 6) / 2;
        float arrowRight = viewRight + (ARROW_ROOM - 6) / 2;
        if (first > 0)
            FillPolygon({{arrowLeft + 6, middle - 5}, {arrowLeft + 6, middle + 5}, {arrowLeft, middle}}, arrow, arrow);
        if (last < count - 1)
            FillPolygon({{arrowRight, middle - 5}, {arrowRight + 6, middle}, {arrowRight, middle + 5}}, arrow, arrow);
    }
    float padding = 12;
    return Panel{body, body.x + padding, body.y + padding / 2, body.w - 2 * padding, body.y + body.h - padding / 2};
}

}  // namespace

Panel DrawTabs(const Rect &area, const std::vector<std::string> &labels, int selected, TabsState &state, const TabsOptions &options)
{
    return DrawTabsOf(area, labels, selected, state, options);
}

Panel DrawTabs(const Rect &area, std::initializer_list<std::string_view> labels, int selected, TabsState &state, const TabsOptions &options)
{
    return DrawTabsOf(area, std::span<const std::string_view>(labels.begin(), labels.size()), selected, state, options);
}

}  // namespace xodk::ui
