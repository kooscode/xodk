// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The widgets' colours, theme, frame time, shapes and text (ui.hpp), drawn with the canvas. The shapes and the text
// effects come from XODK Dash, which first took its look from OXOS's trainers menu (kernel/extensions/oxos_trainers/app in
// github.com/kooscode/oxos), relicensed under MIT by its author for XODK.

#include "ui/theme_private.h"
#include <xodk/ui/ui.hpp>
#include "ui/scratch_text.h"
#include "ui/utf8.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>
#include <vector>

namespace xodk::ui {

namespace canvas = graphics::canvas;

namespace {

// The theme every widget draws with (SetTheme).
Theme theme = PlainTheme();

// How many AsWrittenScopes live: while any does, text is drawn as written whatever the theme's capitals.
int asWrittenScopes = 0;

}  // namespace

bool InCapitals()
{
    return theme.capitals && asWrittenScopes == 0;
}

namespace {

// text ended by a NUL for the canvas, in a buffer kept from call to call (so it allocates nothing once it has grown).
const char *Terminated(std::string_view text)
{
    static std::string terminated;
    terminated.assign(text);
    return terminated.c_str();
}

// The text as drawn: in capitals while the theme says so, made in a buffer kept from call to call (so drawing text
// allocates nothing once it has grown); text itself when it has no small letter to change.
std::string_view InShownCase(std::string_view text)
{
    if (!InCapitals())
        return text;
    bool ascii = true;
    bool small = false;
    for (char character : text) {
        small = small || (character >= 'a' && character <= 'z');
        ascii = ascii && static_cast<unsigned char>(character) < 0x80;
    }
    if (ascii && !small)
        return text;
    static std::string capitals;
    if (!ascii) {
        UpperCaseInto(text, capitals);
        return capitals;
    }
    capitals.assign(text);
    for (char &character : capitals) {
        if (character >= 'a' && character <= 'z')
            character = static_cast<char>(character - 'a' + 'A');
    }
    return capitals;
}


// --- Shapes' helpers

// A rounded rectangle's corners in up to MAXIMUM_STEPS chords each, and a circle in CIRCLE_POINTS: their sines and
// cosines are worked out once, and an outline is built into a fixed array, so a shape costs no trigonometry and no
// allocation.
constexpr int MAXIMUM_STEPS = 16;
constexpr int CORNER_POINTS = MAXIMUM_STEPS + 1;
constexpr int CIRCLE_POINTS = 24;
// A star's five points and the five corners between them, in turn.
constexpr int STAR_POINTS = 10;

// The most points an outline has: four rounded corners.
constexpr size_t OUTLINE_POINTS = 4 * CORNER_POINTS;
static_assert(OUTLINE_POINTS >= CIRCLE_POINTS);

// The points of the quarter turns of 1 to MAXIMUM_STEPS chords, one table after another.
constexpr size_t QUARTER_POINTS = MAXIMUM_STEPS * (MAXIMUM_STEPS + 3) / 2;

struct Outline {
    std::array<Point, OUTLINE_POINTS> points;
    size_t count = 0;

    [[nodiscard]] std::span<const Point> View() const
    {
        return {points.data(), count};
    }
};

// Unit vectors: the circle's from angle 0 and the star's clockwise from straight up. A quarter turn's points are how
// far each is from the two sides the corner joins, as shares of the radius: x from 1 down to 0 (1 - sine) and y from 0
// up to 1 (1 - cosine), exactly 0 and 1 at its ends, so an arc's ends are on the sides themselves.
struct UnitTables {
    std::array<Point, QUARTER_POINTS> quarters;
    std::array<Point, CIRCLE_POINTS> circle;
    std::array<Point, STAR_POINTS> star;
};

// Where the quarter turn of steps chords starts in UnitTables::quarters; it has steps + 1 points.
constexpr size_t FindQuarter(int steps)
{
    return static_cast<size_t>((steps - 1) * (steps + 2) / 2);
}
static_assert(FindQuarter(MAXIMUM_STEPS) + CORNER_POINTS == QUARTER_POINTS);

const UnitTables &GetUnitTables()
{
    static const UnitTables tables = [] {
        UnitTables made{};
        for (int steps = 1; steps <= MAXIMUM_STEPS; steps++) {
            Point *quarter = &made.quarters[FindQuarter(steps)];
            for (int step = 0; step <= steps; step++) {
                float angle = static_cast<float>(step) / static_cast<float>(steps) * std::numbers::pi_v<float> / 2;
                quarter[step].y = step == steps ? 1.0f : 1.0f - std::cos(angle);
            }
            // The same values the other way round, so a corner is the same on both sides of its diagonal.
            for (int step = 0; step <= steps; step++)
                quarter[step].x = quarter[steps - step].y;
        }
        for (int step = 0; step < CIRCLE_POINTS; step++) {
            float angle = static_cast<float>(step) * 2 * std::numbers::pi_v<float> / CIRCLE_POINTS;
            made.circle[static_cast<size_t>(step)] = {std::cos(angle), std::sin(angle)};
        }
        for (int step = 0; step < STAR_POINTS; step++) {
            float angle = (static_cast<float>(step) / STAR_POINTS - 0.25f) * 2 * std::numbers::pi_v<float>;
            made.star[static_cast<size_t>(step)] = {std::cos(angle), std::sin(angle)};
        }
        return made;
    }();
    return tables;
}

// Reused for every shape's vertices and indexes, so drawing a shape allocates nothing once they have grown.
std::vector<canvas::Vertex> scratchVertices;
std::vector<int> scratchIndexes;

// Draws the scratch geometry, with texture when one is given, and empties it.
void DrawScratch(Blend blend, const canvas::Texture *texture = nullptr)
{
    canvas::DrawGeometry(texture, scratchVertices.data(), static_cast<int>(scratchVertices.size()), scratchIndexes.data(),
                         static_cast<int>(scratchIndexes.size()), blend);
    scratchVertices.clear();
    scratchIndexes.clear();
}

Outline MakeCircle(float centreX, float centreY, float radius)
{
    const UnitTables &unit = GetUnitTables();
    Outline outline;
    for (const Point &direction : unit.circle)
        outline.points[outline.count++] = {centreX + radius * direction.x, centreY + radius * direction.y};
    return outline;
}

// A fan over points, shaded from top to bottom.
void FillPoints(std::span<const Point> points, Colour top, Colour bottom, Blend blend)
{
    if (points.size() < 3)
        return;
    float minimumY = points[0].y;
    float maximumY = points[0].y;
    for (const Point &point : points) {
        minimumY = std::min(minimumY, point.y);
        maximumY = std::max(maximumY, point.y);
    }
    for (const Point &point : points) {
        float t = maximumY > minimumY ? (point.y - minimumY) / (maximumY - minimumY) : 0;
        scratchVertices.push_back({point, MixColours(top, bottom, t), {}});
    }
    for (int index = 1; index + 1 < static_cast<int>(points.size()); index++)
        scratchIndexes.insert(scratchIndexes.end(), {0, index, index + 1});
    DrawScratch(blend);
}

// The band between outer and inner (as many points each) added to the scratch geometry in colour.
void AddBand(std::span<const Point> outer, std::span<const Point> inner, Colour colour)
{
    int first = static_cast<int>(scratchVertices.size());
    int count = static_cast<int>(std::min(outer.size(), inner.size()));
    for (int index = 0; index < count; index++) {
        scratchVertices.push_back({outer[static_cast<size_t>(index)], colour, {}});
        scratchVertices.push_back({inner[static_cast<size_t>(index)], colour, {}});
    }
    for (int index = 0; index < count; index++) {
        int here = first + 2 * index;
        int next = first + 2 * ((index + 1) % count);
        scratchIndexes.insert(scratchIndexes.end(), {here, here + 1, next, next, here + 1, next + 1});
    }
}

// --- Rounded rectangles on the pixel grid
//
// A rounded rectangle is laid out in output pixels and handed to the canvas in logical units. Its four sides go to the
// pixel boundaries the GPU fills a plain rectangle to, a stroke is a whole number of pixels wide, and each arc ends
// exactly on the two sides it joins. Where a logical unit is not a whole number of pixels (1.5 at 720p), sides and
// arcs left at fractions of a pixel round to different rows and columns: a stroke came out one pixel wide in one
// place and two in another, and stepped inwards where its arcs began.

// The output pixels a logical unit takes, and the canvas's offset in pixels.
struct PixelGrid {
    Point scale;
    Point offset;
};

PixelGrid GetPixelGrid()
{
    Point scale = canvas::GetPixelsPerLogicalUnit();
    Point offset = canvas::GetOffset();
    return PixelGrid{scale, {offset.x * scale.x, offset.y * scale.y}};
}

// The pixel boundary nearest position, the lower one from halfway between two: where the GPU, which fills the pixels
// whose centres a shape covers, puts an edge at position. Worked out with a cast, since ceil is a call into libm.
float SnapToPixel(float position)
{
    float wanted = position - 0.5f;
    auto whole = static_cast<float>(static_cast<int32_t>(wanted));
    return whole < wanted ? whole + 1 : whole;
}

// A stroke's width in whole pixels along an axis where a unit takes scale pixels: at least one.
float SnapWidth(float width, float scale)
{
    return std::max(1.0f, SnapToPixel(width * scale));
}

// A rectangle in output pixels with its corners' radii along x and y (a unit may take other pixels along each).
struct PixelShape {
    float left;
    float top;
    float right;
    float bottom;
    float radiusX;
    float radiusY;
};

// The corners' radii no larger than half the shape and no smaller than 0.
void FitRadii(PixelShape &shape)
{
    shape.radiusX = std::max(0.0f, std::min(shape.radiusX, (shape.right - shape.left) / 2));
    shape.radiusY = std::max(0.0f, std::min(shape.radiusY, (shape.bottom - shape.top) / 2));
}

// rect with corners of radius on the grid: its sides on pixel boundaries, a pixel wide and tall at least.
PixelShape SnapShape(const Rect &rect, float radius, const PixelGrid &grid)
{
    PixelShape shape{SnapToPixel(rect.x * grid.scale.x + grid.offset.x), SnapToPixel(rect.y * grid.scale.y + grid.offset.y),
                     SnapToPixel((rect.x + rect.w) * grid.scale.x + grid.offset.x), SnapToPixel((rect.y + rect.h) * grid.scale.y + grid.offset.y),
                     radius * grid.scale.x, radius * grid.scale.y};
    if (rect.w > 0 && shape.right <= shape.left)
        shape.right = shape.left + 1;
    if (rect.h > 0 && shape.bottom <= shape.top)
        shape.bottom = shape.top + 1;
    FitRadii(shape);
    return shape;
}

// shape with every side moved outwards by x and y pixels (inwards when negative, as far as its middle), its corners
// keeping their centres, so its outline runs parallel to shape's.
PixelShape GrowShape(const PixelShape &shape, float x, float y)
{
    x = std::max(x, (shape.left - shape.right) / 2);
    y = std::max(y, (shape.top - shape.bottom) / 2);
    return PixelShape{shape.left - x,
                      shape.top - y,
                      shape.right + x,
                      shape.bottom + y,
                      std::max(0.0f, shape.radiusX + x),
                      std::max(0.0f, shape.radiusY + y)};
}

// The chords a corner of shape is drawn with: as many as keep each within CHORD_ERROR pixels of the arc, which a
// chord's distance from its arc (the radius times the square of its angle, over 8) gives as the square root of
// pi squared x radius / (32 x CHORD_ERROR). A larger corner than MAXIMUM_STEPS serves (about 200 pixels) keeps
// MAXIMUM_STEPS, with chords half a pixel off at 400.
int CountSteps(const PixelShape &shape)
{
    constexpr float CHORD_ERROR = 0.25f;
    constexpr float SQUARED_STEPS_A_PIXEL = std::numbers::pi_v<float> * std::numbers::pi_v<float> / (32 * CHORD_ERROR);
    float squaredSteps = std::max(shape.radiusX, shape.radiusY) * SQUARED_STEPS_A_PIXEL;
    int steps = 1;
    while (steps < MAXIMUM_STEPS && static_cast<float>(steps * steps) < squaredSteps)
        steps++;
    return steps;
}

// The outline of shape in output pixels, each corner in steps chords (only the top two corners when bottomSquare),
// clockwise from the top left. Outlines of one steps and bottomSquare have their points in the same places along
// them, for a band between two.
Outline MakePixelOutline(const PixelShape &shape, int steps, bool bottomSquare = false)
{
    const Point *quarter = &GetUnitTables().quarters[FindQuarter(steps)];
    Outline outline;
    auto addCorner = [&outline, quarter, steps, &shape](float cornerX, float cornerY, float towardsX, float towardsY, bool turned) {
        for (int step = 0; step <= steps; step++) {
            const Point &share = quarter[step];
            float alongX = shape.radiusX * (turned ? share.y : share.x);
            float alongY = shape.radiusY * (turned ? share.x : share.y);
            outline.points[outline.count++] = {cornerX + towardsX * alongX, cornerY + towardsY * alongY};
        }
    };
    addCorner(shape.right, shape.top, -1, 1, false);
    if (bottomSquare) {
        outline.points[outline.count++] = {shape.right, shape.bottom};
        outline.points[outline.count++] = {shape.left, shape.bottom};
    } else {
        addCorner(shape.right, shape.bottom, -1, -1, true);
        addCorner(shape.left, shape.bottom, 1, -1, false);
    }
    addCorner(shape.left, shape.top, 1, 1, true);
    return outline;
}

// A point in output pixels as the logical position the canvas draws there.
Point FindLogicalPoint(Point pixel, const PixelGrid &grid)
{
    return Point{(pixel.x - grid.offset.x) / grid.scale.x, (pixel.y - grid.offset.y) / grid.scale.y};
}

// MakePixelOutline's outline in logical units, for the canvas.
Outline MakeRoundedOutline(const PixelShape &shape, int steps, const PixelGrid &grid, bool bottomSquare = false)
{
    Outline outline = MakePixelOutline(shape, steps, bottomSquare);
    for (size_t index = 0; index < outline.count; index++)
        outline.points[index] = FindLogicalPoint(outline.points[index], grid);
    return outline;
}

// The outline of rect with corners of radius on the pixel grid (only the top two corners when bottomSquare).
Outline MakeRoundedOutline(const Rect &rect, float radius, bool bottomSquare = false)
{
    PixelGrid grid = GetPixelGrid();
    PixelShape shape = SnapShape(rect, radius, grid);
    return MakeRoundedOutline(shape, CountSteps(shape), grid, bottomSquare);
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
    plain.stillSelection = false;
    plain.hideSelectionChevron = false;
    plain.buttonTextScale = 0;
    plain.selectorFill = Colour{};
    plain.selectorText = Colour{};
    plain.selectorArrows = Colour{};
    plain.flatShading = false;
    plain.textShadows = false;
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

bool DrawThemeSurface(const Rect &rect, float radius, Surface surface, SurfaceState state)
{
    return theme.drawSurface != nullptr && theme.drawSurface(&rect, radius, surface, state, theme.drawSurfaceContext);
}

Colour ShadeTo(Colour top, Colour bottom)
{
    return theme.flatShading ? top : bottom;
}

LitShades GetLitShades()
{
    if (theme.flatShading)
        return LitShades{theme.accent, theme.accent};
    return LitShades{theme.accentLight, theme.accentDark};
}

void DrawProminentText(float x, float y, std::string_view text, Colour colour, float scale)
{
    if (theme.textShadows)
        DrawShadowedText(x, y, text, colour, scale);
    else
        DrawText(x, y, text, colour, scale);
}

RoleFontScope::RoleFontScope(bool own, Font font) : saved(theme.font)
{
    if (own)
        theme.font = font;
}

RoleFontScope::~RoleFontScope()
{
    theme.font = saved;
}

// --- Animation

float SmoothStep(float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

float Approach(float value, float target, float step)
{
    if (value < 0)
        return target;
    // step is the share of the way taken in a 60th of a second; a frame that took longer takes as much more, so the
    // movement lasts the same at 30 and 60 frames a second.
    float frames = GetFrameSeconds() * 60.0f;
    float taken = 1.0f - std::pow(1.0f - std::clamp(step, 0.0f, 1.0f), frames);
    return value + (target - value) * taken;
}

// --- Shapes

void FillCorners(const Rect &rect, Colour topLeft, Colour topRight, Colour bottomRight, Colour bottomLeft, Blend blend)
{
    const canvas::Vertex vertices[4] = {{{rect.x, rect.y}, topLeft, {}},
                                        {{rect.x + rect.w, rect.y}, topRight, {}},
                                        {{rect.x + rect.w, rect.y + rect.h}, bottomRight, {}},
                                        {{rect.x, rect.y + rect.h}, bottomLeft, {}}};
    static constexpr int INDEXES[6] = {0, 1, 2, 0, 2, 3};
    canvas::DrawGeometry(nullptr, vertices, 4, INDEXES, 6, blend);
}

void FillDown(const Rect &rect, Colour top, Colour bottom, Blend blend)
{
    FillCorners(rect, top, top, bottom, bottom, blend);
}

void FillAcross(const Rect &rect, Colour left, Colour right, Blend blend)
{
    FillCorners(rect, left, right, right, left, blend);
}

void FillPolygon(std::span<const Point> points, Colour top, Colour bottom, Blend blend)
{
    FillPoints(points, top, bottom, blend);
}

void FillPolygon(std::initializer_list<Point> points, Colour top, Colour bottom, Blend blend)
{
    FillPoints(std::span<const Point>(points.begin(), points.size()), top, bottom, blend);
}

void FillBand(std::span<const Point> outer, std::span<const Point> inner, Colour colour, Blend blend)
{
    AddBand(outer, inner, colour);
    DrawScratch(blend);
}

void FillRounded(const Rect &rect, float radius, Colour top, Colour bottom, Blend blend)
{
    FillPoints(MakeRoundedOutline(rect, radius).View(), top, bottom, blend);
}

void StrokeRounded(const Rect &rect, float radius, float width, Colour colour, Blend blend)
{
    if (width <= 0)
        return;
    // The inner outline has the outer one's corner centres and chords, so the stroke is as wide round a corner as along
    // a side. It lies an eighth of a pixel further in than the width: next to a tangent point the two outlines are the
    // width apart along the pixel columns or rows exactly, and the GPU, which places vertices on a grid of its own
    // within a pixel, left columns there without a pixel of the stroke (xemu, 2026-12-24). The straight runs keep the
    // width in whole pixels, the pixel centres being half a pixel from their inner side.
    constexpr float INNER_MARGIN = 0.125f;
    PixelGrid grid = GetPixelGrid();
    PixelShape outer = SnapShape(rect, radius, grid);
    PixelShape inner = GrowShape(outer, -SnapWidth(width, grid.scale.x) - INNER_MARGIN, -SnapWidth(width, grid.scale.y) - INNER_MARGIN);
    int steps = CountSteps(outer);
    AddBand(MakeRoundedOutline(outer, steps, grid).View(), MakeRoundedOutline(inner, steps, grid).View(), colour);
    DrawScratch(blend);
}

void FillRoundedTop(const Rect &rect, float radius, Colour top, Colour bottom, Blend blend)
{
    FillPoints(MakeRoundedOutline(rect, radius, true).View(), top, bottom, blend);
}

void DrawRoundedTexture(const canvas::Texture *texture, const Rect &rect, float radius, Colour colour, Blend blend)
{
    Rect whole{0, 0, static_cast<float>(canvas::GetTextureWidth(texture)), static_cast<float>(canvas::GetTextureHeight(texture))};
    DrawRoundedTexture(texture, rect, radius, whole, colour, blend);
}

void DrawRoundedTexture(const canvas::Texture *texture, const Rect &rect, float radius, const Rect &source, Colour colour, Blend blend)
{
    if (texture == nullptr || rect.w <= 0 || rect.h <= 0)
        return;
    // The part of source inside the texture, as shares of the texture.
    auto width = static_cast<float>(canvas::GetTextureWidth(texture));
    auto height = static_cast<float>(canvas::GetTextureHeight(texture));
    float left = std::clamp(source.x, 0.0f, width) / width;
    float top = std::clamp(source.y, 0.0f, height) / height;
    float right = std::clamp(source.x + source.w, 0.0f, width) / width;
    float bottom = std::clamp(source.y + source.h, 0.0f, height) / height;
    if (right <= left || bottom <= top)
        return;
    // A fan over the outline, each point taking the place in the part that it has in the rectangle on the pixel grid.
    PixelGrid grid = GetPixelGrid();
    PixelShape shape = SnapShape(rect, radius, grid);
    Outline outline = MakePixelOutline(shape, CountSteps(shape));
    for (const Point &point : outline.View()) {
        Point share{(point.x - shape.left) / (shape.right - shape.left), (point.y - shape.top) / (shape.bottom - shape.top)};
        scratchVertices.push_back({FindLogicalPoint(point, grid), colour, {left + share.x * (right - left), top + share.y * (bottom - top)}});
    }
    for (int index = 1; index + 1 < static_cast<int>(outline.count); index++)
        scratchIndexes.insert(scratchIndexes.end(), {0, index, index + 1});
    DrawScratch(blend, texture);
}

void DrawGlow(const Rect &rect, float radius, Colour colour, float spread)
{
    constexpr int RINGS = 6;
    colour = FadeColour(colour, theme.glow);
    if (colour.a <= 0 || spread <= 0)
        return;
    // Rings fading outwards from the rectangle's outline on the pixel grid, each between two outlines spread / RINGS
    // apart with the chords of the outermost; each outline is made once and shared by the rings on either side of it,
    // and the rings are drawn together.
    PixelGrid grid = GetPixelGrid();
    PixelShape shape = SnapShape(rect, radius, grid);
    int steps = CountSteps(GrowShape(shape, spread * grid.scale.x, spread * grid.scale.y));
    auto outlineAt = [&shape, &grid, spread, steps](int boundary) {
        float out = spread * static_cast<float>(boundary) / RINGS;
        return MakeRoundedOutline(GrowShape(shape, out * grid.scale.x, out * grid.scale.y), steps, grid);
    };
    Outline inner = outlineAt(0);
    for (int ring = 0; ring < RINGS; ring++) {
        Outline outer = outlineAt(ring + 1);
        AddBand(outer.View(), inner.View(), FadeColour(colour, 1.0f - static_cast<float>(ring) / RINGS));
        inner = outer;
    }
    DrawScratch(Blend::ADD);
}

void FillCircle(float centreX, float centreY, float radius, Colour colour, Blend blend)
{
    FillPoints(MakeCircle(centreX, centreY, radius).View(), colour, colour, blend);
}

void StrokeCircle(float centreX, float centreY, float radius, float width, Colour colour, Blend blend)
{
    AddBand(MakeCircle(centreX, centreY, radius + width / 2).View(), MakeCircle(centreX, centreY, radius - width / 2).View(), colour);
    DrawScratch(blend);
}

void DrawStar(float centreX, float centreY, float outerRadius, float innerRadius, Colour colour, Blend blend)
{
    // The centre, then the ten points round it: a triangle from the centre between each point and the next.
    const UnitTables &unit = GetUnitTables();
    int first = static_cast<int>(scratchVertices.size());
    scratchVertices.push_back({{centreX, centreY}, colour, {}});
    for (int point = 0; point < STAR_POINTS; point++) {
        float radius = point % 2 == 0 ? outerRadius : innerRadius;
        const Point &direction = unit.star[static_cast<size_t>(point)];
        scratchVertices.push_back({{centreX + radius * direction.x, centreY + radius * direction.y}, colour, {}});
    }
    for (int point = 0; point < STAR_POINTS; point++)
        scratchIndexes.insert(scratchIndexes.end(), {first, first + 1 + point, first + 1 + (point + 1) % STAR_POINTS});
    DrawScratch(blend);
}

void DrawSpinner(float centreX, float centreY, float radius, Colour colour)
{
    // How faint the ring under the arc is, and how much of the turn the arc's tail covers.
    constexpr float RING_ALPHA = 0.15f;
    constexpr float TAIL_POINTS = CIRCLE_POINTS * 0.7f;
    float width = std::max(2.0f, radius / 4);
    const UnitTables &unit = GetUnitTables();
    // The ring's points stay where they are: the arc turns by the colour each point takes, from full at its head to
    // the ring's own faint colour at the end of its tail, so a turn costs no trigonometry. With the theme's flatShading
    // the arc is at full strength along its length, each end crossing one chord as the arc turns.
    float turn = GetTime() - std::floor(GetTime());
    float head = turn * CIRCLE_POINTS;
    int first = static_cast<int>(scratchVertices.size());
    for (int point = 0; point < CIRCLE_POINTS; point++) {
        float behind = head - static_cast<float>(point);
        if (behind < 0)
            behind += CIRCLE_POINTS;
        float strength = 1.0f - behind / TAIL_POINTS;
        if (theme.flatShading)
            strength = std::max(std::min(1.0f, TAIL_POINTS - behind), behind - (CIRCLE_POINTS - 1.0f));
        float alpha = std::max(RING_ALPHA, strength);
        Colour shade = FadeColour(colour, alpha);
        const Point &direction = unit.circle[static_cast<size_t>(point)];
        float outer = radius + width / 2;
        float inner = radius - width / 2;
        scratchVertices.push_back({{centreX + outer * direction.x, centreY + outer * direction.y}, shade, {}});
        scratchVertices.push_back({{centreX + inner * direction.x, centreY + inner * direction.y}, shade, {}});
    }
    for (int point = 0; point < CIRCLE_POINTS; point++) {
        int here = first + 2 * point;
        int next = first + 2 * ((point + 1) % CIRCLE_POINTS);
        scratchIndexes.insert(scratchIndexes.end(), {here, here + 1, next, next, here + 1, next + 1});
    }
    DrawScratch(Blend::BLEND);
}

// --- Clipping

SavedClip BeginClip(const Rect &rect)
{
    SavedClip saved{};
    saved.hadClip = canvas::GetClip(&saved.before);
    // rect is where it is drawn: moved by the offset (OffsetScope), as what is drawn in it is.
    canvas::Point offset = canvas::GetOffset();
    int left = static_cast<int>(std::floor(rect.x + offset.x));
    int top = static_cast<int>(std::floor(rect.y + offset.y));
    int right = static_cast<int>(std::ceil(rect.x + offset.x + rect.w));
    int bottom = static_cast<int>(std::ceil(rect.y + offset.y + rect.h));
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

// --- Offsets

OffsetScope::OffsetScope(float x, float y) : before(canvas::GetOffset())
{
    canvas::SetOffset(before.x + x, before.y + y);
}

OffsetScope::~OffsetScope()
{
    canvas::SetOffset(before.x, before.y);
}

ClipScope::~ClipScope()
{
    EndClip(saved);
}

// --- Text

float MeasureText(std::string_view text, float scale)
{
    return MeasureText(text, scale, theme.font);
}

float MeasureText(std::string_view text, float scale, Font font)
{
    // In capitals when the theme draws them so (capitals are wider in most fonts).
    return canvas::MeasureText(Terminated(InShownCase(text)), font) * scale;
}

float GetTextHeight(float scale)
{
    return canvas::GetFontHeight(theme.font) * scale;
}

float GetTextHeight(float scale, Font font)
{
    return canvas::GetFontHeight(font) * scale;
}

void DrawTextInFont(float x, float y, std::string_view text, Colour colour, float scale, Font font)
{
    if (scale == 1) {
        canvas::DrawText(x, y, colour, Terminated(text), font);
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
    canvas::DrawText(x / scale, y / scale, colour, Terminated(text), font);
    canvas::SetScale(1);
    if (clipped)
        canvas::SetClip(&clip);
}

void DrawText(float x, float y, std::string_view text, Colour colour, float scale)
{
    DrawTextInFont(x, y, InShownCase(text), colour, scale, theme.font);
}

AsWrittenScope::AsWrittenScope()
{
    asWrittenScopes++;
}

AsWrittenScope::~AsWrittenScope()
{
    asWrittenScopes--;
}

void DrawTextAsWritten(float x, float y, std::string_view text, Colour colour, float scale)
{
    DrawTextInFont(x, y, text, colour, scale, theme.font);
}

void DrawShadowedText(float x, float y, std::string_view text, Colour colour, float scale)
{
    DrawText(x + scale, y + scale, text, MakeColour(0x000000, 0.8f * colour.a), scale);
    DrawText(x, y, text, colour, scale);
}

void DrawGlowingText(float x, float y, std::string_view text, Colour colour, Colour halo, float scale)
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

void DrawSlantedText(float x, float y, std::string_view text, Colour colour)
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
    if (CountCharacters(text) <= characters)
        return text;
    return characters < 3 ? text.substr(0, BytesOfCharacters(text, characters)) : text.substr(0, BytesOfCharacters(text, characters - 2)) + "..";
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
    while (CountCharacters(rest) > characters) {
        size_t fits = BytesOfCharacters(rest, characters);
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

std::string_view ShortenInto(std::string_view text, float width, float scale, std::string &scratch)
{
    if (MeasureText(text, scale) <= width + 0.01f)
        return text;
    // The text with ".." after it, a character at a time taken from before the dots until it fits, in place.
    scratch.assign(text);
    scratch.append("..");
    size_t kept = text.size();
    while (kept > 0 && MeasureText(scratch, scale) > width + 0.01f) {
        size_t previous = PreviousCharacter(scratch, kept);
        scratch.erase(previous, kept - previous);
        kept = previous;
    }
    return scratch;
}

std::string ShortenToWidth(std::string_view text, float width, float scale)
{
    std::string scratch;
    return std::string(ShortenInto(text, width, scale, scratch));
}

std::string_view ShortenToWidth(std::string_view text, float width, float scale, std::string &storage)
{
    return ShortenInto(text, width, scale, storage);
}

std::vector<std::string> WrapToWidth(std::string_view text, float width, float scale)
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
    // Measured through views of the text: only the lines made are allocated.
    std::string_view rest = text;
    while (!rest.empty() && MeasureText(rest, scale) > width + 0.01f) {
        size_t fits = NextCharacter(rest, 0);
        while (fits < rest.size() && MeasureText(rest.substr(0, NextCharacter(rest, fits)), scale) <= width + 0.01f)
            fits = NextCharacter(rest, fits);
        size_t cut = rest.find_last_of(" \\", fits - 1);
        cut = cut == std::string_view::npos || cut == 0 ? fits : cut + 1;
        std::string_view line = rest.substr(0, cut);
        while (!line.empty() && line.back() == ' ')
            line.remove_suffix(1);
        lines.emplace_back(line);
        rest.remove_prefix(cut);
    }
    if (!rest.empty())
        lines.emplace_back(rest);
    return lines;
}

std::string ShortenToWidth(std::string_view text, float width, float scale, Font font)
{
    RoleFontScope measured(true, font);
    return ShortenToWidth(text, width, scale);
}

std::string_view ShortenToWidth(std::string_view text, float width, float scale, Font font, std::string &storage)
{
    RoleFontScope measured(true, font);
    return ShortenInto(text, width, scale, storage);
}

std::vector<std::string> WrapToWidth(std::string_view text, float width, float scale, Font font)
{
    RoleFontScope measured(true, font);
    return WrapToWidth(text, width, scale);
}

namespace {

// The capital of a small letter in Latin-1, Latin Extended-A, Greek and Cyrillic; any other character as it is.
uint32_t CapitalOf(uint32_t character)
{
    if ((character >= 'a' && character <= 'z') || (character >= 0xE0 && character <= 0xFE && character != 0xF7))
        return character - 0x20;
    if (character == 0xFF)
        return 0x178;
    // Latin Extended-A pairs a capital (first) with its small letter, except where the pairs start on an odd one.
    bool oddPairs = (character >= 0x139 && character <= 0x148) || (character >= 0x179 && character <= 0x17E);
    if (character >= 0x100 && character <= 0x17F && character != 0x131 && character != 0x138 && character != 0x149 && character != 0x17F)
        return (character % 2 == (oddPairs ? 0u : 1u)) ? character - 1 : character;
    if ((character >= 0x3B1 && character <= 0x3C9 && character != 0x3C2) || (character >= 0x430 && character <= 0x44F))
        return character - 0x20;
    // Greek's final sigma, and its small letters with an accent.
    switch (character) {
    case 0x3C2:
        return 0x3A3;
    case 0x3AC:
        return 0x386;
    case 0x3AD:
    case 0x3AE:
    case 0x3AF:
        return character - 0x25;
    case 0x3CC:
        return 0x38C;
    case 0x3CD:
    case 0x3CE:
        return character - 0x3F;
    default:
        break;
    }
    if (character >= 0x450 && character <= 0x45F)
        return character - 0x50;
    return character;
}

// Reads the character at index (moving index past it) and writes it to out; malformed bytes are copied as they are.
uint32_t ReadCharacter(std::string_view text, size_t &index)
{
    auto byte = [&text](size_t at) {
        return static_cast<uint32_t>(static_cast<unsigned char>(text[at]));
    };
    uint32_t first = byte(index);
    size_t length = first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC0 ? 2 : 1;
    if (length == 1 || index + length > text.size()) {
        index++;
        return first;
    }
    uint32_t character = first & (0x7F >> length);
    for (size_t at = 1; at < length; at++)
        character = (character << 6) | (byte(index + at) & 0x3F);
    index += length;
    return character;
}

void WriteCharacter(std::string &out, uint32_t character)
{
    if (character < 0x80) {
        out += static_cast<char>(character);
    } else if (character < 0x800) {
        out += static_cast<char>(0xC0 | (character >> 6));
        out += static_cast<char>(0x80 | (character & 0x3F));
    } else if (character < 0x10000) {
        out += static_cast<char>(0xE0 | (character >> 12));
        out += static_cast<char>(0x80 | ((character >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (character & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (character >> 18));
        out += static_cast<char>(0x80 | ((character >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((character >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (character & 0x3F));
    }
}

}  // namespace

std::string UpperCase(std::string text)
{
    // ASCII text (the usual case) in place; other text character by character.
    bool ascii = true;
    for (char &character : text) {
        if (character >= 'a' && character <= 'z')
            character = static_cast<char>(character - 'a' + 'A');
        else if (static_cast<unsigned char>(character) >= 0x80)
            ascii = false;
    }
    if (ascii)
        return text;
    std::string capitals;
    UpperCaseInto(text, capitals);
    return capitals;
}

void UpperCaseInto(std::string_view text, std::string &capitals)
{
    capitals.clear();
    for (size_t index = 0; index < text.size();)
        WriteCharacter(capitals, CapitalOf(ReadCharacter(text, index)));
}

std::string_view UpperCase(std::string_view text, std::string &storage)
{
    UpperCaseInto(text, storage);
    return storage;
}

// --- Text runs

namespace {

Font RunFont(const TextRun &run)
{
    return run.font.value_or(theme.font);
}

// A run's text as drawn: in the theme's capitals in a buffer of its own, kept between calls. Its own, not InShownCase's:
// the text it returns is measured (MeasureText puts text in capitals into that one), which would clear its own input.
std::string_view RunText(std::string_view text)
{
    if (!InCapitals())
        return text;
    static std::string capitals;
    UpperCaseInto(text, capitals);
    return capitals;
}

float RunHeight(const TextRun &run)
{
    return canvas::GetFontHeight(RunFont(run)) * run.scale;
}

float RunWidth(const TextRun &run, std::string_view text)
{
    return MeasureText(RunText(text), run.scale, RunFont(run));
}

bool SameStyle(const TextRun &first, const TextRun &second)
{
    return first.scale == second.scale && first.font == second.font && first.colour.r == second.colour.r && first.colour.g == second.colour.g
           && first.colour.b == second.colour.b && first.colour.a == second.colour.a;
}

}  // namespace

float MeasureRuns(std::span<const TextRun> runs)
{
    float width = 0;
    for (const TextRun &run : runs)
        width += RunWidth(run, run.text);
    return width;
}

float MeasureRunsHeight(std::span<const TextRun> runs)
{
    float height = 0;
    for (const TextRun &run : runs)
        height = std::max(height, RunHeight(run));
    return height;
}

float DrawRuns(float x, float y, std::span<const TextRun> runs)
{
    float bottom = y + MeasureRunsHeight(runs);
    float pen = x;
    for (const TextRun &run : runs) {
        std::string_view text = RunText(run.text);
        DrawTextInFont(pen, bottom - RunHeight(run), text, run.colour, run.scale, RunFont(run));
        pen += MeasureText(text, run.scale, RunFont(run));
    }
    return pen - x;
}

std::vector<std::vector<TextRun>> WrapRuns(std::span<const TextRun> runs, float width)
{
    std::vector<std::vector<TextRun>> lines(1);
    float lineWidth = 0;
    // Drops the spaces that end a line.
    auto trimLine = [](std::vector<TextRun> &line) {
        while (!line.empty()) {
            std::string &text = line.back().text;
            while (!text.empty() && text.back() == ' ')
                text.pop_back();
            if (!text.empty())
                return;
            line.pop_back();
        }
    };
    for (const TextRun &run : runs) {
        // Each word with the spaces after it, placed on the line it fits on.
        size_t start = 0;
        while (start < run.text.size()) {
            size_t wordEnd = run.text.find(' ', start);
            wordEnd = wordEnd == std::string::npos ? run.text.size() : wordEnd;
            size_t end = run.text.find_first_not_of(' ', wordEnd);
            end = end == std::string::npos ? run.text.size() : end;
            std::string word = run.text.substr(start, wordEnd - start);
            std::string piece = run.text.substr(start, end - start);
            float wordWidth = RunWidth(run, word);
            if (lineWidth > 0 && lineWidth + wordWidth > width + 0.01f) {
                trimLine(lines.back());
                lines.emplace_back();
                lineWidth = 0;
            }
            std::vector<TextRun> &line = lines.back();
            if (!line.empty() && SameStyle(line.back(), run))
                line.back().text += piece;
            else
                line.push_back(TextRun{piece, run.colour, run.scale, run.font});
            lineWidth += RunWidth(run, piece);
            start = end;
        }
    }
    trimLine(lines.back());
    if (lines.size() == 1 && lines.front().empty())
        lines.clear();
    return lines;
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
