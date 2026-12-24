// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests canvas::FillRectsSnapped and GetPixelsPerLogicalUnit (<xodk/graphics/canvas.hpp>) in xemu or on a console, with
// a logical size that does not divide the output (854 x 500 units over 640 x 480 pixels): rows and columns of equal
// squares are filled, shown and read back from the screen's buffer, and the widths of the squares and of the gaps
// between them are counted in pixels. Each check prints
//     canvas_snapped_fills: PASS|FAIL <check> (<detail>)
// then "canvas_snapped_fills: done, P passed, F failed".

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <xodk.h>
#include <xodk.hpp>

namespace canvas = xodk::graphics::canvas;
namespace gpu = xodk::graphics::gpu;

namespace {

constexpr canvas::Colour WHITE{1, 1, 1, 1};
constexpr int SQUARES = 16;
// The squares' pitch in output pixels where the test picks one of whole pixels.
constexpr float WHOLE_PITCH = 4;

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    std::printf("canvas_snapped_fills: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

// The narrowest and widest of the white runs and of the black gaps between them, along a line of the screen.
struct Runs {
    int count = 0;
    int narrowest = 1 << 20;
    int widest = 0;
    int narrowestGap = 1 << 20;
    int widestGap = 0;
};

// Reads the runs along the output row or column at line (a row when alongX).
Runs ReadRuns(int line, bool alongX)
{
    const uint32_t *front = gpu::GetFrontBuffer();
    Runs runs;
    if (front == nullptr)
        return runs;
    uint32_t pitch = gpu::GetFramebufferPitch() / 4;
    int length = alongX ? canvas::GetOutputWidth() : canvas::GetOutputHeight();
    int run = 0;
    int gap = 0;
    for (int position = 0; position < length; position++) {
        uint32_t pixel = alongX ? front[static_cast<uint32_t>(line) * pitch + static_cast<uint32_t>(position)]
                                : front[static_cast<uint32_t>(position) * pitch + static_cast<uint32_t>(line)];
        bool white = (pixel & 0x00FFFFFF) == 0x00FFFFFF;
        if (white) {
            if (run == 0 && runs.count > 0) {
                runs.narrowestGap = std::min(runs.narrowestGap, gap);
                runs.widestGap = std::max(runs.widestGap, gap);
            }
            run++;
            gap = 0;
            continue;
        }
        if (run > 0) {
            runs.count++;
            runs.narrowest = std::min(runs.narrowest, run);
            runs.widest = std::max(runs.widest, run);
        }
        run = 0;
        gap++;
    }
    return runs;
}

// A row (alongX) or a column of SQUARES squares of size units, every other one of the pitch left out, from 100, 100.
std::array<canvas::Rect, SQUARES> MakeSquares(float size, float pitch, bool alongX)
{
    std::array<canvas::Rect, SQUARES> squares{};
    for (int index = 0; index < SQUARES; index++) {
        float along = 100 + static_cast<float>(index) * 2 * pitch;
        squares[static_cast<size_t>(index)] = alongX ? canvas::Rect{along, 100, size, 40} : canvas::Rect{100, along, 40, size};
    }
    return squares;
}

// Fills squares on black, snapped or not, shows them and reads the runs across them.
Runs DrawAndRead(const std::array<canvas::Rect, SQUARES> &squares, bool snapped, bool alongX)
{
    canvas::Rect all{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
    canvas::FillRects(&all, 1, canvas::Colour{0, 0, 0, 1}, canvas::Blend::NONE);
    if (snapped)
        canvas::FillRectsSnapped(squares.data(), SQUARES, WHITE, canvas::Blend::NONE);
    else
        canvas::FillRects(squares.data(), SQUARES, WHITE, canvas::Blend::NONE);
    canvas::Present();
    gpu::WaitForIdle();
    // A line through the middle of the squares' other side: 20 units into their 40.
    canvas::Point pixels = canvas::GetPixelsPerLogicalUnit();
    canvas::Point offset = canvas::GetOffset();
    int line = static_cast<int>(alongX ? (120 + offset.y) * pixels.y : (120 + offset.x) * pixels.x);
    return ReadRuns(line, alongX);
}

void CheckRuns(const Runs &runs, int width, int narrowestGap, int widestGap, const char *check)
{
    char detail[128];
    std::snprintf(detail, sizeof(detail), "%d squares %d to %d pixels, gaps %d to %d", runs.count, runs.narrowest, runs.widest, runs.narrowestGap,
                  runs.widestGap);
    bool same = runs.count == SQUARES && runs.narrowest == width && runs.widest == width;
    Report(same && runs.narrowestGap >= narrowestGap && runs.widestGap <= widestGap, check, detail);
}

}  // namespace

int main()
{
    std::printf("canvas_snapped_fills: start\n");
    // 640 x 480 pixels where the console offers them, under a logical size that divides neither side.
    canvas::OpenSettings settings{.preferredModes = {canvas::OutputMode::MODE_480P, canvas::OutputMode::MODE_480I}};
    if (!canvas::Open(settings)) {
        std::printf("canvas_snapped_fills: FAIL the canvas opens ()\ncanvas_snapped_fills: done, 0 passed, 1 failed\n");
        return 1;
    }
    canvas::SetLogicalSize(854, 500);
    canvas::Point pixels = canvas::GetPixelsPerLogicalUnit();
    char detail[128];
    std::snprintf(detail, sizeof(detail), "%.4f x %.4f, output %d x %d", static_cast<double>(pixels.x), static_cast<double>(pixels.y),
                  canvas::GetOutputWidth(), canvas::GetOutputHeight());
    bool unitSize = std::fabs(pixels.x - static_cast<float>(canvas::GetOutputWidth()) / 854) < 0.0001f
                    && std::fabs(pixels.y - static_cast<float>(canvas::GetOutputHeight()) / 500) < 0.0001f;
    Report(unitSize, "the pixels a logical unit takes are the output over the logical size", detail);
    float cPixelsX = 0;
    float cPixelsY = 0;
    xodk_canvas_get_pixels_per_logical_unit(&cPixelsX, &cPixelsY);
    Report(cPixelsX == pixels.x && cPixelsY == pixels.y, "the C interface gives the same", "");

    // Squares 5 units wide, one every 11 units: 3.75 pixels wide at 640 over 854, each starting at another part of a
    // pixel. Plain fills take the pixels whose centres a
    // square covers, so equal squares differ by a pixel; snapped ones are all the rounded width.
    int rounded = static_cast<int>(std::lround(5 * pixels.x));
    Runs plain = DrawAndRead(MakeSquares(5, 5.5f, true), false, true);
    std::snprintf(detail, sizeof(detail), "%d squares %d to %d pixels", plain.count, plain.narrowest, plain.widest);
    Report(plain.count == SQUARES && plain.widest - plain.narrowest == 1, "plain fills of equal squares differ by a pixel in width", detail);
    CheckRuns(DrawAndRead(MakeSquares(5, 5.5f, true), true, true), rounded, rounded - 1, rounded + 2, "snapped fills of equal squares are all one width");
    int roundedY = static_cast<int>(std::lround(5 * pixels.y));
    CheckRuns(DrawAndRead(MakeSquares(5, 5.5f, false), true, false), roundedY, roundedY - 1, roundedY + 2, "and all one height down a column");

    // At a pitch of whole pixels the squares and the gaps are all that pitch.
    auto whole = static_cast<int>(WHOLE_PITCH);
    CheckRuns(DrawAndRead(MakeSquares(WHOLE_PITCH / pixels.x, WHOLE_PITCH / pixels.x, true), true, true), whole, whole, whole,
              "at a pitch of whole pixels the squares and the gaps are even");
    CheckRuns(DrawAndRead(MakeSquares(WHOLE_PITCH / pixels.y, WHOLE_PITCH / pixels.y, false), true, false), whole, whole, whole,
              "and even down a column");

    // An offset of a part of a pixel keeps them on whole pixels.
    canvas::SetOffset(0.3f, 0.6f);
    CheckRuns(DrawAndRead(MakeSquares(WHOLE_PITCH / pixels.x, WHOLE_PITCH / pixels.x, true), true, true), whole, whole, whole,
              "an offset of part of a pixel keeps them even");
    canvas::SetOffset(0, 0);

    // One state, vertices that follow each other: the background and the squares are one draw; and through the C
    // interface the same squares.
    std::array<canvas::Rect, SQUARES> squares = MakeSquares(WHOLE_PITCH / pixels.x, WHOLE_PITCH / pixels.x, true);
    canvas::Rect all{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
    canvas::FillRects(&all, 1, canvas::Colour{0, 0, 0, 1}, canvas::Blend::NONE);
    xodk_canvas_fill_rects_snapped(reinterpret_cast<const xodk_canvas_rect *>(squares.data()), SQUARES, xodk_canvas_colour{1, 1, 1, 1},
                                   XODK_CANVAS_BLEND_NONE);
    canvas::Present();
    gpu::WaitForIdle();
    canvas::FrameStatistics statistics = canvas::GetFrameStatistics();
    std::snprintf(detail, sizeof(detail), "%d draws, %d vertices", statistics.draws, statistics.vertices);
    Report(statistics.draws == 1 && statistics.vertices == 4 + SQUARES * 4, "snapped fills join the draw before them", detail);
    CheckRuns(ReadRuns(static_cast<int>(120 * pixels.y), true), whole, whole, whole, "the C interface fills the same squares");

    std::printf("canvas_snapped_fills: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
