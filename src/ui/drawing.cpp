// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The widgets' colours, theme, frame time, shapes and text (ui.hpp), drawn with the canvas. The shapes and the text
// effects come from XODK Dash, which took its look from OXOS's trainers menu (kernel/extensions/oxos_trainers/app in
// github.com/kooscode/oxos), relicensed under MIT by its author for XODK.

#include <xodk/ui/ui.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace xodk::ui {

namespace canvas = graphics::canvas;

namespace {

// The theme every widget draws with (SetTheme).
Theme theme = PlainTheme();

// --- Shapes' helpers

void DrawTriangles(const std::vector<canvas::Vertex> &vertices, const std::vector<int> &indexes, Blend blend)
{
    canvas::DrawGeometry(nullptr, vertices.data(), static_cast<int>(vertices.size()), indexes.data(), static_cast<int>(indexes.size()), blend);
}

// The outline of a rectangle with corners of radius (only the top two when bottomSquare), clockwise from the top left.
std::vector<Point> MakeRoundedOutline(const Rect &rect, float radius, bool bottomSquare = false)
{
    constexpr int STEPS = 5;
    radius = std::max(0.0f, std::min({radius, rect.w / 2, rect.h / 2}));
    const Point centres[4] = {{rect.x + rect.w - radius, rect.y + radius},
                              {rect.x + rect.w - radius, rect.y + rect.h - radius},
                              {rect.x + radius, rect.y + rect.h - radius},
                              {rect.x + radius, rect.y + radius}};
    const Point squareCorners[4] = {{}, {rect.x + rect.w, rect.y + rect.h}, {rect.x, rect.y + rect.h}, {}};
    std::vector<Point> points;
    for (int corner = 0; corner < 4; corner++) {
        if (bottomSquare && (corner == 1 || corner == 2)) {
            points.push_back(squareCorners[corner]);
            continue;
        }
        for (int step = 0; step <= STEPS; step++) {
            float angle = (static_cast<float>(corner) - 1 + static_cast<float>(step) / STEPS) * std::numbers::pi_v<float> / 2;
            points.push_back({centres[corner].x + radius * std::cos(angle), centres[corner].y + radius * std::sin(angle)});
        }
    }
    return points;
}

std::vector<Point> MakeCircle(float centreX, float centreY, float radius)
{
    std::vector<Point> points;
    for (int step = 0; step < 24; step++) {
        float angle = static_cast<float>(step) * std::numbers::pi_v<float> / 12;
        points.push_back({centreX + radius * std::cos(angle), centreY + radius * std::sin(angle)});
    }
    return points;
}

}  // namespace

// --- Colours and the theme

Colour MakeColour(uint32_t rgb, float alpha)
{
    return Colour{static_cast<float>((rgb >> 16) & 0xFF) / 255.0f, static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                  static_cast<float>(rgb & 0xFF) / 255.0f, alpha};
}

Colour FadeColour(Colour colour, float alpha)
{
    colour.a *= alpha;
    return colour;
}

Colour MixColours(Colour first, Colour second, float amount)
{
    return Colour{first.r + (second.r - first.r) * amount, first.g + (second.g - first.g) * amount, first.b + (second.b - first.b) * amount,
                  first.a + (second.a - first.a) * amount};
}

Theme PlainTheme()
{
    Theme plain{};
    plain.accent = MakeColour(0x4FA3E0);
    plain.accentLight = MakeColour(0x9FCDF2);
    plain.accentPale = MakeColour(0xEAF4FD);
    plain.accentDark = MakeColour(0x1E4F80);
    plain.accentDeep = MakeColour(0x081828);
    plain.textOnAccent = MakeColour(0x06121F);
    plain.text = MakeColour(0xE4E9EE);
    plain.dimText = MakeColour(0x8A97A4);
    plain.warning = MakeColour(0xFFC23D);
    plain.error = MakeColour(0xFF6A5C);
    plain.metal = MakeColour(0x5B6670);
    plain.panelTop = MakeColour(0x111A24, 0.85f);
    plain.panelBottom = MakeColour(0x05090D, 0.9f);
    plain.plateTop = MakeColour(0x16232F);
    plain.plateBottom = MakeColour(0x0B141C);
    plain.track = MakeColour(0x1C2630);
    plain.headingPlate = MakeColour(0x0A1119);
    plain.panelRadius = 10;
    plain.buttonRadius = 6;
    plain.glow = 1;
    plain.font = Font::MODERN_DOS_8X8;
    plain.capitals = false;
    plain.background = Background::GRADIENT;
    plain.backgroundTop = MakeColour(0x0A1018);
    plain.backgroundBottom = MakeColour(0x02050A);
    plain.backgroundPicture = nullptr;
    plain.scanlines = false;
    plain.darkSides = false;
    plain.dialogTitleScale = 0;
    plain.menuTextScale = 0;
    plain.tabText = MakeColour(0x8C8C8C);
    plain.selectedTabText = MakeColour(0xFFFFFF);
    return plain;
}

void SetTheme(const Theme &newTheme)
{
    theme = newTheme;
}

const Theme &GetTheme()
{
    return theme;
}

// --- Animation

float SmoothStep(float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

float Approach(float value, float target, float step)
{
    return value < 0 ? target : value + (target - value) * step;
}

// --- Shapes

void FillCorners(const Rect &rect, Colour topLeft, Colour topRight, Colour bottomRight, Colour bottomLeft, Blend blend)
{
    DrawTriangles({{{rect.x, rect.y}, topLeft, {}}, {{rect.x + rect.w, rect.y}, topRight, {}}, {{rect.x + rect.w, rect.y + rect.h}, bottomRight, {}},
                   {{rect.x, rect.y + rect.h}, bottomLeft, {}}},
                  {0, 1, 2, 0, 2, 3}, blend);
}

void FillDown(const Rect &rect, Colour top, Colour bottom, Blend blend)
{
    FillCorners(rect, top, top, bottom, bottom, blend);
}

void FillAcross(const Rect &rect, Colour left, Colour right, Blend blend)
{
    FillCorners(rect, left, right, right, left, blend);
}

void FillPolygon(const std::vector<Point> &points, Colour top, Colour bottom, Blend blend)
{
    if (points.size() < 3)
        return;
    float minimumY = points[0].y;
    float maximumY = points[0].y;
    for (const Point &point : points) {
        minimumY = std::min(minimumY, point.y);
        maximumY = std::max(maximumY, point.y);
    }
    std::vector<canvas::Vertex> vertices;
    std::vector<int> indexes;
    for (const Point &point : points) {
        float t = maximumY > minimumY ? (point.y - minimumY) / (maximumY - minimumY) : 0;
        vertices.push_back({point, MixColours(top, bottom, t), {}});
    }
    for (int index = 1; index + 1 < static_cast<int>(points.size()); index++)
        indexes.insert(indexes.end(), {0, index, index + 1});
    DrawTriangles(vertices, indexes, blend);
}

void FillBand(const std::vector<Point> &outer, const std::vector<Point> &inner, Colour colour, Blend blend)
{
    std::vector<canvas::Vertex> vertices;
    std::vector<int> indexes;
    int count = static_cast<int>(outer.size());
    for (int index = 0; index < count; index++) {
        vertices.push_back({outer[static_cast<size_t>(index)], colour, {}});
        vertices.push_back({inner[static_cast<size_t>(index)], colour, {}});
    }
    for (int index = 0; index < count; index++) {
        int here = 2 * index;
        int next = 2 * ((index + 1) % count);
        indexes.insert(indexes.end(), {here, here + 1, next, next, here + 1, next + 1});
    }
    DrawTriangles(vertices, indexes, blend);
}

void FillRounded(const Rect &rect, float radius, Colour top, Colour bottom, Blend blend)
{
    FillPolygon(MakeRoundedOutline(rect, radius), top, bottom, blend);
}

void StrokeRounded(const Rect &rect, float radius, float width, Colour colour, Blend blend)
{
    Rect inner{rect.x + width, rect.y + width, rect.w - 2 * width, rect.h - 2 * width};
    FillBand(MakeRoundedOutline(rect, radius), MakeRoundedOutline(inner, std::max(0.0f, radius - width)), colour, blend);
}

void FillRoundedTop(const Rect &rect, float radius, Colour top, Colour bottom, Blend blend)
{
    FillPolygon(MakeRoundedOutline(rect, radius, true), top, bottom, blend);
}

void DrawGlow(const Rect &rect, float radius, Colour colour, float spread)
{
    constexpr int RINGS = 6;
    colour = FadeColour(colour, theme.glow);
    if (colour.a <= 0 || spread <= 0)
        return;
    for (int ring = 0; ring < RINGS; ring++) {
        float step = spread / RINGS;
        float out = spread * static_cast<float>(ring) / RINGS + step;
        Rect around{rect.x - out, rect.y - out, rect.w + 2 * out, rect.h + 2 * out};
        StrokeRounded(around, radius + out, step, FadeColour(colour, 1.0f - static_cast<float>(ring) / RINGS), Blend::ADD);
    }
}

void FillCircle(float centreX, float centreY, float radius, Colour colour, Blend blend)
{
    FillPolygon(MakeCircle(centreX, centreY, radius), colour, colour, blend);
}

void StrokeCircle(float centreX, float centreY, float radius, float width, Colour colour, Blend blend)
{
    FillBand(MakeCircle(centreX, centreY, radius + width / 2), MakeCircle(centreX, centreY, radius - width / 2), colour, blend);
}

// --- Clipping

SavedClip BeginClip(const Rect &rect)
{
    SavedClip saved{};
    saved.hadClip = canvas::GetClip(&saved.before);
    int left = static_cast<int>(std::floor(rect.x));
    int top = static_cast<int>(std::floor(rect.y));
    int right = static_cast<int>(std::ceil(rect.x + rect.w));
    int bottom = static_cast<int>(std::ceil(rect.y + rect.h));
    if (saved.hadClip) {
        left = std::max(left, saved.before.x);
        top = std::max(top, saved.before.y);
        right = std::min(right, saved.before.x + saved.before.w);
        bottom = std::min(bottom, saved.before.y + saved.before.h);
    }
    canvas::ClipRect narrowed{left, top, std::max(0, right - left), std::max(0, bottom - top)};
    canvas::SetClip(&narrowed);
    return saved;
}

void EndClip(const SavedClip &saved)
{
    canvas::SetClip(saved.hadClip ? &saved.before : nullptr);
}

ClipScope::ClipScope(const Rect &rect) : saved(BeginClip(rect)) {}

ClipScope::~ClipScope()
{
    EndClip(saved);
}

// --- Text

float MeasureText(const std::string &text, float scale)
{
    return MeasureText(text, scale, theme.font);
}

float MeasureText(const std::string &text, float scale, Font font)
{
    // In capitals when the theme draws them so (capitals are wider in most fonts).
    return canvas::MeasureText(theme.capitals ? UpperCase(text).c_str() : text.c_str(), font) * scale;
}

float GetTextHeight(float scale)
{
    return canvas::GetFontHeight(theme.font) * scale;
}

void DrawTextInFont(float x, float y, const std::string &text, Colour colour, float scale, Font font)
{
    if (scale == 1) {
        canvas::DrawText(x, y, colour, text.c_str(), font);
        return;
    }
    // The render scale scales the clip rectangle too: it is set again in the scaled coordinates, and put back.
    canvas::ClipRect clip{};
    bool clipped = canvas::GetClip(&clip);
    canvas::SetScale(scale);
    if (clipped) {
        canvas::ClipRect scaled{static_cast<int>(static_cast<float>(clip.x) / scale), static_cast<int>(static_cast<float>(clip.y) / scale),
                                static_cast<int>(static_cast<float>(clip.w) / scale), static_cast<int>(static_cast<float>(clip.h) / scale)};
        canvas::SetClip(&scaled);
    }
    canvas::DrawText(x / scale, y / scale, colour, text.c_str(), font);
    canvas::SetScale(1);
    if (clipped)
        canvas::SetClip(&clip);
}

void DrawText(float x, float y, const std::string &text, Colour colour, float scale)
{
    DrawTextInFont(x, y, theme.capitals ? UpperCase(text) : text, colour, scale, theme.font);
}

void DrawTextAsWritten(float x, float y, const std::string &text, Colour colour, float scale)
{
    DrawTextInFont(x, y, text, colour, scale, theme.font);
}

void DrawShadowedText(float x, float y, const std::string &text, Colour colour, float scale)
{
    DrawText(x + scale, y + scale, text, MakeColour(0x000000, 0.8f * colour.a), scale);
    DrawText(x, y, text, colour, scale);
}

void DrawGlowingText(float x, float y, const std::string &text, Colour colour, Colour halo, float scale)
{
    // The text drawn faintly around itself, one character pixel away (at most two units for large text), then over it.
    float spread = std::min(scale, 2.0f);
    halo = FadeColour(halo, theme.glow);
    for (int dx = -1; dx <= 1 && halo.a > 0; dx++) {
        for (int dy = -1; dy <= 1; dy++)
            DrawText(x + static_cast<float>(dx) * spread, y + static_cast<float>(dy) * spread, text, halo, scale);
    }
    DrawText(x, y, text, colour, scale);
}

void DrawSlantedText(float x, float y, const std::string &text, Colour colour)
{
    // Each of the font's rows drawn on its own, the upper ones further right.
    int rows = static_cast<int>(canvas::GetFontHeight(theme.font));
    for (int row = 0; row < rows; row++) {
        ClipScope band(Rect{x - 4, y + static_cast<float>(row), MeasureText(text) + 12, 1});
        DrawText(x + static_cast<float>(rows - 1 - row) * 0.35f * 8 / static_cast<float>(rows), y, text, colour);
    }
}

std::string ShortenText(const std::string &text, size_t characters)
{
    if (text.size() <= characters)
        return text;
    return characters < 3 ? text.substr(0, characters) : text.substr(0, characters - 2) + "..";
}

std::vector<std::string> WrapText(const std::string &text, size_t characters)
{
    std::vector<std::string> lines;
    if (characters == 0)
        return lines;
    // Each line the text breaks itself is wrapped on its own.
    size_t newline = text.find('\n');
    if (newline != std::string::npos) {
        for (const std::string &line : WrapText(text.substr(0, newline), characters))
            lines.push_back(line);
        if (newline == 0 || text[newline - 1] == '\n')
            lines.push_back("");
        for (const std::string &line : WrapText(text.substr(newline + 1), characters))
            lines.push_back(line);
        return lines;
    }
    std::string rest = text;
    while (rest.size() > characters) {
        size_t cut = rest.find_last_of(" \\", characters - 1);
        cut = cut == std::string::npos || cut == 0 ? characters : cut + 1;
        std::string line = rest.substr(0, cut);
        while (!line.empty() && line.back() == ' ')
            line.pop_back();
        lines.push_back(line);
        rest = rest.substr(cut);
    }
    if (!rest.empty())
        lines.push_back(rest);
    return lines;
}

std::string ShortenToWidth(const std::string &text, float width, float scale)
{
    if (MeasureText(text, scale) <= width + 0.01f)
        return text;
    std::string shortened = text;
    while (!shortened.empty() && MeasureText(shortened + "..", scale) > width + 0.01f)
        shortened.pop_back();
    return shortened + "..";
}

std::vector<std::string> WrapToWidth(const std::string &text, float width, float scale)
{
    std::vector<std::string> lines;
    size_t newline = text.find('\n');
    if (newline != std::string::npos) {
        // Each line the text breaks itself is wrapped on its own.
        for (const std::string &line : WrapToWidth(text.substr(0, newline), width, scale))
            lines.push_back(line);
        if (newline == 0 || text[newline - 1] == '\n')
            lines.push_back("");
        for (const std::string &line : WrapToWidth(text.substr(newline + 1), width, scale))
            lines.push_back(line);
        return lines;
    }
    // The longest start of the rest that fits, ended after a space or a backslash where there is one; a little slack
    // keeps text that fits exactly whole.
    std::string rest = text;
    while (!rest.empty() && MeasureText(rest, scale) > width + 0.01f) {
        size_t fits = 1;
        while (fits < rest.size() && MeasureText(rest.substr(0, fits + 1), scale) <= width + 0.01f)
            fits++;
        size_t cut = rest.find_last_of(" \\", fits - 1);
        cut = cut == std::string::npos || cut == 0 ? fits : cut + 1;
        std::string line = rest.substr(0, cut);
        while (!line.empty() && line.back() == ' ')
            line.pop_back();
        lines.push_back(line);
        rest = rest.substr(cut);
    }
    if (!rest.empty())
        lines.push_back(rest);
    return lines;
}

std::string UpperCase(std::string text)
{
    for (char &character : text) {
        if (character >= 'a' && character <= 'z')
            character = static_cast<char>(character - 'a' + 'A');
    }
    return text;
}

float FindMarqueeOffset(float extra, float since)
{
    // It waits a second, scrolls to the end at 40 units a second, waits, and scrolls back.
    float run = extra / 40.0f;
    float time = std::fmod(since, run * 2 + 3.0f);
    if (time < 1)
        return 0;
    if (time < 1 + run)
        return (time - 1) * 40;
    if (time < 2 + run)
        return extra;
    if (time < 2 + 2 * run)
        return extra - (time - 2 - run) * 40;
    return 0;
}

}  // namespace xodk::ui
