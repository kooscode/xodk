// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The dash's screen (screen.hpp). Its look and its drawing helpers (gradients, rounded panels, glows, switches, button
// glyphs, the grid and sparks, scanlines) come from OXOS's trainers menu (kernel/extensions/oxos_trainers/app in
// github.com/kooscode/oxos), which its author relicensed under MIT for XODK; the logo is xodk_dash_logo.svg, drawn into
// PNG files at both screen sizes (make dash_logo). Text is SDL's debug font: 8 x 8 characters drawn at whole scales. The
// status lamps and the tabs are drawn in the same style. Everything is drawn with canvas.hpp, as SDL's renderer drew it.

#include "screen.hpp"

#include <SDL3/SDL_time.h>
#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <random>
#include <xodk.hpp>
#include "activity.hpp"
#include "canvas.hpp"
#include "console_status.hpp"
#include "dash_settings.hpp"
#include "debugger_line.hpp"
#include "ftp_server.hpp"

namespace dash::screen {

namespace {

// The logo drawn at 480p's and 720p's sizes (xodk_dash_logo.svg, make dash_logo), built into the XBE.
constexpr unsigned char LOGO_480[] = {
#embed "xodk_dash_logo_480.png"
};
constexpr unsigned char LOGO_720[] = {
#embed "xodk_dash_logo_720.png"
};

using canvas::Blend;
using Colour = canvas::Colour;
using Rect = canvas::Rect;
using Point = canvas::Point;
using Clock = std::chrono::steady_clock;

// --- The canvas

constexpr float HEIGHT = 480;
constexpr float LOGO_WIDTH = 640;
constexpr float LOGO_HEIGHT = 104;
// The rules beside the banner, in the logo's units: from the logo's edge to just before each diamond.
constexpr float RULE_Y = 82.2f;
constexpr float RULE_OUTER = 25.45f;
constexpr float RULE_LEFT_END = 137.53f;
constexpr float RULE_RIGHT_START = 502.48f;
constexpr float CARD_X = 20;
constexpr float TABS_Y = 136;
constexpr float TABS_H = 20;
constexpr float PANEL_Y = TABS_Y + TABS_H + 8;
constexpr float PANEL_H = 276;
// The console card stands beside the tabs and the box under them, from the tabs' top to the box's foot.
constexpr float CARD_Y = TABS_Y;
constexpr float CARD_H = PANEL_Y + PANEL_H - TABS_Y;
constexpr float HINTS_Y = HEIGHT - 32;
constexpr float ROW_H = 24;
constexpr float HEADING_H = 22;

struct State {
    bool open = false;
    canvas::Texture *logo = nullptr;
    float width = 640;          // the canvas: 640 or 854
    Clock::time_point start;    // when the screen opened
    float lastTime = 0;         // the last frame's time, seconds since the start
    Tab lastTab = Tab::TITLES;
    float tabSince = 0;         // when the tab shown last changed
    float tabX = -1;            // the selected tab's plate, sliding to the selected tab: its x
    float tabWidth = -1;        // and its width
    bool wasLaunching = false;
    float launchingSince = 0;   // when the launch's animation started
    float selectedY = -1;       // the selection bar's y, sliding to the selected row
    float scroll = 0;           // the list's scroll, sliding to keep the selection in view
    float extensionScroll = 0;  // the same for the EXTENSIONS tab
    xodk::network::InterfaceAddresses addresses{};  // NetworkAddresses' last reading
    Clock::time_point addressesReadAt{};            // and when it was read
    size_t logLinesShown = 20;
};

State state;

// --- Colours (the OXOS palette, from its boot splash)

Colour MakeColour(uint32_t rgb, float alpha = 1.0f)
{
    return Colour{((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, alpha};
}

Colour FadeColour(Colour colour, float alpha)
{
    colour.a *= alpha;
    return colour;
}

const Colour GREEN = MakeColour(0x8BE31F);
const Colour LIGHT_GREEN = MakeColour(0xC9F58A);
const Colour PALE_GREEN = MakeColour(0xF4FFE6);
const Colour DARK_GREEN = MakeColour(0x3C7A0C);
const Colour DEEP_GREEN = MakeColour(0x0B1F04);
const Colour METAL = MakeColour(0x5E6B58);
const Colour TEXT = MakeColour(0xE6F2DE);
const Colour DIM_TEXT = MakeColour(0x8FA58A);
const Colour AMBER = MakeColour(0xFFC23D);
const Colour RED = MakeColour(0xFF6A5C);

float SmoothStep(float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// --- Shapes

void DrawTriangles(const std::vector<canvas::Vertex> &vertices, const std::vector<int> &indexes, Blend blend)
{
    canvas::DrawGeometry(nullptr, vertices.data(), static_cast<int>(vertices.size()), indexes.data(), static_cast<int>(indexes.size()), blend);
}

// A rectangle with a colour at each corner (top left, top right, bottom right, bottom left).
void FillCorners(const Rect &rect, Colour topLeft, Colour topRight, Colour bottomRight, Colour bottomLeft,
                 Blend blend = Blend::BLEND)
{
    DrawTriangles({{{rect.x, rect.y}, topLeft, {}}, {{rect.x + rect.w, rect.y}, topRight, {}}, {{rect.x + rect.w, rect.y + rect.h}, bottomRight, {}},
                   {{rect.x, rect.y + rect.h}, bottomLeft, {}}},
                  {0, 1, 2, 0, 2, 3}, blend);
}

void FillDown(const Rect &rect, Colour top, Colour bottom, Blend blend = Blend::BLEND)
{
    FillCorners(rect, top, top, bottom, bottom, blend);
}

void FillAcross(const Rect &rect, Colour left, Colour right, Blend blend = Blend::BLEND)
{
    FillCorners(rect, left, right, right, left, blend);
}

// The outline of a rectangle with corners of radius, clockwise from the top left.
std::vector<Point> MakeRoundedOutline(const Rect &rect, float radius)
{
    constexpr int STEPS = 5;
    radius = std::min({radius, rect.w / 2, rect.h / 2});
    const Point centres[4] = {{rect.x + rect.w - radius, rect.y + radius},
                                   {rect.x + rect.w - radius, rect.y + rect.h - radius},
                                   {rect.x + radius, rect.y + rect.h - radius},
                                   {rect.x + radius, rect.y + radius}};
    std::vector<Point> points;
    for (int corner = 0; corner < 4; corner++) {
        for (int step = 0; step <= STEPS; step++) {
            float angle = (static_cast<float>(corner) - 1 + static_cast<float>(step) / STEPS) * std::numbers::pi_v<float> / 2;
            points.push_back({centres[corner].x + radius * std::cos(angle), centres[corner].y + radius * std::sin(angle)});
        }
    }
    return points;
}

// A convex outline filled, a colour at its top and one at its bottom.
void FillOutline(const std::vector<Point> &points, Colour top, Colour bottom, Blend blend = Blend::BLEND)
{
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
        Colour colour{top.r + (bottom.r - top.r) * t, top.g + (bottom.g - top.g) * t, top.b + (bottom.b - top.b) * t, top.a + (bottom.a - top.a) * t};
        vertices.push_back({point, colour, {}});
    }
    for (int index = 1; index + 1 < static_cast<int>(points.size()); index++) {
        indexes.push_back(0);
        indexes.push_back(index);
        indexes.push_back(index + 1);
    }
    DrawTriangles(vertices, indexes, blend);
}

// A band between two closed outlines of as many points.
void StrokeOutline(const std::vector<Point> &outer, const std::vector<Point> &inner, Colour colour, Blend blend)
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

void FillRounded(const Rect &rect, float radius, Colour top, Colour bottom, Blend blend = Blend::BLEND)
{
    FillOutline(MakeRoundedOutline(rect, radius), top, bottom, blend);
}

void StrokeRounded(const Rect &rect, float radius, float width, Colour colour, Blend blend = Blend::BLEND)
{
    Rect inner{rect.x + width, rect.y + width, rect.w - 2 * width, rect.h - 2 * width};
    StrokeOutline(MakeRoundedOutline(rect, radius), MakeRoundedOutline(inner, std::max(0.0f, radius - width)), colour, blend);
}

// A soft light around a rounded rectangle: rings fading outwards, added to what is there.
void DrawGlow(const Rect &rect, float radius, Colour colour, float spread)
{
    constexpr int RINGS = 6;
    for (int ring = 0; ring < RINGS; ring++) {
        float step = spread / RINGS;
        float out = spread * static_cast<float>(ring) / RINGS + step;
        Rect around{rect.x - out, rect.y - out, rect.w + 2 * out, rect.h + 2 * out};
        StrokeRounded(around, radius + out, step, FadeColour(colour, 1.0f - static_cast<float>(ring) / RINGS), Blend::ADD);
    }
}

void FillCircle(float centreX, float centreY, float radius, Colour colour, Blend blend = Blend::BLEND)
{
    std::vector<Point> points;
    for (int step = 0; step < 24; step++) {
        float angle = static_cast<float>(step) * std::numbers::pi_v<float> / 12;
        points.push_back({centreX + radius * std::cos(angle), centreY + radius * std::sin(angle)});
    }
    FillOutline(points, colour, colour, blend);
}

// A panel: dark green glass with a green edge.
void DrawPanel(const Rect &rect)
{
    FillRounded(rect, 10, MakeColour(0x0B1A0E, 0.82f), MakeColour(0x030805, 0.9f));
    StrokeRounded(rect, 10, 1, FadeColour(GREEN, 0.45f));
}

// --- Text in SDL's debug font: 8 x 8 characters, drawn scale times as large

float MeasureText(const std::string &text, float scale)
{
    return static_cast<float>(text.size()) * 8 * scale;
}

void DrawText(float x, float y, float scale, Colour colour, const std::string &text)
{
    // The render scale scales the clip rectangle too: it is set again in the scaled coordinates, and put back.
    canvas::ClipRect clip{};
    bool clipped = canvas::GetClip(&clip);
    canvas::SetScale(scale);
    if (clipped) {
        canvas::ClipRect scaled{static_cast<int>(static_cast<float>(clip.x) / scale), static_cast<int>(static_cast<float>(clip.y) / scale),
                                static_cast<int>(static_cast<float>(clip.w) / scale), static_cast<int>(static_cast<float>(clip.h) / scale)};
        canvas::SetClip(&scaled);
    }
    canvas::DrawDebugText(x / scale, y / scale, colour, text.c_str());
    canvas::SetScale(1);
    if (clipped)
        canvas::SetClip(&clip);
}

// Text in the debug font slanted as italics: each of the font's 8 rows drawn on its own, the upper ones further right.
void DrawSlantedText(float x, float y, Colour colour, const std::string &text)
{
    for (int row = 0; row < 8; row++) {
        canvas::ClipRect band{static_cast<int>(x) - 4, static_cast<int>(y) + row, static_cast<int>(MeasureText(text, 1)) + 12, 1};
        canvas::SetClip(&band);
        DrawText(x + static_cast<float>(7 - row) * 0.35f, y, 1, colour, text);
    }
    canvas::SetClip(nullptr);
}

// Text with a dark shadow under it, readable over anything.
void DrawShadowedText(float x, float y, float scale, Colour colour, const std::string &text)
{
    DrawText(x + scale, y + scale, scale, MakeColour(0x000000, 0.8f * colour.a), text);
    DrawText(x, y, scale, colour, text);
}

// Text with a green halo: the text drawn faintly around itself (one character pixel away, at most two canvas units for
// large text), then over it.
void DrawGlowingText(float x, float y, float scale, Colour colour, Colour halo, const std::string &text)
{
    float spread = std::min(scale, 2.0f);
    for (int dx = -1; dx <= 1; dx++) {
        for (int dy = -1; dy <= 1; dy++)
            DrawText(x + static_cast<float>(dx) * spread, y + static_cast<float>(dy) * spread, scale, halo, text);
    }
    DrawText(x, y, scale, colour, text);
}

// At most characters of text; longer text ends in "..".
std::string ShortenText(const std::string &text, size_t characters)
{
    if (text.size() <= characters)
        return text;
    return characters < 3 ? text.substr(0, characters) : text.substr(0, characters - 2) + "..";
}

// Text broken into lines of at most characters, at spaces or backslashes where it can be.
std::vector<std::string> WrapText(const std::string &text, size_t characters)
{
    std::vector<std::string> lines;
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

std::string UpperCase(std::string text)
{
    for (char &character : text) {
        if (character >= 'a' && character <= 'z')
            character = static_cast<char>(character - 'a' + 'A');
    }
    return text;
}

// A section heading: a rule fading out to both sides, the heading on a dark plate in its middle.
void DrawHeading(float x, float y, float width, const std::string &heading)
{
    float ruleY = y + HEADING_H / 2;
    FillAcross(Rect{x, ruleY, width / 2, 1}, FadeColour(GREEN, 0), FadeColour(GREEN, 0.6f));
    FillAcross(Rect{x + width / 2, ruleY, width / 2, 1}, FadeColour(GREEN, 0.6f), FadeColour(GREEN, 0));
    std::string text = " " + heading + " ";
    float textWidth = MeasureText(text, 1);
    FillRounded(Rect{x + (width - textWidth) / 2 - 4, ruleY - 6, textWidth + 8, 12}, 3, MakeColour(0x07110A), MakeColour(0x07110A));
    DrawText(x + (width - textWidth) / 2, ruleY - 3, 1, LIGHT_GREEN, text);
}

// --- Controls

// How a status lamp is lit.
enum class Lamp : uint8_t {
    OFF,    // dark
    ON,     // green, with a soft glow
    AMBER,  // waiting (for an address, for the network), slowly pulsing
    RED,    // an error, with its reason under it
};

// The text under a lamp, in the lamp's colour.
Colour LampTextColour(Lamp lamp)
{
    switch (lamp) {
    case Lamp::ON:
        return LIGHT_GREEN;
    case Lamp::AMBER:
        return AMBER;
    case Lamp::RED:
        return RED;
    case Lamp::OFF:
        break;
    }
    return DIM_TEXT;
}

// A round indicator lamp centred at x, y: a bulb with a highlight, and a glow around it when lit.
void DrawLamp(float x, float y, Lamp lamp, float t)
{
    constexpr float RADIUS = 6;
    if (lamp == Lamp::OFF) {
        FillCircle(x, y, RADIUS + 1, MakeColour(0x2A3326));
        FillCircle(x, y, RADIUS, MakeColour(0x0E140D));
        FillCircle(x - 1.5f, y - 2, 2.2f, MakeColour(0xFFFFFF, 0.10f));
        return;
    }
    Colour colour = lamp == Lamp::ON ? GREEN : lamp == Lamp::RED ? MakeColour(0xFF3B2F) : AMBER;
    Colour rim = lamp == Lamp::ON ? DARK_GREEN : lamp == Lamp::RED ? MakeColour(0x7A1410) : MakeColour(0xB07A10);
    Colour centre = lamp == Lamp::ON ? LIGHT_GREEN : lamp == Lamp::RED ? MakeColour(0xFF9A8F) : MakeColour(0xFFE08A);
    float strength = lamp == Lamp::AMBER ? 0.65f + 0.35f * std::sin(t * 3) : 1.0f;
    for (int ring = 4; ring >= 1; ring--)
        FillCircle(x, y, RADIUS + 3.0f * static_cast<float>(ring), FadeColour(colour, 0.07f * strength), Blend::ADD);
    FillCircle(x, y, RADIUS + 1, FadeColour(rim, strength));
    FillCircle(x, y, RADIUS, FadeColour(colour, strength));
    FillCircle(x, y - 1, RADIUS - 2, FadeColour(centre, 0.8f * strength));
    FillCircle(x - 1.5f, y - 2.5f, 2.0f, MakeColour(0xFFFFFF, 0.75f * strength));
}

void DrawButton(float x, float y, const char *label, Colour colour)
{
    FillCircle(x + 9, y + 9, 10, FadeColour(colour, 0.25f), Blend::ADD);
    FillCircle(x + 9, y + 9, 9, colour);
    FillCircle(x + 9, y + 7, 6, MakeColour(0xFFFFFF, 0.25f));
    DrawText(x + 9 - 4 * static_cast<float>(std::strlen(label)), y + 5, 1, MakeColour(0x000000), label);
}

// BACK, LT and the like: a small grey pill with the button's name. Returns its width.
float DrawPillButton(float x, float y, const char *label)
{
    float width = MeasureText(label, 1) + 8;
    FillRounded(Rect{x, y + 2, width, 15}, 7, MakeColour(0xD8D8D8), MakeColour(0x8A8A8A));
    DrawText(x + 4, y + 6, 1, MakeColour(0x101010), label);
    return width;
}

// One hint of the legend at x: a button and what it does; returns the x after it.
float DrawHint(float x, const char *button, const std::string &label, float y = HINTS_Y)
{
    float used = 0;
    if (std::strlen(button) == 1) {
        Colour colour = button[0] == 'A' ? MakeColour(0x47C83E) : MakeColour(0xE53935);
        DrawButton(x, y, button, colour);
        used = 18;
    } else {
        used = DrawPillButton(x, y, button);
    }
    DrawText(x + used + 6, y + 5, 1, TEXT, label);
    return x + used + 6 + MeasureText(label, 1) + 18;
}

// --- The logo, the background and the scanlines

void DrawLogo(float t)
{
    if (state.logo == nullptr)
        return;
    Rect where{(state.width - LOGO_WIDTH) / 2, 2, LOGO_WIDTH, LOGO_HEIGHT};
    float fadeIn = SmoothStep(t / 0.6f);
    canvas::DrawTexture(state.logo, where, Colour{1, 1, 1, fadeIn}, Blend::BLEND);
    FillAcross(Rect{where.x + RULE_OUTER, where.y + RULE_Y, RULE_LEFT_END - RULE_OUTER, 1.4f}, FadeColour(GREEN, 0), FadeColour(GREEN, fadeIn));
    FillAcross(Rect{where.x + RULE_RIGHT_START, where.y + RULE_Y, LOGO_WIDTH - RULE_OUTER - RULE_RIGHT_START, 1.4f}, FadeColour(GREEN, fadeIn),
               FadeColour(GREEN, 0));
    // The glow the SVG's filters would give: the logo added again, a little larger, breathing.
    float breath = 0.10f + 0.06f * std::sin(t * 2.2f);
    for (float grow : {3.0f, 6.0f}) {
        Rect glow{where.x - grow, where.y - grow / 3, where.w + 2 * grow, where.h + 2 * grow / 3};
        canvas::DrawTexture(state.logo, glow, Colour{1, 1, 1, fadeIn * breath}, Blend::ADD);
    }
}

constexpr int SPARK_COUNT = 48;

struct Spark {
    float x;
    float y;
    float speed;
    float size;
    float phase;
};

Spark sparks[SPARK_COUNT];  // where each spark is, moving up
std::minstd_rand sparkRandom;

// A random number from 0 up to 1.
float RandomFraction()
{
    return std::uniform_real_distribution<float>(0.0f, 1.0f)(sparkRandom);
}

void MakeSparks()
{
    for (Spark &spark : sparks)
        spark = Spark{RandomFraction() * state.width, RandomFraction() * HEIGHT, 8 + RandomFraction() * 22, 1 + RandomFraction() * 1.6f,
                      RandomFraction() * 6.28f};
}

// A dark green gradient, a perspective grid sliding towards the viewer, and rising sparks.
void DrawBackground(float t, float dt)
{
    FillDown(Rect{0, 0, state.width, HEIGHT}, MakeColour(0x010402), MakeColour(0x061A0B), Blend::NONE);
    constexpr float HORIZON = 250;
    float vanishX = state.width / 2;
    for (int line = -14; line <= 14; line++)
        canvas::DrawLine(vanishX + static_cast<float>(line) * 6.0f, HORIZON, vanishX + static_cast<float>(line) * 70.0f, HEIGHT, FadeColour(GREEN, 0.07f),
                         Blend::ADD);
    float slide = std::fmod(t * 0.35f, 1.0f);
    for (int line = 0; line < 14; line++) {
        float depth = (static_cast<float>(line) + slide) / 14.0f;
        float y = HORIZON + (HEIGHT - HORIZON) * depth * depth;
        canvas::DrawLine(0, y, state.width, y, FadeColour(GREEN, 0.10f * depth), Blend::ADD);
    }
    FillDown(Rect{0, HORIZON - 30, state.width, 60}, MakeColour(0x8BE31F, 0), MakeColour(0x8BE31F, 0.05f), Blend::ADD);
    for (Spark &spark : sparks) {
        spark.y -= spark.speed * dt;
        if (spark.y < -4) {
            spark.y = HEIGHT + 4;
            spark.x = RandomFraction() * state.width;
        }
        float twinkle = 0.35f + 0.35f * std::sin(t * 2.5f + spark.phase);
        FillCircle(spark.x, spark.y, spark.size, FadeColour(LIGHT_GREEN, twinkle * 0.5f), Blend::ADD);
    }
}

// Scanlines over everything, and the sides darker.
void DrawScanlines()
{
    static std::vector<Rect> lines;
    if (lines.empty()) {
        for (int y = 0; y < static_cast<int>(HEIGHT); y += 3)
            lines.push_back(Rect{0, static_cast<float>(y), state.width, 1});
    }
    canvas::FillRects(lines.data(), static_cast<int>(lines.size()), Colour{0, 0, 0, 0.18f}, Blend::BLEND);
    FillAcross(Rect{0, 0, 60, HEIGHT}, MakeColour(0, 0.55f), MakeColour(0, 0));
    FillAcross(Rect{state.width - 60, 0, 60, HEIGHT}, MakeColour(0, 0), MakeColour(0, 0.55f));
}

// --- What the panels say

std::string FormatBytes(double bytes)
{
    char text[32];
    if (bytes >= 1024.0 * 1024 * 1024)
        std::snprintf(text, sizeof(text), "%.1f GB", bytes / (1024.0 * 1024 * 1024));
    else if (bytes >= 1024.0 * 1024)
        std::snprintf(text, sizeof(text), "%.1f MB", bytes / (1024.0 * 1024));
    else
        std::snprintf(text, sizeof(text), "%.0f KB", bytes / 1024.0);
    return text;
}

std::string FormatDuration(double seconds)
{
    long whole = static_cast<long>(seconds + 0.5);
    char text[32];
    if (whole >= 3600)
        std::snprintf(text, sizeof(text), "%ld:%02ld:%02ld", whole / 3600, whole / 60 % 60, whole % 60);
    else
        std::snprintf(text, sizeof(text), "%ld:%02ld", whole / 60, whole % 60);
    return text;
}

// A deploy time as the list shows it: the time of day for today's, else the date (the console's local time).
std::string FormatDeployTime(time_t deployed)
{
    SDL_DateTime then{};
    SDL_DateTime now{};
    SDL_Time current = 0;
    if (deployed <= 0 || !SDL_GetCurrentTime(&current) || !SDL_TimeToDateTime(static_cast<SDL_Time>(deployed) * SDL_NS_PER_SECOND, &then, true)
        || !SDL_TimeToDateTime(current, &now, true))
        return "";
    constexpr const char *MONTHS[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    char text[16];
    if (then.year == now.year && then.month == now.month && then.day == now.day)
        std::snprintf(text, sizeof(text), "%02d:%02d", then.hour, then.minute);
    else
        std::snprintf(text, sizeof(text), "%s %d", MONTHS[std::clamp(then.month, 1, 12) - 1], then.day);
    return text;
}

std::string FormatMac(const std::array<uint8_t, 6> &mac)
{
    char text[24];
    std::snprintf(text, sizeof(text), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return text;
}

// The console's addresses and link while the network runs, read at most once a second (zero while it does not run, the
// MAC address kept): reading them asks the network card's PHY for the link, and the network's own start (DHCP) talks
// to the PHY too, so the screen stays away from it then and asks rarely otherwise.
const xodk::network::InterfaceAddresses &NetworkAddresses()
{
    constexpr auto INTERVAL = std::chrono::seconds(1);
    ftp::NetworkState network = ftp::GetNetworkStatus().state;
    bool running = network == ftp::NetworkState::RUNNING || network == ftp::NetworkState::SERVER_FAILED;
    if (!running) {
        std::array<uint8_t, 6> mac = state.addresses.macAddress;
        state.addresses = {};
        state.addresses.macAddress = mac;
        state.addressesReadAt = {};
        return state.addresses;
    }
    Clock::time_point now = Clock::now();
    if (state.addressesReadAt == Clock::time_point{} || now - state.addressesReadAt >= INTERVAL) {
        state.addresses = xodk::network::GetAddresses();
        state.addressesReadAt = now;
    }
    return state.addresses;
}

// Whether the network runs and its card has no cable (unknown, so false, while it does not run).
bool IsCableOut()
{
    const xodk::network::InterfaceAddresses &addresses = NetworkAddresses();
    return addresses.address != xodk::network::Ipv4Address{} && !addresses.linkUp;
}

// What the screen knows of the debugger, for debugger_line.
debugger_line::Facts DebuggerFacts(const console_status::Debugger &debugger, bool loaded)
{
    return debugger_line::Facts{loaded, debugger.statusText, debugger.name, debugger.staticAddress, debugger.ownBits, IsCableOut()};
}

// The console's address while the network runs, else empty.
std::string CurrentAddress()
{
    ftp::NetworkState network = ftp::GetNetworkStatus().state;
    if (network != ftp::NetworkState::RUNNING && network != ftp::NetworkState::SERVER_FAILED)
        return "";
    return xodk::network::FormatAddress(NetworkAddresses().address);
}

const char *ExitActionName(ExitAction action)
{
    switch (action) {
    case ExitAction::DASHBOARD:
        return "DASHBOARD";
    case ExitAction::REBOOT:
        return "REBOOT";
    case ExitAction::POWER_OFF:
        return "POWER OFF";
    }
    return "";
}

Colour ColourOf(LogKind kind)
{
    switch (kind) {
    case LogKind::COMMAND:
        return DIM_TEXT;
    case LogKind::SUCCESS:
        return LIGHT_GREEN;
    case LogKind::WARNING:
        return AMBER;
    case LogKind::FAILURE:
        return RED;
    case LogKind::INFO:
        break;
    }
    return TEXT;
}

// --- The console card, beside every tab

float CardWidth()
{
    return state.width > 700 ? 262 : 200;
}

// The box right of the card, under the tabs, that each tab fills.
Rect RightBox()
{
    float x = CARD_X + CardWidth() + 12;
    return Rect{x, PANEL_Y, state.width - CARD_X - x, PANEL_H};
}

// A line under a service's name, in its colour.
struct ServiceLine {
    std::string text;
    Colour colour;
};

// One service: its lamp and name, and its lines under them; a line too long for the card ("CONNECTION: 192.0.2.10" at
// 480p) breaks after its label. Returns the y after it.
float DrawService(float x, float y, float width, const std::string &name, Lamp lamp, const std::vector<ServiceLine> &lines, float t)
{
    DrawLamp(x + 6, y + 8, lamp, t);
    DrawShadowedText(x + 20, y + 4, 1, lamp == Lamp::OFF ? DIM_TEXT : TEXT, name);
    size_t room = static_cast<size_t>((width - 22) / 8);
    float lineY = y + 18;
    for (const ServiceLine &line : lines) {
        size_t label = line.text.find(": ");
        if (line.text.size() > room && label != std::string::npos) {
            DrawText(x + 20, lineY, 1, line.colour, line.text.substr(0, label + 1));
            lineY += 12;
            DrawText(x + 20, lineY, 1, line.colour, ShortenText(line.text.substr(label + 2), room));
        } else {
            DrawText(x + 20, lineY, 1, line.colour, ShortenText(line.text, room));
        }
        lineY += 12;
    }
    return lineY + 6;
}

void DrawTransfer(float x, float *y, float width, const char *label, const TransferView &transfer)
{
    std::string speed = FormatBytes(transfer.bytesPerSecond) + "/S";
    DrawText(x, *y, 1, LIGHT_GREEN, label);
    DrawText(x + width - MeasureText(speed, 1), *y, 1, TEXT, speed);
    *y += 12;
    Rect bar{x, *y, width, 8};
    FillRounded(bar, 4, MakeColour(0x14301A), MakeColour(0x0A1A0E));
    StrokeRounded(bar, 4, 1, FadeColour(GREEN, 0.6f));
    if (transfer.total > 0) {
        float filled = width * static_cast<float>(std::clamp(static_cast<double>(transfer.done) / static_cast<double>(transfer.total), 0.0, 1.0));
        if (filled >= 8)
            FillRounded(Rect{x, *y, filled, 8}, 4, LIGHT_GREEN, DARK_GREEN);
    }
    *y += 12;
    std::string name = transfer.running > 1 ? transfer.name + " +" + std::to_string(transfer.running - 1) : transfer.name;
    std::string left = transfer.total > 0 && transfer.bytesPerSecond > 0
                           ? FormatDuration(static_cast<double>(transfer.total - transfer.done) / transfer.bytesPerSecond)
                           : "";
    size_t room = static_cast<size_t>((width - MeasureText(left, 1) - 8) / 8);
    DrawText(x, *y, 1, DIM_TEXT, ShortenText(name, room));
    DrawText(x + width - MeasureText(left, 1), *y, 1, DIM_TEXT, left);
    *y += 16;
}

void DrawCard(const View &view, const console_status::ConsoleStatus &console, float t, float slide)
{
    float width = CardWidth();
    float x = CARD_X - (1 - slide) * (width + 40);
    DrawPanel(Rect{x, CARD_Y, width, CARD_H});
    float inner = x + 12;
    float innerWidth = width - 24;
    DrawHeading(inner, CARD_Y + 4, innerWidth, "CONSOLE");
    float y = CARD_Y + 32;

    // The FTP server, which runs while the network does. Green: working; amber: waiting; red: an error, with its reason
    // (it goes back as the network retries).
    ftp::NetworkStatus network = ftp::GetNetworkStatus();
    bool up = network.state == ftp::NetworkState::RUNNING || network.state == ftp::NetworkState::SERVER_FAILED;
    bool linkUp = !IsCableOut();
    size_t clients = GetClients().size();
    Lamp ftpLamp = Lamp::AMBER;
    std::vector<ServiceLine> ftpLines;
    if (up)
        ftpLines.push_back(ServiceLine{"IP: " + CurrentAddress(), TEXT});
    if (up && !linkUp) {
        ftpLamp = Lamp::RED;
        ftpLines.push_back(ServiceLine{"NO CABLE", RED});
    } else if (network.state == ftp::NetworkState::SERVER_FAILED) {
        ftpLamp = Lamp::RED;
        ftpLines.push_back(ServiceLine{network.detail, RED});
    } else if (up) {
        ftpLamp = Lamp::ON;
        std::string clientText = clients == 0 ? "NO CLIENTS" : std::to_string(clients) + (clients == 1 ? " CLIENT" : " CLIENTS");
        ftpLines.push_back(ServiceLine{"PORT 21  " + clientText, clients == 0 ? DIM_TEXT : LIGHT_GREEN});
    } else if (network.state == ftp::NetworkState::STOPPED) {
        ftpLamp = Lamp::OFF;
        ftpLines.push_back(ServiceLine{"STOPPED", DIM_TEXT});
    } else if (IsCableOut()) {
        ftpLamp = Lamp::RED;
        ftpLines.push_back(ServiceLine{"NO CABLE, RETRYING", RED});
    } else if (!network.detail.empty()) {
        ftpLamp = Lamp::RED;
        ftpLines.push_back(ServiceLine{network.detail + ", RETRYING", RED});
    } else {
        ftpLines.push_back(ServiceLine{network.manualAddress ? "APPLYING STATIC ADDRESS" : "WAITING FOR DHCP", AMBER});
    }
    y = DrawService(inner, y, innerWidth, "FTP SERVER", ftpLamp, ftpLines, t);

    // The debugger: its address on the LAN (white, as the FTP server's, while it has one) and its serial port (green while gdb is attached over
    // it), and whether gdb is attached and over which (green lamp; amber while it waits for gdb); greyed out when disabled.
    const console_status::Debugger &debugger = console.debugger;
    debugger_line::Transports transports = debugger_line::DescribeTransports(DebuggerFacts(debugger, true));
    bool cableOut = IsCableOut();
    // The serial port is connected while a PC talks on it (VS Code's serial bridge, gdb); with the serial transport on but
    // nothing talking, not connected.
    bool serialInUse = transports.serialHost;
    std::vector<ServiceLine> debuggerLines{
        ServiceLine{"IP: " + (cableOut ? std::string("NO CABLE") : transports.address.empty() ? std::string("NOT CONNECTED") : transports.address),
                    cableOut || transports.address.empty() ? DIM_TEXT : TEXT},
        ServiceLine{std::string("SERIAL: ") + (serialInUse ? "CONNECTED" : transports.serial ? "NOT CONNECTED" : "OFF"), serialInUse ? LIGHT_GREEN : DIM_TEXT},
    };
    switch (debugger.state) {
    case console_status::DebuggerState::NONE:
        y = DrawService(inner, y, innerWidth, "DEBUGGER", Lamp::OFF, {ServiceLine{"NOT INSTALLED", DIM_TEXT}}, t);
        break;
    case console_status::DebuggerState::DISABLED:
        y = DrawService(inner, y, innerWidth, "DEBUGGER (DISABLED)", Lamp::OFF, {}, t);
        break;
    case console_status::DebuggerState::FAILED:
        y = DrawService(inner, y, innerWidth, "DEBUGGER", Lamp::RED, {ServiceLine{"FAILED TO LOAD", RED}}, t);
        break;
    case console_status::DebuggerState::INSTALLED:
        debuggerLines.push_back(ServiceLine{"INSTALLED", LIGHT_GREEN});
        y = DrawService(inner, y, innerWidth, "DEBUGGER", Lamp::ON, debuggerLines, t);
        break;
    case console_status::DebuggerState::WAITING:
        debuggerLines.push_back(ServiceLine{"GDB NOT ATTACHED", DIM_TEXT});
        y = DrawService(inner, y, innerWidth, "DEBUGGER", Lamp::AMBER, debuggerLines, t);
        break;
    case console_status::DebuggerState::CONNECTED:
        debuggerLines.push_back(ServiceLine{transports.attachedOver.empty() ? "GDB ATTACHED" : "GDB ATTACHED: " + transports.attachedOver, LIGHT_GREEN});
        y = DrawService(inner, y, innerWidth, "DEBUGGER", Lamp::ON, debuggerLines, t);
        break;
    }

    FillAcross(Rect{inner, y - 4, innerWidth, 1}, FadeColour(GREEN, 0.4f), FadeColour(GREEN, 0));
    y += 2;
    if (view.upload.running > 0 || view.download.running > 0) {
        if (view.upload.running > 0)
            DrawTransfer(inner, &y, innerWidth, "UPLOAD", view.upload);
        if (view.download.running > 0 && y < CARD_Y + CARD_H - 36)
            DrawTransfer(inner, &y, innerWidth, "DOWNLOAD", view.download);
        return;
    }
    DrawText(inner, y, 1, DIM_TEXT, ShortenText("KERNEL " + console.kernel, static_cast<size_t>(innerWidth / 8)));
    y += 12;
    DrawText(inner, y, 1, DIM_TEXT, "MAC " + FormatMac(NetworkAddresses().macAddress));
    y += 18;
    for (const console_status::DriveSpace &drive : console.drives) {
        if (y > CARD_Y + CARD_H - 16)
            break;
        std::string space = FormatBytes(static_cast<double>(drive.freeBytes)) + " FREE";
        DrawText(inner, y, 1, TEXT, std::string(1, drive.letter));
        float barX = inner + 14;
        float barWidth = innerWidth - 14 - MeasureText(space, 1) - 8;
        double used = drive.totalBytes > 0 ? 1.0 - static_cast<double>(drive.freeBytes) / static_cast<double>(drive.totalBytes) : 0;
        FillRounded(Rect{barX, y, barWidth, 7}, 3, MakeColour(0x14301A), MakeColour(0x0A1A0E));
        float filled = barWidth * static_cast<float>(used);
        if (filled >= 6)
            FillRounded(Rect{barX, y, filled, 7}, 3, used > 0.9 ? AMBER : LIGHT_GREEN, used > 0.9 ? MakeColour(0xB07A10) : DARK_GREEN);
        DrawText(inner + innerWidth - MeasureText(space, 1), y, 1, DIM_TEXT, space);
        y += 13;
    }
}

// --- The TITLES tab: the development builds

// How far text extra pixels too wide for its room is scrolled, since seconds after it was selected: it waits, scrolls to
// the end at 40 pixels a second, waits, and scrolls back.
float FindMarqueeOffset(float extra, float since)
{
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

// A section's heading at the left (with a note after it in yellow, when given), a rule fading out to its right.
void DrawSectionHeading(float x, float y, float width, const std::string &heading, const std::string &note = {})
{
    DrawText(x, y, 1, LIGHT_GREEN, heading);
    if (!note.empty())
        DrawText(x + MeasureText(heading + " ", 1), y, 1, AMBER, note);
    float textWidth = MeasureText(note.empty() ? heading : heading + " " + note, 1);
    FillAcross(Rect{x + textWidth + 8, y + 4, width - textWidth - 8, 1}, FadeColour(GREEN, 0.5f), FadeColour(GREEN, 0));
}

// A build's row: its number, its name at scale 2 (scrolling when selected and too long), its size and deploy time.
// The selection bar at y across width from x: a green band fading to the right, a bright edge and a bobbing chevron.
void DrawSelectionBar(float x, float y, float width, float height, float t)
{
    float pulse = 0.75f + 0.25f * std::sin(t * 4);
    FillAcross(Rect{x, y, width, height}, FadeColour(GREEN, 0.38f * pulse), FadeColour(GREEN, 0.04f), Blend::ADD);
    FillDown(Rect{x, y, 3, height}, PALE_GREEN, GREEN);
    float bob = 2 * std::sin(t * 6);
    FillOutline({{x - 9 + bob, y + 7}, {x - 3 + bob, y + height / 2}, {x - 9 + bob, y + height - 7}}, LIGHT_GREEN, LIGHT_GREEN);
}

// A row of the TITLES tree: smaller than the other lists' rows, so more fit.
constexpr float TITLE_ROW_H = 20;
constexpr float TITLE_NAME_SCALE = 1.5f;
constexpr float TREE_INDENT = 18;

// An open (pointing down) or closed (pointing right) folder's arrow, centred at x, y.
void DrawTreeArrow(float x, float y, bool open, Colour colour)
{
    if (open)
        FillOutline({{x - 4, y - 2}, {x + 4, y - 2}, {x, y + 3}}, colour, colour);
    else
        FillOutline({{x - 2, y - 4}, {x + 3, y}, {x - 2, y + 4}}, colour, colour);
}

// A folder's icon at x, y (its top left): a tab and a body.
void DrawFolderIcon(float x, float y, Colour colour)
{
    FillRounded(Rect{x, y, 6, 4}, 1, colour, colour);
    FillRounded(Rect{x, y + 2, 13, 9}, 2, colour, FadeColour(colour, 0.75f));
}

// An XBE's icon at x, y: a page with a folded corner.
void DrawXbeIcon(float x, float y, Colour colour)
{
    FillOutline({{x, y}, {x + 7, y}, {x + 10, y + 3}, {x + 10, y + 12}, {x, y + 12}}, colour, FadeColour(colour, 0.75f));
    FillOutline({{x + 7, y}, {x + 10, y + 3}, {x + 7, y + 3}}, MakeColour(0x0E140D), MakeColour(0x0E140D));
}

// Whether the title folder location holds subfolders.
bool HasSubfolders(const View &view, const std::string &location)
{
    for (const titles::Subfolder &subfolder : view.titleList.subfolders) {
        if (subfolder.location == location && subfolder.parent == location)
            return true;
    }
    return false;
}

// One node's row: its arrow (a folder), its icon and its name, and at the right what else it tells: a title folder's
// count, a development build's size and deploy time.
void DrawTitleNode(const View &view, const TitleNode &node, float x, float y, float width, bool selected, float t)
{
    float nodeX = x + TREE_INDENT * static_cast<float>(node.depth);
    float middle = y + TITLE_ROW_H / 2;
    Colour arrow = FadeColour(LIGHT_GREEN, selected ? 1.0f : 0.7f);
    std::string info;
    if (node.kind == TitleNodeKind::TITLE_FOLDER && node.count > 0)
        info = std::to_string(node.count) + (node.count == 1 ? " TITLE" : " TITLES");
    if (node.kind == TitleNodeKind::TITLE_FOLDER && node.count == 0 && !HasSubfolders(view, node.location))
        info = "NO TITLES";
    if (node.kind == TitleNodeKind::FOLDER && node.deploy) {
        const titles::InstalledTitle &title = view.titleList.titles[static_cast<size_t>(node.title)];
        info = FormatBytes(static_cast<double>(title.bytes)) + "  " + FormatDeployTime(title.deployed);
    }
    float infoWidth = MeasureText(info, 1);
    float textX = nodeX + 32;
    float room = x + width - infoWidth - 12 - textX;
    if (node.kind == TitleNodeKind::XBE) {
        const titles::InstalledTitle &title = view.titleList.titles[static_cast<size_t>(node.title)];
        DrawXbeIcon(nodeX + 16, middle - 6, selected ? PALE_GREEN : LIGHT_GREEN);
        std::string file = UpperCase(node.label);
        std::string name = title.certificateName.empty() ? "" : " (" + title.certificateName + ")";
        DrawText(textX - 2, middle - 4, 1, selected ? PALE_GREEN : TEXT, ShortenText(file, static_cast<size_t>(room / 8)));
        float nameX = textX - 2 + MeasureText(file, 1);
        if (!name.empty() && nameX < x + width - 40)
            DrawText(nameX, middle - 4, 1, selected ? LIGHT_GREEN : DIM_TEXT, ShortenText(name, static_cast<size_t>((x + width - nameX) / 8)));
        return;
    }
    DrawTreeArrow(nodeX + 5, middle, node.open, arrow);
    bool titleFolder = node.kind == TitleNodeKind::TITLE_FOLDER;
    DrawFolderIcon(nodeX + 13, middle - 6, titleFolder && node.deploy ? GREEN : titleFolder ? LIGHT_GREEN : FadeColour(LIGHT_GREEN, 0.7f));
    // Title folders and subfolders by their names in small capitals, titles' folders as titles, larger.
    if (titleFolder || node.kind == TitleNodeKind::SUBFOLDER) {
        std::string note = titleFolder && node.deploy ? "(DEPLOY TARGET)" : "";
        size_t characters = static_cast<size_t>(std::max(1.0f, (room - MeasureText(note, 1) - 8) / 8));
        std::string label = ShortenText(node.label, characters);
        DrawText(textX, middle - 4, 1, selected ? PALE_GREEN : LIGHT_GREEN, label);
        if (!note.empty())
            DrawText(textX + MeasureText(label + " ", 1), middle - 4, 1, AMBER, note);
    } else {
        float nameWidth = MeasureText(node.label, TITLE_NAME_SCALE);
        if (selected && nameWidth > room) {
            canvas::ClipRect clip{static_cast<int>(textX), static_cast<int>(y), static_cast<int>(room), static_cast<int>(TITLE_ROW_H)};
            canvas::SetClip(&clip);
            DrawShadowedText(textX - FindMarqueeOffset(nameWidth - room, t - state.tabSince), middle - 6, TITLE_NAME_SCALE, PALE_GREEN, node.label);
            canvas::SetClip(nullptr);
        } else {
            DrawShadowedText(textX, middle - 6, TITLE_NAME_SCALE, selected ? PALE_GREEN : TEXT,
                             ShortenText(node.label, static_cast<size_t>(std::max(1.0f, room / (8 * TITLE_NAME_SCALE)))));
        }
    }
    if (!info.empty())
        DrawText(x + width - infoWidth, middle - 4, 1, node.kind == TitleNodeKind::FOLDER ? FadeColour(GREEN, selected ? 1.0f : 0.7f) : DIM_TEXT,
                 info);
}

// The index of the selected node in nodes, 0 when it is not there.
size_t FindSelectedNode(const View &view, const std::vector<TitleNode> &nodes)
{
    for (size_t index = 0; index < nodes.size(); index++) {
        if (nodes[index].key == view.selectedNode)
            return index;
    }
    return 0;
}

// The TITLES tab: the title folders as a tree, as VS Code's XODK view shows them.
void DrawBuilds(const View &view, float t, float slide)
{
    Rect box = RightBox();
    float listWidth = box.w;
    float x = box.x + (1 - slide) * 30;
    DrawPanel(Rect{x, PANEL_Y, listWidth, PANEL_H});
    float inner = x + 14;
    float innerWidth = listWidth - 30;
    float top = PANEL_Y + 8;
    float visible = PANEL_Y + PANEL_H - 8 - top;
    std::vector<TitleNode> nodes = ListTitleNodes(view);
    if (nodes.empty())
        return;
    size_t selected = FindSelectedNode(view, nodes);
    float contentHeight = TITLE_ROW_H * static_cast<float>(nodes.size());
    float selectedTop = TITLE_ROW_H * static_cast<float>(selected);
    float wanted = std::clamp(selectedTop - visible / 2 + TITLE_ROW_H, 0.0f, std::max(0.0f, contentHeight - visible));
    state.scroll += (wanted - state.scroll) * 0.25f;
    float targetY = top + selectedTop - state.scroll;
    state.selectedY = state.selectedY < 0 ? targetY : state.selectedY + (targetY - state.selectedY) * 0.3f;

    canvas::ClipRect clip{static_cast<int>(x), static_cast<int>(top), static_cast<int>(listWidth), static_cast<int>(visible)};
    canvas::SetClip(&clip);
    DrawSelectionBar(inner, state.selectedY, innerWidth, TITLE_ROW_H, t);
    for (size_t index = 0; index < nodes.size(); index++) {
        float y = top + TITLE_ROW_H * static_cast<float>(index) - state.scroll;
        if (y > top - TITLE_ROW_H && y < top + visible)
            DrawTitleNode(view, nodes[index], inner + 8, y, innerWidth - 12, index == selected, t);
    }
    canvas::SetClip(nullptr);
    if (contentHeight > visible) {
        float thumbHeight = std::max(16.0f, visible * visible / contentHeight);
        float thumbY = top + (visible - thumbHeight) * state.scroll / (contentHeight - visible);
        FillRounded(Rect{x + listWidth - 9, top, 4, visible}, 2, MakeColour(0x1E261C), MakeColour(0x1E261C));
        FillRounded(Rect{x + listWidth - 9, thumbY, 4, thumbHeight}, 2, LIGHT_GREEN, GREEN);
    }
}

// A warning sign: a rounded triangle in colour with a dark "!", width wide, its top at x, y.
void DrawWarningSign(float x, float y, float width, Colour colour)
{
    float height = width * 0.88f;
    float centre = x + width / 2;
    FillOutline({{centre, y}, {x + width, y + height}, {x, y + height}}, colour, FadeColour(colour, 0.8f));
    FillOutline({{centre, y + 3}, {x + width - 3, y + height - 2}, {x + 3, y + height - 2}}, colour, colour);
    DrawText(centre - 4 * 1.5f, y + height * 0.35f, 1.5f, MakeColour(0x1A0505), "!");
}

// The question before a build is deleted: a framed box over the list with a warning sign and the question in red, its
// size and folder, that it cannot be undone, and the buttons; or why it cannot be.
void DrawDeleteConfirmation(const View &view, float t)
{
    if (view.deleteTitle < 0 || view.deleteTitle >= static_cast<int>(view.titleList.titles.size()))
        return;
    const titles::InstalledTitle &title = view.titleList.titles[static_cast<size_t>(view.deleteTitle)];
    Rect list = RightBox();
    float width = std::min(list.w - 40, 400.0f);
    Rect box{list.x + (list.w - width) / 2, list.y + 56, width, 112};
    FillRounded(Rect{list.x, list.y, list.w, list.h}, 10, MakeColour(0x000000, 0.55f), MakeColour(0x000000, 0.55f));
    float pulse = 0.7f + 0.3f * std::sin(t * 3.2f);
    Colour edge = view.deleteRefusal.empty() ? RED : AMBER;
    DrawGlow(box, 10, FadeColour(edge, 0.22f * pulse), 14);
    FillRounded(box, 10, MakeColour(0x1A0E0B, 0.97f), MakeColour(0x0A0504, 0.97f));
    StrokeRounded(box, 10, 2, FadeColour(edge, 0.85f));
    constexpr float SIGN_WIDTH = 22;
    size_t room = static_cast<size_t>((box.w - 24 - SIGN_WIDTH - 10) / 16);
    std::string question = "DELETE " + UpperCase(ShortenText(title.folder, room > 8 ? room - 8 : room)) + "?";
    float y = box.y + 14;
    float questionX = box.x + (box.w - MeasureText(question, 2) - SIGN_WIDTH - 10) / 2;
    DrawWarningSign(questionX, y - 2, SIGN_WIDTH, edge);
    DrawShadowedText(questionX + SIGN_WIDTH + 10, y, 2, view.deleteRefusal.empty() ? RED : AMBER, question);
    y += 26;
    std::string detail = FormatBytes(static_cast<double>(title.bytes)) + "  " + UpperCase(title.parent + "\\" + title.folder);
    detail = ShortenText(detail, static_cast<size_t>((box.w - 24) / 8));
    DrawText(box.x + (box.w - MeasureText(detail, 1)) / 2, y, 1, DIM_TEXT, detail);
    y += 14;
    std::string warning = view.deleteRefusal.empty() ? "THIS CANNOT BE UNDONE."
                                                     : ShortenText(view.deleteRefusal, static_cast<size_t>((box.w - 24) / 8));
    warning = ShortenText(warning, static_cast<size_t>((box.w - 24) / 8));
    DrawText(box.x + (box.w - MeasureText(warning, 1)) / 2, y, 1, view.deleteRefusal.empty() ? RED : AMBER, warning);
    float buttonsY = box.y + box.h - 30;
    if (view.deleteRefusal.empty()) {
        float buttonsWidth = 18 + 6 + MeasureText("YES", 1) + 18 + 18 + 6 + MeasureText("NO", 1);
        float x = DrawHint(box.x + (box.w - buttonsWidth) / 2, "A", "YES", buttonsY);
        DrawHint(x, "B", "NO", buttonsY);
    } else {
        DrawHint(box.x + (box.w - 18 - 6 - MeasureText("NO", 1)) / 2, "B", "NO", buttonsY);
    }
}

// A question over the tab (EXIT's actions ask first), as the delete box shows its: the question on one line, what
// follows from it under it in small text, A YES and B NO at the bottom; or a notice (why settings were not saved) with A
// OK; or a wait (reading the disc) with PLEASE WAIT.
void DrawQuestion(const View &view, float t)
{
    Rect panel = RightBox();
    float width = std::min(panel.w - 40, 400.0f);
    Rect box{panel.x + (panel.w - width) / 2, panel.y + 56, width, 112};
    FillRounded(Rect{panel.x, panel.y, panel.w, panel.h}, 10, MakeColour(0x000000, 0.55f), MakeColour(0x000000, 0.55f));
    float pulse = 0.7f + 0.3f * std::sin(t * 3.2f);
    DrawGlow(box, 10, FadeColour(AMBER, 0.22f * pulse), 14);
    FillRounded(box, 10, MakeColour(0x1A140B, 0.97f), MakeColour(0x0A0804, 0.97f));
    StrokeRounded(box, 10, 2, FadeColour(AMBER, 0.85f));
    // Large, a little smaller when a long name needs it (at 480p), shortened only past that.
    std::string question = UpperCase(view.question);
    float scale = std::clamp((box.w - 24) / MeasureText(question, 1), 1.5f, 2.0f);
    question = ShortenText(question, static_cast<size_t>((box.w - 24) / (8 * scale)));
    float y = box.y + 14;
    DrawShadowedText(box.x + (box.w - MeasureText(question, scale)) / 2, y, scale, PALE_GREEN, question);
    // The detail in small text, on a second line when it is too long for one.
    if (!view.questionDetail.empty()) {
        float lineY = y + 26;
        std::vector<std::string> lines = WrapText(UpperCase(view.questionDetail), static_cast<size_t>((box.w - 24) / 8));
        for (size_t index = 0; index < lines.size() && index < 2; index++) {
            DrawText(box.x + (box.w - MeasureText(lines[index], 1)) / 2, lineY, 1, DIM_TEXT, lines[index]);
            lineY += 11;
        }
    }
    float buttonsY = box.y + box.h - 30;
    // A wait: PLEASE WAIT in the body at the title's size, until the dash ends it.
    if (view.questionIsWait) {
        DrawText(box.x + (box.w - MeasureText("PLEASE WAIT", scale)) / 2, box.y + 56, scale, DIM_TEXT, "PLEASE WAIT");
        return;
    }
    if (view.questionIsNotice) {
        DrawHint(box.x + (box.w - 18 - 6 - MeasureText("OK", 1)) / 2, "A", "OK", buttonsY);
        return;
    }
    float buttonsWidth = 18 + 6 + MeasureText("YES", 1) + 18 + 18 + 6 + MeasureText("NO", 1);
    float x = DrawHint(box.x + (box.w - buttonsWidth) / 2, "A", "YES", buttonsY);
    DrawHint(x, "B", "NO", buttonsY);
}

// --- The subtitle, the tabs and the legend

// Under the logo, two lines: the console's own address, which FTP and titles use ("FTP: A.B.C.D"), and the debugger's,
// which has a network card address of its own ("DEBUGGER: oxos-gdb.local / A.B.C.D", or why there is none). Until the console
// has an address, what its network is doing instead, flashing amber.
void DrawSubtitle(const console_status::ConsoleStatus &console, float t)
{
    float appear = SmoothStep((t - 0.2f) / 0.5f);
    std::string address = CurrentAddress();
    ftp::NetworkStatus network = ftp::GetNetworkStatus();
    // No address: why, steady, when a start failed (it goes on retrying), else what it waits for, flashing.
    bool failed = address.empty() && (!network.detail.empty() || IsCableOut());
    if (address.empty() && !failed) {
        float blink = 0.55f + 0.45f * std::sin(t * 5);
        const char *text = network.manualAddress ? "APPLYING STATIC ADDRESS..." : "WAITING FOR DHCP...";
        DrawGlowingText((state.width - MeasureText(text, 2)) / 2, LOGO_HEIGHT + 6, 2, FadeColour(AMBER, appear * blink),
                        FadeColour(AMBER, 0.12f * appear * blink), text);
        return;
    }
    constexpr float SCALE = 1.5f;
    const console_status::Debugger &debugger = console.debugger;
    bool loaded = debugger.state == console_status::DebuggerState::WAITING || debugger.state == console_status::DebuggerState::CONNECTED
                  || debugger.state == console_status::DebuggerState::INSTALLED;
    std::string ftpLine = "FTP: " + (!failed ? address : IsCableOut() ? std::string("NO CABLE") : network.detail);
    std::string lines[] = {ftpLine, debugger_line::Describe(DebuggerFacts(debugger, loaded))};
    float y = LOGO_HEIGHT + 3;
    for (const std::string &line : lines) {
        bool first = &line == &lines[0];
        Colour colour = first && failed ? AMBER : loaded || first ? PALE_GREEN : DIM_TEXT;
        DrawGlowingText((state.width - MeasureText(line, SCALE)) / 2, y, SCALE, FadeColour(colour, appear), FadeColour(GREEN, 0.12f * appear), line);
        y += 14;
    }
}

// A tab's name; at 480p the shorter ones, so five fit.
const char *TabName(Tab tab)
{
    bool wide = state.width > 700;
    switch (tab) {
    case Tab::TITLES:
        return "TITLES";
    case Tab::ADDRESS:
        return "IP ADDRESS";
    case Tab::EXTENSIONS:
        return "EXTENSIONS";
    case Tab::LOG:
        return wide ? "ACTIVITY LOG" : "LOG";
    case Tab::EXIT:
        return "EXIT";
    }
    return "";
}

// The tabs: dark plates edged in green, the selected one lit as the trainers' START GAME button (a green gradient with a
// glow, dark text) sliding to where it is; the triggers that switch them at both ends.
void DrawTabs(const View &view, float t)
{
    Rect box = RightBox();
    float left = box.x + MeasureText("LT", 1) + 14;
    float right = box.x + box.w - MeasureText("RT", 1) - 14;
    DrawPillButton(box.x, TABS_Y + 1, "LT");
    DrawPillButton(right + 6, TABS_Y + 1, "RT");
    // Each tab as wide as its name and an equal share of the room left, so long names fit at 480p.
    constexpr float GAP = 4;
    float names = 0;
    for (int index = 0; index < TAB_COUNT; index++)
        names += MeasureText(TabName(static_cast<Tab>(index)), 1);
    float extra = (right - left - GAP * (TAB_COUNT - 1) - names) / TAB_COUNT;
    std::array<Rect, TAB_COUNT> plates{};
    float x = left;
    for (int index = 0; index < TAB_COUNT; index++) {
        float width = MeasureText(TabName(static_cast<Tab>(index)), 1) + extra;
        plates[static_cast<size_t>(index)] = Rect{x, TABS_Y, width, TABS_H};
        x += width + GAP;
    }
    const Rect &selected = plates[static_cast<size_t>(view.tab)];
    state.tabX = state.tabX < 0 ? selected.x : state.tabX + (selected.x - state.tabX) * 0.3f;
    state.tabWidth = state.tabWidth < 0 ? selected.w : state.tabWidth + (selected.w - state.tabWidth) * 0.3f;
    for (const Rect &plate : plates) {
        FillRounded(plate, 6, MakeColour(0x14301A, 0.9f), MakeColour(0x0A1A0E, 0.9f));
        StrokeRounded(plate, 6, 1, FadeColour(GREEN, 0.45f));
    }
    float pulse = 0.7f + 0.3f * std::sin(t * 3.2f);
    Rect lit{state.tabX, TABS_Y, state.tabWidth, TABS_H};
    DrawGlow(lit, 6, FadeColour(GREEN, 0.25f * pulse), 10);
    FillRounded(lit, 6, LIGHT_GREEN, DARK_GREEN);
    FillRounded(Rect{lit.x + 2, lit.y + 2, lit.w - 4, lit.h / 2 - 2}, 5, MakeColour(0xFFFFFF, 0.28f), MakeColour(0xFFFFFF, 0.06f));
    for (int index = 0; index < TAB_COUNT; index++) {
        const char *name = TabName(static_cast<Tab>(index));
        const Rect &plate = plates[static_cast<size_t>(index)];
        float nameX = plate.x + (plate.w - MeasureText(name, 1)) / 2;
        if (index == static_cast<int>(view.tab))
            DrawText(nameX, TABS_Y + 6, 1, MakeColour(0x061204), name);
        else
            DrawText(nameX, TABS_Y + 6, 1, LIGHT_GREEN, name);
    }
}

// The legend: the triggers switch tabs, A selects, BACK reboots; while an address is edited, how to edit it. The dash's
// version at the right, under the tabs' box.
void DrawLegend(const View &view)
{
    std::string version = std::string("XODK DASH ") + VERSION;
    Rect box = RightBox();
    DrawText(box.x + box.w - MeasureText(version, 1), HINTS_Y + 5, 1, FadeColour(GREEN, 0.6f), version);
    float x = 30;
    if (view.tab == Tab::ADDRESS && view.address.editing) {
        x = DrawHint(x, "LEFT RIGHT", "OCTET");
        x = DrawHint(x, "UP DOWN", "VALUE");
        x = DrawHint(x, "A", "DONE");
        DrawHint(x, "B", "CANCEL");
        return;
    }
    if (!view.question.empty() && view.questionIsWait)
        return;
    if (!view.question.empty() && view.questionIsNotice) {
        DrawHint(x, "A", "OK");
        return;
    }
    if (!view.question.empty()) {
        x = DrawHint(x, "A", "YES");
        DrawHint(x, "B", "NO");
        return;
    }
    if (view.tab == Tab::TITLES && view.confirmingDelete) {
        if (view.deleteRefusal.empty())
            x = DrawHint(x, "A", "YES");
        DrawHint(x, "B", "NO");
        return;
    }
    x = DrawHint(x, "LT RT", "TABS");
    if (view.tab == Tab::TITLES) {
        std::vector<TitleNode> nodes = ListTitleNodes(view);
        if (!nodes.empty()) {
            const TitleNode &node = nodes[FindSelectedNode(view, nodes)];
            x = DrawHint(x, "A", node.kind == TitleNodeKind::XBE ? "LAUNCH" : node.open ? "CLOSE" : "OPEN");
            if (node.deploy && (node.kind == TitleNodeKind::FOLDER || node.kind == TitleNodeKind::XBE))
                x = DrawHint(x, "B", "DELETE");
        }
    } else {
        x = DrawHint(x, "A", "SELECT");
    }
    x = DrawHint(x, "START", "LAUNCH DISC");
    DrawHint(x, "BACK", "REBOOT");
}

// --- The IP ADDRESS tab

constexpr const char *ADDRESS_LABELS[] = {"ADDRESS", "MASK", "GATEWAY", "DNS 1", "DNS 2"};

// An address with three digits in every octet, as the editor shows it: "192.000.002.010".
std::string FormatPaddedAddress(const xodk::network::Ipv4Address &address)
{
    char text[20];
    std::snprintf(text, sizeof(text), "%03u.%03u.%03u.%03u", address.octets[0], address.octets[1], address.octets[2], address.octets[3]);
    return text;
}


// Two choices as pills at x, y (a row's top): the chosen one lit green, the highlighted one (A chooses it; -1 for none)
// ringed. Returns the x after them.
float DrawChoicePills(float x, float y, const char *first, const char *second, int chosen, int highlighted, float t)
{
    const char *names[] = {first, second};
    for (int index = 0; index < 2; index++) {
        Rect pill{x, y + 3, MeasureText(names[index], 1) + 20, 18};
        if (index == highlighted) {
            float pulse = 0.6f + 0.4f * std::sin(t * 4);
            Rect ring{pill.x - 3, pill.y - 3, pill.w + 6, pill.h + 6};
            DrawGlow(ring, 12, FadeColour(GREEN, 0.3f * pulse), 8);
            StrokeRounded(ring, 12, 2, FadeColour(PALE_GREEN, pulse));
        }
        if (index == chosen) {
            FillRounded(pill, 9, LIGHT_GREEN, DARK_GREEN);
            DrawText(pill.x + 10, y + 8, 1, MakeColour(0x061204), names[index]);
        } else {
            FillRounded(pill, 9, MakeColour(0x1E261C), MakeColour(0x2C3829));
            StrokeRounded(pill, 9, 1, FadeColour(METAL, 0.8f));
            DrawText(pill.x + 10, y + 8, 1, DIM_TEXT, names[index]);
        }
        x += pill.w + 12;
    }
    return x;
}

// An address in the editor's padded form; while it is edited, the octet being changed lit on a green plate with arrows
// above and below it.
void DrawAddressValue(const xodk::network::Ipv4Address &address, float x, float y, bool manual, bool selected, bool editing, int editedOctet)
{
    std::string text = FormatPaddedAddress(address);
    if (selected && editing) {
        float octetX = x + MeasureText("000.", 2) * static_cast<float>(editedOctet);
        Rect plate{octetX - 3, y + 1, MeasureText("000", 2) + 6, ROW_H - 2};
        DrawGlow(plate, 4, FadeColour(GREEN, 0.3f), 8);
        FillRounded(plate, 4, LIGHT_GREEN, DARK_GREEN);
        float arrowX = octetX + MeasureText("000", 2) / 2;
        FillOutline({{arrowX, y - 5}, {arrowX + 5, y - 1}, {arrowX - 5, y - 1}}, LIGHT_GREEN, LIGHT_GREEN);
        FillOutline({{arrowX - 5, y + ROW_H + 1}, {arrowX + 5, y + ROW_H + 1}, {arrowX, y + ROW_H + 5}}, LIGHT_GREEN, LIGHT_GREEN);
        for (int octet = 0; octet < 4; octet++) {
            std::string part = text.substr(static_cast<size_t>(octet) * 4, octet < 3 ? 4 : 3);
            float partX = x + MeasureText("000.", 2) * static_cast<float>(octet);
            DrawShadowedText(partX, y + 4, 2, octet == editedOctet ? MakeColour(0x061204) : PALE_GREEN, part);
        }
        return;
    }
    DrawShadowedText(x, y + 4, 2, manual ? (selected ? PALE_GREEN : TEXT) : DIM_TEXT, text);
}

// A button in the trainers' START GAME style: lit and pulsing while highlighted, else a green frame.
void DrawBoxButton(const Rect &button, const char *label, bool lit, float t)
{
    float scale = MeasureText(label, 2) <= button.w - 16 ? 2 : 1;
    float labelX = button.x + (button.w - MeasureText(label, scale)) / 2;
    float labelY = button.y + (button.h - 8 * scale) / 2;
    if (lit) {
        float pulse = 0.7f + 0.3f * std::sin(t * 3.2f);
        DrawGlow(button, 8, FadeColour(GREEN, 0.28f * pulse), 12);
        FillRounded(button, 8, LIGHT_GREEN, DARK_GREEN);
        FillRounded(Rect{button.x + 2, button.y + 2, button.w - 4, button.h / 2 - 2}, 7, MakeColour(0xFFFFFF, 0.28f), MakeColour(0xFFFFFF, 0.06f));
        DrawText(labelX, labelY, scale, MakeColour(0x061204), label);
    } else {
        FillRounded(button, 8, MakeColour(0x14301A), MakeColour(0x0A1A0E));
        StrokeRounded(button, 8, 2, FadeColour(GREEN, 0.7f));
        DrawGlowingText(labelX, labelY, scale, LIGHT_GREEN, FadeColour(GREEN, 0.15f), label);
    }
}

// APPLY and RESET side by side while changes are pending, else the button alone names (none when it is empty);
// highlighted is the lit column, -1 for none.
void DrawButtonRow(float x, float y, float width, const char *alone, bool pending, int highlighted, float t)
{
    constexpr float HEIGHT_OF_BUTTON = ROW_H + 4;
    if (!pending) {
        if (alone[0] != '\0')
            DrawBoxButton(Rect{x, y, width, HEIGHT_OF_BUTTON}, alone, highlighted >= 0, t);
        return;
    }
    float half = (width - 10) / 2;
    DrawBoxButton(Rect{x, y, half, HEIGHT_OF_BUTTON}, "APPLY", highlighted == FIRST_COLUMN, t);
    DrawBoxButton(Rect{x + half + 10, y, half, HEIGHT_OF_BUTTON}, "RESET", highlighted == SECOND_COLUMN, t);
}

// One labelled row of the tab; the selected one carries the bar.
void DrawAddressRow(const AddressEditor &editor, int row, float x, float y, float width, float t)
{
    bool selected = editor.row == row;
    if (row == BUTTONS_ROW) {
        DrawButtonRow(x, y + 2, width, "RESTART NETWORK", IsChanged(editor), selected ? editor.column : -1, t);
        return;
    }
    if (selected && !editor.editing)
        DrawSelectionBar(x, y, width, ROW_H, t);
    float valueX = x + 80;
    Colour labelColour = selected ? PALE_GREEN : DIM_TEXT;
    if (row == MODE_ROW || row == DEBUGGER_MODE_ROW) {
        bool manual = row == MODE_ROW ? editor.values.manual : editor.debugger.manual;
        DrawText(x + 12, y + 9, 1, labelColour, "MODE");
        DrawChoicePills(valueX, y, "DHCP", "STATIC", manual ? SECOND_COLUMN : FIRST_COLUMN, selected ? editor.column : -1, t);
        return;
    }
    if (row == DEBUGGER_ADDRESS_ROW) {
        DrawText(x + 12, y + 9, 1, labelColour, "ADDRESS");
        DrawAddressValue(editor.debugger.address, valueX, y, editor.debugger.manual, selected, editor.editing, editor.octet);
        return;
    }
    int index = row - FIRST_ADDRESS_ROW;
    DrawText(x + 12, y + 9, 1, labelColour, ADDRESS_LABELS[index]);
    DrawAddressValue(editor.values.addresses[static_cast<size_t>(index)], valueX, y, editor.values.manual, selected, editor.editing, editor.octet);
}

}  // namespace

std::string TitleNodeKey(const std::string &location, const std::string &path)
{
    std::string key = location;
    if (!path.empty()) {
        size_t start = path.size() > location.size() && path[location.size()] == '\\' ? location.size() + 1 : location.size();
        key += ">" + path.substr(std::min(start, path.size()));
    }
    for (char &character : key) {
        if (character >= 'A' && character <= 'Z')
            character = static_cast<char>(character - 'A' + 'a');
    }
    return key;
}

namespace {

// Adds the nodes under the open folder container (a title folder or a subfolder) at depth: its subfolders first, then its
// titles' folders, each followed by what is in it when it is open. Returns how many titles' folders container holds.
int AddFolderNodes(const View &view, const std::string &location, const std::string &container, int depth, bool deploy,
                   std::vector<TitleNode> &nodes)
{
    const titles::TitleList &list = view.titleList;
    for (const titles::Subfolder &subfolder : list.subfolders) {
        if (subfolder.location != location || !settings::IsSameFolder(subfolder.parent, container))
            continue;
        std::string key = TitleNodeKey(location, subfolder.path);
        bool open = view.openFolders.contains(key);
        nodes.push_back(TitleNode{TitleNodeKind::SUBFOLDER, depth, key, subfolder.name, -1, open, deploy, 0, subfolder.path, location});
        if (open)
            AddFolderNodes(view, location, subfolder.path, depth + 1, deploy, nodes);
    }
    // A folder's XBEs come together (titles::ListFolder).
    int titleFolders = 0;
    for (size_t index = 0; index < list.titles.size();) {
        const titles::InstalledTitle &first = list.titles[index];
        size_t end = index + 1;
        while (end < list.titles.size() && list.titles[end].location == first.location && list.titles[end].parent == first.parent &&
               list.titles[end].folder == first.folder)
            end++;
        if (first.location == location && settings::IsSameFolder(first.parent, container)) {
            titleFolders++;
            std::string folderPath = first.parent + "\\" + first.folder;
            std::string folderKey = TitleNodeKey(location, folderPath);
            bool folderOpen = view.openFolders.contains(folderKey);
            nodes.push_back(TitleNode{TitleNodeKind::FOLDER, depth, folderKey, first.folder, static_cast<int>(index), folderOpen, deploy,
                                      static_cast<int>(end - index), folderPath, location});
            for (size_t xbe = index; folderOpen && xbe < end; xbe++) {
                const titles::InstalledTitle &title = list.titles[xbe];
                nodes.push_back(TitleNode{TitleNodeKind::XBE, depth + 1, TitleNodeKey(location, title.path), title.file, static_cast<int>(xbe),
                                          false, deploy, 0, title.path, location});
            }
        }
        index = end;
    }
    return titleFolders;
}

}  // namespace

std::vector<TitleNode> ListTitleNodes(const View &view)
{
    std::vector<TitleNode> nodes;
    const settings::DashSettings dashSettings = settings::Get();
    for (const std::string &location : dashSettings.titleFolders) {
        bool deploy = dashSettings.IsDeployFolder(location);
        std::string locationKey = TitleNodeKey(location);
        bool open = view.openFolders.contains(locationKey);
        size_t heading = nodes.size();
        nodes.push_back(TitleNode{TitleNodeKind::TITLE_FOLDER, 0, locationKey, location, -1, open, deploy, 0, location, location});
        // A closed title folder still counts its titles: its nodes are made, then dropped.
        int count = AddFolderNodes(view, location, location, 1, deploy, nodes);
        nodes[heading].count = count;
        if (!open)
            nodes.resize(heading + 1);
    }
    return nodes;
}

bool IsAddressRowShown(const AddressEditor &editor, int row)
{
    return editor.showDebugger || (row != DEBUGGER_MODE_ROW && row != DEBUGGER_ADDRESS_ROW);
}

bool IsAddressRowSelectable(const AddressEditor &editor, int row)
{
    if (!IsAddressRowShown(editor, row))
        return false;
    if (row == DEBUGGER_ADDRESS_ROW)
        return editor.debugger.manual;
    if (row >= FIRST_ADDRESS_ROW && row < FIRST_ADDRESS_ROW + address_settings::ADDRESS_COUNT)
        return editor.values.manual;
    return true;
}

bool IsWantedOn(const View &view, const extensions::Extension &extension)
{
    auto choice = view.extensionChoices.find(extension.name);
    return choice != view.extensionChoices.end() ? choice->second : extensions::IsEnabled(extension);
}

bool HasExtensionChanges(const View &view, const std::vector<extensions::Extension> &list)
{
    for (const extensions::Extension &extension : list) {
        if (extensions::CanSwitch(extension) && IsWantedOn(view, extension) != extensions::IsEnabled(extension))
            return true;
    }
    return false;
}

namespace {

// Two sections: the FTP server's address (the console's own, which titles use too) and, when oxos_gdb is installed, the
// debugger's; then APPLY and RESET while changes are pending, else RESTART NETWORK.
void DrawAddressTab(const View &view, float t)
{
    constexpr float ROW_STEP = 22;
    const AddressEditor &editor = view.address;
    Rect box = RightBox();
    DrawPanel(box);
    float inner = box.x + 22;
    float innerWidth = box.w - 36;
    DrawSectionHeading(inner, PANEL_Y + 10, innerWidth, "FTP SERVER");
    float y = PANEL_Y + 24;
    for (int row = 0; row < ADDRESS_ROW_COUNT; row++) {
        if (!IsAddressRowShown(editor, row))
            continue;
        if (row == DEBUGGER_MODE_ROW) {
            y += 6;
            DrawSectionHeading(inner, y, innerWidth, "DEBUGGER");
            y += 14;
        }
        // The buttons are taller than a row: a little room above them.
        if (row == BUTTONS_ROW)
            y += 10;
        DrawAddressRow(editor, row, inner, y, innerWidth, t);
        y += ROW_STEP;
    }
}

// --- The EXTENSIONS tab

// An extension's state in words, with its lamp: LOADED, DISABLED, FAILED: reason, NOT INSTALLED.
std::string DescribeExtension(const extensions::Extension &extension, bool reported, Lamp *lamp)
{
    uint32_t state = extension.state;
    bool debugger = extension.name == extensions::DEBUGGER_NAME;
    if ((state & extensions::FAILED) != 0) {
        *lamp = Lamp::RED;
        return std::string("FAILED: ") + extensions::DescribeReason(extension.reason);
    }
    if ((state & extensions::LOADED) != 0) {
        *lamp = debugger && (state & extensions::GDB_ATTACHED) == 0 ? Lamp::AMBER : Lamp::ON;
        return "LOADED";
    }
    if ((state & extensions::INSTALLED) == 0) {
        *lamp = Lamp::OFF;
        return "NOT INSTALLED";
    }
    if ((state & extensions::LISTED) == 0) {
        *lamp = Lamp::OFF;
        return "DISABLED, NOT LISTED";
    }
    if ((state & extensions::ENABLED) == 0) {
        *lamp = Lamp::OFF;
        return "DISABLED";
    }
    // Enabled and there: on a kernel that reports nothing more, as far as the files can tell.
    *lamp = reported ? Lamp::AMBER : Lamp::ON;
    return reported ? "ENABLED" : "ENABLED (THIS KERNEL TELLS NO MORE)";
}

// The extension's own bits in words: oxos_gdb's by name, another's as hex until it documents them.
std::string DescribeOwnBits(const extensions::Extension &extension)
{
    uint32_t own = extension.state & extensions::OWN_BITS;
    if (own == 0)
        return "";
    if (extension.name != extensions::DEBUGGER_NAME) {
        char text[24];
        std::snprintf(text, sizeof(text), "BITS %08lX", static_cast<unsigned long>(own));
        return text;
    }
    std::string words;
    auto add = [&words](const char *word) {
        words += (words.empty() ? "" : ", ") + std::string(word);
    };
    if ((own & extensions::GDB_NETWORK) != 0)
        add("NETWORK");
    if ((own & extensions::GDB_SERIAL) != 0)
        add("SERIAL");
    if ((own & extensions::GDB_SERIAL_HOST) != 0)
        add("PC ON SERIAL");
    if ((own & extensions::GDB_WAIT_FOR_GDB) != 0)
        add("WAITS FOR GDB");
    if ((own & extensions::GDB_ATTACHED) != 0)
        add((own & extensions::GDB_ON_SERIAL) != 0    ? "GDB ATTACHED OVER SERIAL"
            : (own & extensions::GDB_ON_NETWORK) != 0 ? "GDB ATTACHED OVER LAN"
                                                      : "GDB ATTACHED");
    return words;
}

// A radio button at x, y with its label after it: filled when on (green for a choice that turns something on, grey for
// one that turns it off), ringed while highlighted (A picks it). Returns the x after it.
float DrawRadio(float x, float y, const char *label, bool on, bool green, bool highlighted, bool usable, float t)
{
    constexpr float RADIUS = 6;
    float centreX = x + RADIUS;
    float centreY = y + 4;
    if (highlighted) {
        float pulse = 0.6f + 0.4f * std::sin(t * 4);
        FillCircle(centreX, centreY, RADIUS + 6, FadeColour(GREEN, 0.25f * pulse), Blend::ADD);
        FillCircle(centreX, centreY, RADIUS + 3, FadeColour(PALE_GREEN, pulse));
        FillCircle(centreX, centreY, RADIUS + 1.5f, MakeColour(0x0E140D));
    }
    Colour rim = usable ? (on && green ? GREEN : METAL) : MakeColour(0x2A3326);
    FillCircle(centreX, centreY, RADIUS, rim);
    FillCircle(centreX, centreY, RADIUS - 1.5f, MakeColour(0x0E140D));
    if (on)
        FillCircle(centreX, centreY, RADIUS - 3, usable && green ? LIGHT_GREEN : METAL);
    Colour labelColour = !usable ? FadeColour(DIM_TEXT, 0.5f) : on && green ? PALE_GREEN : on ? TEXT : DIM_TEXT;
    DrawText(x + 2 * RADIUS + 5, y, 1, labelColour, label);
    return x + 2 * RADIUS + 5 + MeasureText(label, 1) + 14;
}

// The extensions in the kernel's order, each with its lamp, state and ON and OFF radio buttons (not for one whose file
// is missing); APPLY and RESET under them while a radio button differs from oxos_extensions.ini.
void DrawExtensionsTab(const View &view, const console_status::ConsoleStatus &console, float t)
{
    constexpr float ROW = 36;
    constexpr float BUTTONS_H = ROW_H + 4;
    Rect box = RightBox();
    DrawPanel(box);
    float inner = box.x + 14;
    float innerWidth = box.w - 30;
    size_t room = static_cast<size_t>(innerWidth / 8);
    const std::vector<extensions::Extension> &list = console.extensions;
    DrawHeading(inner, PANEL_Y + 4, innerWidth, "EXTENSIONS  " + std::to_string(list.size()));
    float top = PANEL_Y + 6 + HEADING_H + 4;
    if (list.empty())
        return;
    bool pending = HasExtensionChanges(view, list);
    float bottom = PANEL_Y + PANEL_H - 8 - (pending ? BUTTONS_H + 10 : 0);
    float visible = bottom - top;
    int count = static_cast<int>(list.size());
    int selected = std::clamp(view.extensionSelected, 0, pending ? count : count - 1);
    float contentHeight = ROW * static_cast<float>(list.size());
    float wanted = std::clamp(ROW * static_cast<float>(std::min(selected, count - 1)) - visible / 2 + ROW, 0.0f,
                              std::max(0.0f, contentHeight - visible));
    state.extensionScroll += (wanted - state.extensionScroll) * 0.25f;
    float radiosWidth = 2 * (12 + 5 + 14) + MeasureText("ON", 1) + MeasureText("OFF", 1);
    float radiosX = inner + innerWidth - radiosWidth + 10;
    canvas::ClipRect clip{static_cast<int>(box.x), static_cast<int>(top), static_cast<int>(box.w), static_cast<int>(visible)};
    canvas::SetClip(&clip);
    for (size_t index = 0; index < list.size(); index++) {
        const extensions::Extension &extension = list[index];
        float y = top + ROW * static_cast<float>(index) - state.extensionScroll;
        if (y < top - ROW || y > top + visible)
            continue;
        bool rowSelected = static_cast<int>(index) == selected;
        if (rowSelected)
            DrawSelectionBar(inner, y, innerWidth, ROW - 2, t);
        Lamp lamp = Lamp::OFF;
        std::string status = DescribeExtension(extension, console.extensionsReported, &lamp);
        DrawLamp(inner + 16, y + 9, lamp, t);
        std::string version = extension.version.empty() ? "" : "V" + UpperCase(extension.version);
        float versionRoom = version.empty() ? 0 : MeasureText(version, 1) + 8;
        float nameRoom = radiosX - (inner + 28) - versionRoom - 8;
        std::string name = ShortenText(extension.name, static_cast<size_t>(std::max(1.0f, nameRoom / 16)));
        DrawShadowedText(inner + 28, y + 2, 2, lamp == Lamp::OFF ? DIM_TEXT : TEXT, name);
        if (!version.empty())
            DrawText(inner + 28 + MeasureText(name, 2) + 8, y + 8, 1, DIM_TEXT, version);
        bool usable = extensions::CanSwitch(extension);
        bool on = IsWantedOn(view, extension);
        int highlighted = rowSelected && usable ? view.extensionColumn : -1;
        float x = DrawRadio(radiosX, y + 4, "ON", on, true, highlighted == FIRST_COLUMN, usable, t);
        DrawRadio(x, y + 4, "OFF", !on, false, highlighted == SECOND_COLUMN, usable, t);
        std::string detail = status;
        std::string bits = DescribeOwnBits(extension);
        if (!bits.empty())
            detail += "  " + bits;
        if ((extension.state & extensions::LOADED) != 0 && extension.imageSize != 0) {
            char where[40];
            std::snprintf(where, sizeof(where), "  AT %08lX, %lu KB", static_cast<unsigned long>(extension.base),
                          static_cast<unsigned long>((extension.imageSize + 1023) / 1024));
            detail += where;
        }
        DrawText(inner + 28, y + 21, 1, LampTextColour(lamp), ShortenText(detail, room - 4));
    }
    canvas::SetClip(nullptr);
    if (pending)
        DrawButtonRow(inner + 8, bottom + 6, innerWidth - 8, "", true, selected == count ? view.extensionColumn : -1, t);
}

// --- The ACTIVITY LOG and EXIT tabs

void DrawLogTab(const View &view)
{
    Rect panel = RightBox();
    DrawPanel(panel);
    std::string heading = "ACTIVITY  " + std::to_string(GetLogLineCount()) + " LINES";
    if (view.logScroll > 0)
        heading += "  (" + std::to_string(view.logScroll) + " BACK)";
    DrawHeading(panel.x + 12, panel.y + 4, panel.w - 24, heading);
    float lineHeight = 11;
    float top = panel.y + 30;
    state.logLinesShown = static_cast<size_t>((panel.y + panel.h - 8 - top) / lineHeight);
    size_t room = static_cast<size_t>((panel.w - 24 - 72) / 8);
    float y = top;
    for (const LogLine &line : GetLogLines(state.logLinesShown, view.logScroll)) {
        DrawText(panel.x + 12, y, 1, FadeColour(GREEN, 0.6f), line.time);
        DrawText(panel.x + 12 + 72, y, 1, ColourOf(line.kind), ShortenText(line.text, room));
        y += lineHeight;
    }
}

// Three large buttons in the trainers' START GAME style, the selected one lit with a sweeping shine.
void DrawExitTab(const View &view, float t)
{
    Rect panel = RightBox();
    DrawPanel(panel);
    float buttonWidth = std::min(400.0f, panel.w - 60);
    float x = panel.x + (panel.w - buttonWidth) / 2;
    float buttonHeight = 46;
    float y = PANEL_Y + 26;
    for (int index = 0; index < EXIT_ACTION_COUNT; index++) {
        auto action = static_cast<ExitAction>(index);
        bool selected = index == view.exitSelected;
        Rect button{x, y, buttonWidth, buttonHeight};
        const char *label = ExitActionName(action);
        float labelX = x + (buttonWidth - MeasureText(label, 3)) / 2 + 14;
        float labelY = y + (buttonHeight - 24) / 2;
        if (selected) {
            float pulse = 0.7f + 0.3f * std::sin(t * 3.2f);
            DrawGlow(button, 8, FadeColour(GREEN, 0.28f * pulse), 16);
            FillRounded(button, 8, LIGHT_GREEN, DARK_GREEN);
            FillRounded(Rect{x + 2, y + 2, buttonWidth - 4, buttonHeight / 2 - 2}, 7, MakeColour(0xFFFFFF, 0.28f), MakeColour(0xFFFFFF, 0.06f));
            float sweep = std::fmod(t * 0.6f, 1.6f) * buttonWidth;
            canvas::ClipRect clip{static_cast<int>(x), static_cast<int>(y), static_cast<int>(buttonWidth), static_cast<int>(buttonHeight)};
            canvas::SetClip(&clip);
            FillAcross(Rect{x + sweep - 60, y, 60, buttonHeight}, MakeColour(0xFFFFFF, 0), MakeColour(0xFFFFFF, 0.35f), Blend::ADD);
            FillAcross(Rect{x + sweep, y, 60, buttonHeight}, MakeColour(0xFFFFFF, 0.35f), MakeColour(0xFFFFFF, 0), Blend::ADD);
            canvas::SetClip(nullptr);
            FillOutline({{labelX - 30, labelY + 2}, {labelX - 12, labelY + 12}, {labelX - 30, labelY + 22}}, DEEP_GREEN, DEEP_GREEN);
            DrawText(labelX, labelY + 1, 3, MakeColour(0x061204), label);
        } else {
            FillRounded(button, 8, MakeColour(0x14301A), MakeColour(0x0A1A0E));
            StrokeRounded(button, 8, 2, FadeColour(GREEN, 0.7f));
            DrawGlowingText(labelX, labelY + 1, 3, LIGHT_GREEN, FadeColour(GREEN, 0.15f), label);
        }
        y += buttonHeight + 18;
    }
}

// A launch: the screen flashes, says what starts, and fades to black, leaving the line on black as the last frame the
// title starts from (or plays its transition from).
void DrawStarting(const View &view, float t)
{
    float since = t - state.launchingSince;
    Colour flashTop = FadeColour(PALE_GREEN, std::max(0.0f, 0.6f - since * 3));
    Colour flashBottom = FadeColour(GREEN, std::max(0.0f, 0.4f - since * 2));
    FillDown(Rect{0, 0, state.width, HEIGHT}, flashTop, flashBottom, Blend::ADD);
    float dark = SmoothStep(since / 0.7f);
    FillDown(Rect{0, 0, state.width, HEIGHT}, MakeColour(0, dark), MakeColour(0, dark));
    std::string text = UpperCase(view.message);
    float scale = MeasureText(text, 2) > state.width - 40 ? 1 : 2;
    DrawShadowedText((state.width - MeasureText(text, scale)) / 2, HEIGHT / 2 - 8, scale, FadeColour(LIGHT_GREEN, SmoothStep(since / 0.2f)), text);
}

// The logo drawn at the screen's resolution, so it stays sharp at 720p.
void MakeLogo(int outputHeight)
{
    bool large = outputHeight > static_cast<int>(HEIGHT);
    xodk::graphics::image::Image image;
    xodk::graphics::image::LoadResult loaded = large ? xodk::graphics::image::LoadFromMemory(LOGO_720, sizeof(LOGO_720), &image)
                                                     : xodk::graphics::image::LoadFromMemory(LOGO_480, sizeof(LOGO_480), &image);
    if (loaded != xodk::graphics::image::LoadResult::SUCCESS) {
        Log(LogKind::WARNING, "logo: %s", xodk::graphics::image::DescribeLoadResult(loaded));
        return;
    }
    state.logo = canvas::CreateTexture(static_cast<int>(image.width), static_cast<int>(image.height), image.pixels.data(), canvas::Filter::LINEAR);
    if (state.logo == nullptr)
        Log(LogKind::WARNING, "logo: no memory for it");
}

// Seconds since the screen opened, counted in milliseconds.
float SecondsOpen()
{
    auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - state.start).count();
    return static_cast<float>(milliseconds) / 1000.0f;
}

}  // namespace

// --- Opening and closing

bool Open()
{
    if (!canvas::Open())
        return false;
    state.open = true;
    state.width = canvas::GetOutputWidth() > 640 ? 854 : 640;
    canvas::SetLogicalSize(static_cast<int>(state.width), static_cast<int>(HEIGHT));
    MakeLogo(canvas::GetOutputHeight());
    MakeSparks();
    state.start = Clock::now();
    Log(LogKind::INFO, "screen: %d x %d", canvas::GetOutputWidth(), canvas::GetOutputHeight());
    return true;
}

void Close()
{
    canvas::DestroyTexture(state.logo);
    state.logo = nullptr;
    canvas::Close();
    state.open = false;
}

bool IsOpen()
{
    return state.open;
}

size_t GetLogLinesShown()
{
    return state.logLinesShown;
}

// --- Drawing

void Draw(const View &view)
{
    if (!IsOpen())
        return;
    float t = SecondsOpen();
    float dt = std::min(0.1f, t - state.lastTime);
    state.lastTime = t;
    if (view.tab != state.lastTab) {
        state.lastTab = view.tab;
        state.tabSince = t;
    }
    if (view.launching && !state.wasLaunching)
        state.launchingSince = t;
    state.wasLaunching = view.launching;
    DrawBackground(t, dt);
    DrawLogo(t);
    console_status::ConsoleStatus console = console_status::Get();
    DrawSubtitle(console, t);
    DrawTabs(view, t);
    DrawCard(view, console, t, SmoothStep((t - 0.15f) / 0.45f));
    if (view.tab == Tab::TITLES) {
        DrawBuilds(view, t, SmoothStep((t - state.tabSince) / 0.3f));
        if (view.confirmingDelete)
            DrawDeleteConfirmation(view, t);
    } else if (view.tab == Tab::ADDRESS) {
        DrawAddressTab(view, t);
    } else if (view.tab == Tab::EXTENSIONS) {
        DrawExtensionsTab(view, console, t);
    } else if (view.tab == Tab::LOG) {
        DrawLogTab(view);
    } else {
        DrawExitTab(view, t);
    }
    if (!view.question.empty())
        DrawQuestion(view, t);
    DrawLegend(view);
    DrawScanlines();
    if (view.launching)
        DrawStarting(view, t);
    canvas::Present();
}

}  // namespace dash::screen
