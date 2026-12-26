// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests the rounded rectangles XODK UI draws (<xodk/ui/ui.hpp>: StrokeRounded, FillRounded, FillRoundedTop,
// DrawRoundedTexture) in xemu or on a console, pixel by pixel in the screen's buffer: a stroke is as thick at its
// tangent points as along its straight runs and starts on the same row or column there, its arcs keep between the
// corner's inner and outer radius without a gap, the corner's tip is background, and the fill, the fill with a square
// bottom and the rounded texture cover the pixels the stroke encloses. It runs at 480 lines and at 720p, with and
// without output insets and at 854 units across 640 pixels, since each gives a logical unit another size in pixels.
// Each check prints
//     ui_rounded_shapes: PASS|FAIL <mode>, <shape>: <check> (<detail>)
// then "ui_rounded_shapes: done, P passed, F failed".

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <thread>
#include <xodk.h>
#include <xodk.hpp>

namespace canvas = xodk::graphics::canvas;
namespace gpu = xodk::graphics::gpu;
namespace ui = xodk::ui;

// Every allocation through operator new is counted, for the check that steady frames make none.
std::atomic<int> allocations{0};

void *operator new(size_t bytes)
{
    allocations++;
    void *memory = std::malloc(bytes != 0 ? bytes : 1);
    if (memory == nullptr)
        std::abort();
    return memory;
}

void operator delete(void *memory) noexcept
{
    std::free(memory);
}

void operator delete(void *memory, size_t) noexcept
{
    std::free(memory);
}

namespace {

constexpr canvas::Colour BLACK{0, 0, 0, 1};
constexpr canvas::Colour WHITE{1, 1, 1, 1};

int passed = 0;
int failed = 0;

// The mode and the shape under test, which start each check's line.
const char *modeName = "";
const char *shapeName = "";

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    std::printf("ui_rounded_shapes: %s %s, %s: %s (%s)\n", ok ? "PASS" : "FAIL", modeName, shapeName, check, detail);
}

void FillScreen(canvas::Colour colour)
{
    canvas::Rect all{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
    canvas::FillRects(&all, 1, colour, canvas::Blend::NONE);
}

// --- The screen's pixels

constexpr int MAXIMUM_WIDTH = 1280;
constexpr int MAXIMUM_HEIGHT = 720;

// Which of the output's pixels a shape drew, read from the screen's buffer after a frame with only that shape on black.
struct Mask {
    uint8_t drawn[MAXIMUM_WIDTH * MAXIMUM_HEIGHT];

    [[nodiscard]] bool At(int column, int row) const
    {
        if (column < 0 || row < 0 || column >= canvas::GetOutputWidth() || row >= canvas::GetOutputHeight())
            return false;
        return drawn[row * MAXIMUM_WIDTH + column] != 0;
    }
};

Mask strokeMask;
Mask fillMask;
Mask otherMask;

// Output pixels, right and bottom past the last one.
struct Box {
    int left;
    int top;
    int right;
    int bottom;
};

// A rounded rectangle under test, in logical units, drawn with the canvas's offset at offset.
struct Shape {
    const char *name;
    ui::Rect rect;
    float radius;
    float width;
    canvas::Point offset;
};

// Where a logical position lands in the output.
float OutputX(const Shape &shape, float x)
{
    return (x + shape.offset.x) * canvas::GetPixelsPerLogicalUnit().x + static_cast<float>(canvas::GetOutputInsets().left);
}

float OutputY(const Shape &shape, float y)
{
    return (y + shape.offset.y) * canvas::GetPixelsPerLogicalUnit().y + static_cast<float>(canvas::GetOutputInsets().top);
}

// The pixels around shape that are read: its place and a margin.
Box AreaAround(const Shape &shape)
{
    constexpr int MARGIN = 6;
    return Box{std::max(0, static_cast<int>(OutputX(shape, shape.rect.x)) - MARGIN), std::max(0, static_cast<int>(OutputY(shape, shape.rect.y)) - MARGIN),
               std::min(canvas::GetOutputWidth(), static_cast<int>(OutputX(shape, shape.rect.x + shape.rect.w)) + MARGIN),
               std::min(canvas::GetOutputHeight(), static_cast<int>(OutputY(shape, shape.rect.y + shape.rect.h)) + MARGIN)};
}

// Draws one frame of black with what draw draws, under shape's offset, and reads the pixels drawn around shape into
// mask. Returns the box of the pixels drawn (empty when there are none).
template <typename Draw>
Box DrawAndRead(const Shape &shape, Mask &mask, Draw draw)
{
    FillScreen(BLACK);
    {
        ui::OffsetScope offset(shape.offset.x, shape.offset.y);
        draw();
    }
    canvas::Present();
    gpu::WaitForIdle();
    const uint32_t *front = gpu::GetFrontBuffer();
    uint32_t pitch = gpu::GetFramebufferPitch() / 4;
    Box area = AreaAround(shape);
    Box drawn{area.right, area.bottom, area.left, area.top};
    for (int row = area.top; row < area.bottom; row++) {
        for (int column = area.left; column < area.right; column++) {
            bool lit = front != nullptr && (front[static_cast<uint32_t>(row) * pitch + static_cast<uint32_t>(column)] & 0x00FFFFFF) != 0;
            mask.drawn[row * MAXIMUM_WIDTH + column] = lit ? 1 : 0;
            if (!lit)
                continue;
            drawn.left = std::min(drawn.left, column);
            drawn.top = std::min(drawn.top, row);
            drawn.right = std::max(drawn.right, column + 1);
            drawn.bottom = std::max(drawn.bottom, row + 1);
        }
    }
    return drawn;
}

// --- The checks

// The stroke along one side of the box, read across it from the side inwards at each position along it.
struct SideReading {
    int thinnest = 1 << 20;
    int thickest = 0;
    int offSide = 0;  // positions where the stroke does not start on the box's own row or column
};

// Reads the stroke from the box's side inwards: pixel(along, depth) is the pixel depth pixels in from the side.
template <typename Pixel>
SideReading ReadSide(int from, int to, Pixel pixel)
{
    constexpr int DEEPEST = 24;
    SideReading reading;
    for (int along = from; along < to; along++) {
        int start = 0;
        while (start < DEEPEST && !pixel(along, start))
            start++;
        int thickness = 0;
        while (start + thickness < DEEPEST && pixel(along, start + thickness))
            thickness++;
        if (start != 0)
            reading.offSide++;
        reading.thinnest = std::min(reading.thinnest, thickness);
        reading.thickest = std::max(reading.thickest, thickness);
    }
    return reading;
}

// The straight runs of the stroke and the pixels beside each tangent point are one thickness of whole pixels, the
// stroke's width within half a pixel, and start on the box's own rows and columns.
void CheckSides(const Shape &shape, const Box &box, float radiusX, float radiusY)
{
    canvas::Point scale = canvas::GetPixelsPerLogicalUnit();
    // How far into each arc the sides are read: where neither outline has left the side's row or column by half a
    // pixel yet, which a small corner does within a pixel.
    float innerRadius = std::min(radiusX, radiusY) - shape.width * std::max(scale.x, scale.y);
    int reach = innerRadius >= 5 ? 1 : 0;
    int middleX = (box.left + box.right) / 2;
    int middleY = (box.top + box.bottom) / 2;
    int fromX = std::min(box.left + static_cast<int>(std::ceil(radiusX)), middleX) - reach;
    int toX = std::max(box.right - static_cast<int>(std::ceil(radiusX)), middleX + 1) + reach;
    int fromY = std::min(box.top + static_cast<int>(std::ceil(radiusY)), middleY) - reach;
    int toY = std::max(box.bottom - static_cast<int>(std::ceil(radiusY)), middleY + 1) + reach;
    SideReading top = ReadSide(fromX, toX, [&box](int along, int depth) {
        return strokeMask.At(along, box.top + depth);
    });
    SideReading bottom = ReadSide(fromX, toX, [&box](int along, int depth) {
        return strokeMask.At(along, box.bottom - 1 - depth);
    });
    SideReading left = ReadSide(fromY, toY, [&box](int along, int depth) {
        return strokeMask.At(box.left + depth, along);
    });
    SideReading right = ReadSide(fromY, toY, [&box](int along, int depth) {
        return strokeMask.At(box.right - 1 - depth, along);
    });
    char detail[160];
    std::snprintf(detail, sizeof(detail), "top %d to %d, bottom %d to %d, left %d to %d, right %d to %d pixels; a width of %.2f by %.2f", top.thinnest,
                  top.thickest, bottom.thinnest, bottom.thickest, left.thinnest, left.thickest, right.thinnest, right.thickest,
                  static_cast<double>(shape.width * scale.x), static_cast<double>(shape.width * scale.y));
    bool even = top.thinnest == top.thickest && bottom.thinnest == top.thinnest && bottom.thickest == top.thinnest && left.thinnest == left.thickest
                && right.thinnest == left.thinnest && right.thickest == left.thinnest;
    bool asWide = top.thinnest >= 1 && left.thinnest >= 1 && std::fabs(static_cast<float>(top.thinnest) - shape.width * scale.y) <= 0.51f
                  && std::fabs(static_cast<float>(left.thinnest) - shape.width * scale.x) <= 0.51f;
    Report(even && asWide, "the stroke is one thickness along its runs and at its tangent points", detail);
    std::snprintf(detail, sizeof(detail), "off its side at %d positions of the top, %d bottom, %d left, %d right", top.offSide, bottom.offSide, left.offSide,
                  right.offSide);
    Report(top.offSide + bottom.offSide + left.offSide + right.offSide == 0, "the arcs' ends are on the rows and columns of the straight runs", detail);
}

// The stroke's pixels in the four corners keep between the corner's outer radius and its inner one (less the chords'
// distance from the arc), and cross every row and column of the corner, so the arc is the box's own and has no gap.
void CheckArcs(const Shape &shape, const Box &box, float radiusX, float radiusY)
{
    // How far inside the inner arc a chord between two of its points may pass, and the slack for rounding.
    constexpr float CHORD_SLACK = 0.4f;
    constexpr float SLACK = 0.05f;
    canvas::Point scale = canvas::GetPixelsPerLogicalUnit();
    float innerX = radiusX - shape.width * scale.x - 0.5f - CHORD_SLACK;
    float innerY = radiusY - shape.width * scale.y - 0.5f - CHORD_SLACK;
    int cornerWidth = static_cast<int>(std::ceil(radiusX));
    int cornerHeight = static_cast<int>(std::ceil(radiusY));
    int outside = 0;
    int inside = 0;
    int gaps = 0;
    float furthest = 0;
    for (int corner = 0; corner < 4; corner++) {
        bool atRight = corner == 1 || corner == 2;
        bool atBottom = corner >= 2;
        float centreX = atRight ? static_cast<float>(box.right) - radiusX : static_cast<float>(box.left) + radiusX;
        float centreY = atBottom ? static_cast<float>(box.bottom) - radiusY : static_cast<float>(box.top) + radiusY;
        int firstColumn = atRight ? box.right - cornerWidth : box.left;
        int firstRow = atBottom ? box.bottom - cornerHeight : box.top;
        for (int row = firstRow; row < firstRow + cornerHeight; row++) {
            bool crossed = false;
            for (int column = firstColumn; column < firstColumn + cornerWidth; column++) {
                if (!strokeMask.At(column, row))
                    continue;
                crossed = true;
                float dx = static_cast<float>(column) + 0.5f - centreX;
                float dy = static_cast<float>(row) + 0.5f - centreY;
                float outer = std::sqrt(dx * dx / (radiusX * radiusX) + dy * dy / (radiusY * radiusY));
                furthest = std::max(furthest, (outer - 1) * std::min(radiusX, radiusY));
                if (outer > 1 + SLACK / std::min(radiusX, radiusY))
                    outside++;
                if (innerX > 0 && innerY > 0 && dx * dx / (innerX * innerX) + dy * dy / (innerY * innerY) < 1)
                    inside++;
            }
            if (!crossed)
                gaps++;
        }
        for (int column = firstColumn; column < firstColumn + cornerWidth; column++) {
            bool crossed = false;
            for (int row = firstRow; row < firstRow + cornerHeight && !crossed; row++)
                crossed = strokeMask.At(column, row);
            if (!crossed)
                gaps++;
        }
    }
    char detail[160];
    std::snprintf(detail, sizeof(detail), "%d pixels outside the outer radius (the furthest %.2f), %d inside the inner one; corners of %.2f by %.2f pixels",
                  outside, static_cast<double>(furthest), inside, static_cast<double>(radiusX), static_cast<double>(radiusY));
    Report(outside == 0 && inside == 0, "the arcs keep between the corner's two radii", detail);
    std::snprintf(detail, sizeof(detail), "%d rows and columns of the corners without a pixel of it", gaps);
    Report(gaps == 0, "the arcs have no gap", detail);
    bool tips = !strokeMask.At(box.left, box.top) && !strokeMask.At(box.right - 1, box.top) && !strokeMask.At(box.left, box.bottom - 1)
                && !strokeMask.At(box.right - 1, box.bottom - 1);
    if (std::min(radiusX, radiusY) >= 3)
        Report(tips, "the corners' tips are background", "the box's four corner pixels");
}

// How many pixels of the area around shape two masks differ in, in the rows above bottomRow.
int CountDifferences(const Shape &shape, const Mask &first, const Mask &second, int bottomRow)
{
    Box area = AreaAround(shape);
    int differences = 0;
    for (int row = area.top; row < std::min(area.bottom, bottomRow); row++) {
        for (int column = area.left; column < area.right; column++)
            differences += first.At(column, row) != second.At(column, row) ? 1 : 0;
    }
    return differences;
}

// The fill covers the stroke and what it encloses and nothing else: no pixel of the stroke is outside the fill, and
// every pixel on the fill's edge is one of the stroke's.
void CheckFill(const Shape &shape)
{
    Box area = AreaAround(shape);
    int strokeOutside = 0;
    int fillOutside = 0;
    for (int row = area.top; row < area.bottom; row++) {
        for (int column = area.left; column < area.right; column++) {
            if (strokeMask.At(column, row) && !fillMask.At(column, row))
                strokeOutside++;
            if (!fillMask.At(column, row) || strokeMask.At(column, row))
                continue;
            bool onEdge = !fillMask.At(column - 1, row) || !fillMask.At(column + 1, row) || !fillMask.At(column, row - 1) || !fillMask.At(column, row + 1);
            fillOutside += onEdge ? 1 : 0;
        }
    }
    char detail[128];
    std::snprintf(detail, sizeof(detail), "%d pixels of the stroke outside the fill, %d pixels of the fill's edge outside the stroke", strokeOutside,
                  fillOutside);
    Report(strokeOutside == 0 && fillOutside == 0, "the fill and the stroke of one rectangle coincide", detail);
}

void TestShape(const Shape &shape, const canvas::Texture *white)
{
    shapeName = shape.name;
    Box box = DrawAndRead(shape, strokeMask, [&shape] {
        ui::StrokeRounded(shape.rect, shape.radius, shape.width, WHITE, canvas::Blend::NONE);
    });
    char detail[160];
    float left = OutputX(shape, shape.rect.x);
    float top = OutputY(shape, shape.rect.y);
    float right = OutputX(shape, shape.rect.x + shape.rect.w);
    float bottom = OutputY(shape, shape.rect.y + shape.rect.h);
    std::snprintf(detail, sizeof(detail), "pixels %d, %d to %d, %d for %.2f, %.2f to %.2f, %.2f", box.left, box.top, box.right, box.bottom,
                  static_cast<double>(left), static_cast<double>(top), static_cast<double>(right), static_cast<double>(bottom));
    bool placed = std::fabs(static_cast<float>(box.left) - left) <= 0.51f && std::fabs(static_cast<float>(box.top) - top) <= 0.51f
                  && std::fabs(static_cast<float>(box.right) - right) <= 0.51f && std::fabs(static_cast<float>(box.bottom) - bottom) <= 0.51f;
    Report(placed, "the stroke's edges are within half a pixel of the rectangle's", detail);
    if (box.right <= box.left || box.bottom <= box.top)
        return;
    canvas::Point scale = canvas::GetPixelsPerLogicalUnit();
    float radiusX = std::min(shape.radius * scale.x, static_cast<float>(box.right - box.left) / 2);
    float radiusY = std::min(shape.radius * scale.y, static_cast<float>(box.bottom - box.top) / 2);
    CheckSides(shape, box, radiusX, radiusY);
    CheckArcs(shape, box, radiusX, radiusY);

    DrawAndRead(shape, fillMask, [&shape] {
        ui::FillRounded(shape.rect, shape.radius, WHITE, WHITE, canvas::Blend::NONE);
    });
    CheckFill(shape);
    DrawAndRead(shape, otherMask, [&shape, white] {
        ui::DrawRoundedTexture(white, shape.rect, shape.radius, WHITE, canvas::Blend::NONE);
    });
    int differences = CountDifferences(shape, fillMask, otherMask, MAXIMUM_HEIGHT);
    std::snprintf(detail, sizeof(detail), "%d pixels differ", differences);
    Report(differences == 0, "the rounded texture covers the fill's pixels", detail);
    Box squared = DrawAndRead(shape, otherMask, [&shape] {
        ui::FillRoundedTop(shape.rect, shape.radius, WHITE, WHITE, canvas::Blend::NONE);
    });
    differences = CountDifferences(shape, fillMask, otherMask, (box.top + box.bottom) / 2);
    bool square = otherMask.At(box.left, box.bottom - 1) && otherMask.At(box.right - 1, box.bottom - 1);
    std::snprintf(detail, sizeof(detail), "%d pixels of the top half differ, bottom corners %s, pixels %d, %d to %d, %d", differences,
                  square ? "filled" : "open", squared.left, squared.top, squared.right, squared.bottom);
    Report(differences == 0 && square && squared.left == box.left && squared.right == box.right && squared.bottom == box.bottom,
           "the fill with a square bottom covers the fill's top and the box's bottom corners", detail);
}

// The report's panel (a radius of 12 and an edge of 1), a rectangle at fractions of a unit with a wider edge, a pill,
// and a rectangle under an offset that is no whole number of pixels.
constexpr Shape SHAPES[] = {
    {"a panel", {20, 60, 400, 200}, 12, 1, {0, 0}},
    {"a rectangle at fractions of a unit", {33.3f, 300.7f, 151.4f, 61.9f}, 10, 2, {0, 0}},
    {"a pill", {460.25f, 80.5f, 120, 21}, 10.5f, 1, {0, 0}},
    {"a rectangle under an offset", {470, 200, 140, 90}, 20, 3, {0.4f, 7.3f}},
    {"a small button", {250, 400, 61, 15}, 4, 1, {0, 0}},
};

// Steady frames of rounded shapes and a glow allocate nothing.
void TestAllocations()
{
    shapeName = "every shape";
    auto drawFrame = [] {
        FillScreen(BLACK);
        for (const Shape &shape : SHAPES) {
            ui::DrawGlow(shape.rect, shape.radius, WHITE, 8);
            ui::FillRounded(shape.rect, shape.radius, WHITE, BLACK);
            ui::StrokeRounded(shape.rect, shape.radius, shape.width, WHITE);
        }
        canvas::Present();
    };
    for (int frame = 0; frame < 4; frame++)
        drawFrame();
    canvas::FrameStatistics statistics = canvas::GetFrameStatistics();
    int before = allocations;
    for (int frame = 0; frame < 30; frame++)
        drawFrame();
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%d allocations in 30 frames of %d draws and %d vertices", allocations - before, statistics.draws,
                  statistics.vertices);
    Report(allocations == before, "frames of fills, strokes and glows allocate nothing", detail);
}

// One way to open the screen: the modes preferred, a logical width other than the widgets' own (0: theirs), and insets.
struct Mode {
    const char *name;
    canvas::OpenSettings settings;
    int logicalWidth;
    canvas::OutputInsets insets;
};

void TestMode(const Mode &mode)
{
    modeName = mode.name;
    shapeName = "the screen";
    // No background of the theme's: the test fills the screen itself.
    ui::Theme theme = ui::PlainTheme();
    theme.background = ui::Background::NONE;
    theme.panelRadius = 12;
    if (!ui::Open(theme, false, mode.settings)) {
        Report(false, "the widgets open", "");
        return;
    }
    if (mode.logicalWidth != 0)
        canvas::SetLogicalSize(mode.logicalWidth, 480);
    bool inset = canvas::SetOutputInsets(mode.insets.left, mode.insets.top, mode.insets.right, mode.insets.bottom);
    canvas::Point scale = canvas::GetPixelsPerLogicalUnit();
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%d x %d pixels, a unit is %.4f by %.4f pixels", canvas::GetOutputWidth(), canvas::GetOutputHeight(),
                  static_cast<double>(scale.x), static_cast<double>(scale.y));
    Report(inset, "the widgets open", detail);
    static const uint32_t WHITE_PIXELS[16] = {0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF,
                                              0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF};
    canvas::Texture *white = canvas::CreateTexture(4, 4, WHITE_PIXELS, canvas::Filter::LINEAR);
    for (const Shape &shape : SHAPES) {
        if (shape.rect.x + shape.rect.w + shape.offset.x <= canvas::GetLogicalWidth())
            TestShape(shape, white);
    }
    TestAllocations();
    gpu::WaitForIdle();
    canvas::DestroyTexture(white);
}

}  // namespace

int main()
{
    using canvas::OutputMode;
    std::printf("ui_rounded_shapes: start\n");
    const Mode modes[] = {
        {"480 lines", {.preferredModes = {OutputMode::MODE_480P, OutputMode::MODE_480I}}, 0, {0, 0, 0, 0}},
        {"480 lines in 854 units", {.preferredModes = {OutputMode::MODE_480P, OutputMode::MODE_480I}}, 854, {0, 0, 0, 0}},
        {"480 lines with insets", {.preferredModes = {OutputMode::MODE_480P, OutputMode::MODE_480I}}, 0, {23, 17, 31, 13}},
        {"720p with insets", {.preferredModes = {OutputMode::MODE_720P}}, 0, {37, 23, 41, 29}},
        {"720p", {.preferredModes = {OutputMode::MODE_720P}}, 0, {0, 0, 0, 0}},
    };
    for (const Mode &mode : modes) {
        TestMode(mode);
        if (&mode != &modes[std::size(modes) - 1])
            ui::Close();
    }

    // Left on screen for a screenshot: the report's panel, a ringed pill and a box button, in the last mode.
    for (int buffer = 0; buffer < 2; buffer++) {
        ui::BeginFrame();
        FillScreen(BLACK);
        ui::DrawPanel(ui::Rect{20, 60, 400, 200});
        ui::DrawChoices(460, 80, {"ONE", "TWO"}, 0, 1);
        ui::DrawBoxButton(ui::Rect{470, 200, 140, 40}, "BUTTON", false);
        ui::DrawBoxButton(ui::Rect{470, 260, 140, 40}, "BUTTON", true);
        canvas::Present();
    }
    std::printf("ui_rounded_shapes: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
