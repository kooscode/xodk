// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Laying a screen out from its area (ui.hpp, "Layout"): rows down a rectangle, columns across it, centring, and text
// fitted to a width, the one way the widgets fit their labels.

#include <xodk/ui/ui.hpp>

#include "ui/scratch_text.h"
#include "ui/theme_private.h"

#include <algorithm>
#include <array>
#include <numeric>

namespace xodk::ui {

// --- Rows and columns

Stack::Stack(const Rect &area, float gap)
    : area(area), top(area.y), gap(gap)
{
}

Rect Stack::Row(float height)
{
    Rect row{area.x, top, area.w, height};
    top += height + gap;
    return row;
}

void Stack::Space(float height)
{
    top += height;
}

Rect Stack::Rest() const
{
    return Rect{area.x, top, area.w, std::max(0.0f, area.y + area.h - top)};
}

std::vector<Rect> SplitColumns(const Rect &area, int count, float gap)
{
    std::vector<Rect> columns(static_cast<size_t>(std::max(count, 0)));
    SplitColumns(area, columns, gap);
    return columns;
}

void SplitColumns(const Rect &area, std::span<Rect> columns, float gap)
{
    if (columns.empty())
        return;
    float count = static_cast<float>(columns.size());
    float width = std::max(0.0f, area.w - gap * (count - 1)) / count;
    for (size_t index = 0; index < columns.size(); index++)
        columns[index] = Rect{area.x + static_cast<float>(index) * (width + gap), area.y, width, area.h};
}

std::vector<Rect> SplitColumns(const Rect &area, std::span<const float> weights, float gap)
{
    std::vector<Rect> columns(weights.size());
    SplitColumns(area, weights, gap, columns);
    return columns;
}

void SplitColumns(const Rect &area, std::span<const float> weights, float gap, std::span<Rect> columns)
{
    if (weights.empty())
        return;
    float total = std::accumulate(weights.begin(), weights.end(), 0.0f);
    float room = std::max(0.0f, area.w - gap * static_cast<float>(weights.size() - 1));
    float x = area.x;
    for (size_t index = 0; index < weights.size() && index < columns.size(); index++) {
        float width = total > 0 ? room * weights[index] / total : 0;
        columns[index] = Rect{x, area.y, width, area.h};
        x += width + gap;
    }
}

float CentreIn(const Rect &row, float height)
{
    return row.y + (row.h - height) / 2;
}

Rect Inset(const Rect &rect, float by)
{
    return Rect{rect.x + by, rect.y + by, std::max(0.0f, rect.w - 2 * by), std::max(0.0f, rect.h - 2 * by)};
}

// --- Transitions

void StartTransition(Transition &transition, float to, float seconds, Ease ease)
{
    transition.from = GetTransitionValue(transition);
    transition.to = to;
    transition.start = GetTime();
    transition.seconds = seconds;
    transition.ease = ease;
}

float GetTransitionValue(const Transition &transition)
{
    if (transition.start < 0 || transition.seconds <= 0)
        return transition.to;
    float t = std::clamp((GetTime() - transition.start) / transition.seconds, 0.0f, 1.0f);
    if (transition.ease == Ease::SMOOTH)
        t = SmoothStep(t);
    else if (transition.ease == Ease::OUT)
        t = 1 - (1 - t) * (1 - t);
    return transition.from + (transition.to - transition.from) * t;
}

bool IsTransitionDone(const Transition &transition)
{
    return transition.start < 0 || GetTime() - transition.start >= transition.seconds;
}

// --- Fitted text

float FitScale(std::string_view text, float width, float largest, float smallest)
{
    smallest = std::min(smallest, largest);
    for (float scale = largest; scale >= smallest; scale -= 1) {
        if (MeasureText(text, scale) <= width + 0.01f)
            return scale;
    }
    return 0;
}

float FitScaleInBox(std::string_view text, float width, float height, float largest, float smallest)
{
    smallest = std::min(smallest, largest);
    while (largest > smallest && GetTextHeight(largest) > height + 0.01f)
        largest -= 1;
    return FitScale(text, width, largest, smallest);
}

namespace {

// A text fitted once, kept so fitting it again (each frame) costs nothing: what it was fitted for, and the result.
struct KeptFit {
    std::string text;
    float width = 0;
    float largest = 0;
    float smallest = 0;
    int maxLines = 0;
    Font font = Font::MODERN_DOS_8X8;
    bool capitals = false;
    uint32_t lastUse = 0;
    FittedText fitted;
};

// The texts fitted lately, the least lately used replaced first.
constexpr size_t KEPT_FITS = 32;
std::array<KeptFit, KEPT_FITS> keptFits;
uint32_t fitUses = 0;

FittedText Fit(std::string_view text, float width, float largest, float smallest, int maxLines)
{
    smallest = std::min(smallest, largest);
    for (float scale = largest; scale > smallest; scale -= 1) {
        if (MeasureText(text, scale) <= width + 0.01f)
            return FittedText{scale, {std::string(text)}};
    }
    FittedText fitted{smallest, WrapToWidth(text, width, smallest)};
    size_t most = static_cast<size_t>(std::max(maxLines, 1));
    if (fitted.lines.size() > most) {
        // The last line kept takes the rest of the text, shortened.
        std::string rest;
        for (size_t line = most - 1; line < fitted.lines.size(); line++)
            rest += (rest.empty() ? "" : " ") + fitted.lines[line];
        fitted.lines.resize(most);
        fitted.lines.back() = ShortenToWidth(rest, width, smallest);
    }
    if (fitted.lines.empty())
        fitted.lines.push_back({});
    return fitted;
}

}  // namespace

const FittedText &FitText(std::string_view text, float width, float largest, float smallest, int maxLines)
{
    Font font = GetTheme().font;
    bool capitals = InCapitals();
    fitUses++;
    KeptFit *oldest = &keptFits[0];
    for (KeptFit &kept : keptFits) {
        if (kept.lastUse != 0 && kept.text == text && kept.width == width && kept.largest == largest && kept.smallest == smallest
            && kept.maxLines == maxLines && kept.font == font && kept.capitals == capitals) {
            kept.lastUse = fitUses;
            return kept.fitted;
        }
        if (kept.lastUse < oldest->lastUse)
            oldest = &kept;
    }
    oldest->text.assign(text);
    oldest->width = width;
    oldest->largest = largest;
    oldest->smallest = smallest;
    oldest->maxLines = maxLines;
    oldest->font = font;
    oldest->capitals = capitals;
    oldest->lastUse = fitUses;
    oldest->fitted = Fit(text, width, largest, smallest, maxLines);
    return oldest->fitted;
}

float MeasureFittedHeight(const FittedText &text, float lineGap)
{
    if (text.lines.empty())
        return 0;
    float line = GetTextHeight(text.scale);
    return static_cast<float>(text.lines.size()) * line + static_cast<float>(text.lines.size() - 1) * lineGap;
}

float DrawFittedText(float x, float y, const FittedText &text, Colour colour, float lineGap)
{
    float lineY = y;
    for (const std::string &line : text.lines) {
        DrawText(x, lineY, line, colour, text.scale);
        lineY += GetTextHeight(text.scale) + lineGap;
    }
    return MeasureFittedHeight(text, lineGap);
}

float DrawFittedTextCentred(float centreX, float y, const FittedText &text, Colour colour, float lineGap)
{
    float lineY = y;
    for (const std::string &line : text.lines) {
        DrawCentredText(centreX, lineY, line, colour, text.scale);
        lineY += GetTextHeight(text.scale) + lineGap;
    }
    return MeasureFittedHeight(text, lineGap);
}

// The fitting calls in a given font: the theme's font is that font while the call above each runs.

const FittedText &FitText(std::string_view text, float width, float largest, float smallest, int maxLines, Font font)
{
    RoleFontScope fitted(true, font);
    return FitText(text, width, largest, smallest, maxLines);
}

float FitScale(std::string_view text, float width, float largest, float smallest, Font font)
{
    RoleFontScope fitted(true, font);
    return FitScale(text, width, largest, smallest);
}

float DrawFittedText(float x, float y, const FittedText &text, Colour colour, float lineGap, Font font)
{
    RoleFontScope drawn(true, font);
    return DrawFittedText(x, y, text, colour, lineGap);
}

float DrawFittedTextCentred(float centreX, float y, const FittedText &text, Colour colour, float lineGap, Font font)
{
    RoleFontScope drawn(true, font);
    return DrawFittedTextCentred(centreX, y, text, colour, lineGap);
}

float MeasureFittedHeight(const FittedText &text, float lineGap, Font font)
{
    RoleFontScope measured(true, font);
    return MeasureFittedHeight(text, lineGap);
}

}  // namespace xodk::ui
