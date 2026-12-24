// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests canvas::SetOutputInsets (<xodk/graphics/canvas.hpp>) in xemu or on a console, in whatever mode the canvas
// opens: the logical area is filled with insets set, changed and cleared, and the screen's buffer is read on both
// sides of each edge; a clip rectangle, the offset and a line of text must land inside the insets, insets that leave
// no area are refused, and steady frames with insets allocate nothing. Each check prints
//     canvas_output_insets: PASS|FAIL <check> (<detail>)
// then "canvas_output_insets: done, P passed, F failed".

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <thread>
#include <xodk.h>
#include <xodk.hpp>

namespace canvas = xodk::graphics::canvas;
namespace gpu = xodk::graphics::gpu;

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

constexpr uint32_t WHITE = 0xFFFFFF;
constexpr uint32_t BLACK = 0x000000;
constexpr uint32_t RED = 0xFF0000;
constexpr canvas::Colour WHITE_COLOUR{1, 1, 1, 1};
constexpr canvas::Colour RED_COLOUR{1, 0, 0, 1};

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    std::printf("canvas_output_insets: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

void FillLogicalArea(canvas::Colour colour)
{
    canvas::Rect all{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
    canvas::FillRects(&all, 1, colour, canvas::Blend::NONE);
}

// Shows what was drawn; the screen's buffer is then read with ReadPixel.
void Show()
{
    canvas::Present();
    gpu::WaitForIdle();
}

uint32_t ReadPixel(int x, int y)
{
    const uint32_t *front = gpu::GetFrontBuffer();
    if (front == nullptr)
        return 0xDEADBEEF;
    return front[static_cast<uint32_t>(y) * (gpu::GetFramebufferPitch() / 4) + static_cast<uint32_t>(x)] & 0x00FFFFFF;
}

void CheckPixel(int x, int y, uint32_t expected, const char *check)
{
    uint32_t pixel = ReadPixel(x, y);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "0x%06X at %d, %d, expected 0x%06X", static_cast<unsigned>(pixel), x, y, static_cast<unsigned>(expected));
    Report(pixel == expected, check, detail);
}

// Checks the pixels on both sides of each edge of the insets, halfway along it: inside is inside's colour, outside black.
void CheckEdges(const canvas::OutputInsets &insets, uint32_t inside, const char *leftCheck, const char *topCheck, const char *rightCheck,
                const char *bottomCheck)
{
    int width = canvas::GetOutputWidth();
    int height = canvas::GetOutputHeight();
    bool left = ReadPixel(insets.left, height / 2) == inside && ReadPixel(insets.left - 1, height / 2) == BLACK;
    bool top = ReadPixel(width / 2, insets.top) == inside && ReadPixel(width / 2, insets.top - 1) == BLACK;
    bool right = ReadPixel(width - insets.right - 1, height / 2) == inside && ReadPixel(width - insets.right, height / 2) == BLACK;
    bool bottom = ReadPixel(width / 2, height - insets.bottom - 1) == inside && ReadPixel(width / 2, height - insets.bottom) == BLACK;
    char detail[96];
    std::snprintf(detail, sizeof(detail), "inside 0x%06X, outside 0x%06X", static_cast<unsigned>(ReadPixel(insets.left, height / 2)),
                  static_cast<unsigned>(ReadPixel(insets.left - 1, height / 2)));
    Report(left, leftCheck, detail);
    std::snprintf(detail, sizeof(detail), "inside 0x%06X, outside 0x%06X", static_cast<unsigned>(ReadPixel(width / 2, insets.top)),
                  static_cast<unsigned>(ReadPixel(width / 2, insets.top - 1)));
    Report(top, topCheck, detail);
    std::snprintf(detail, sizeof(detail), "inside 0x%06X, outside 0x%06X", static_cast<unsigned>(ReadPixel(width - insets.right - 1, height / 2)),
                  static_cast<unsigned>(ReadPixel(width - insets.right, height / 2)));
    Report(right, rightCheck, detail);
    std::snprintf(detail, sizeof(detail), "inside 0x%06X, outside 0x%06X", static_cast<unsigned>(ReadPixel(width / 2, height - insets.bottom - 1)),
                  static_cast<unsigned>(ReadPixel(width / 2, height - insets.bottom)));
    Report(bottom, bottomCheck, detail);
}

void CheckCorners(uint32_t expected, const char *check)
{
    int right = canvas::GetOutputWidth() - 1;
    int bottom = canvas::GetOutputHeight() - 1;
    bool all = ReadPixel(0, 0) == expected && ReadPixel(right, 0) == expected && ReadPixel(0, bottom) == expected && ReadPixel(right, bottom) == expected;
    char detail[96];
    std::snprintf(detail, sizeof(detail), "0x%06X 0x%06X 0x%06X 0x%06X, expected 0x%06X", static_cast<unsigned>(ReadPixel(0, 0)),
                  static_cast<unsigned>(ReadPixel(right, 0)), static_cast<unsigned>(ReadPixel(0, bottom)),
                  static_cast<unsigned>(ReadPixel(right, bottom)), static_cast<unsigned>(expected));
    Report(all, check, detail);
}

// The output pixel of a logical position under insets.
int OutputX(float x, const canvas::OutputInsets &insets)
{
    float area = static_cast<float>(canvas::GetOutputWidth() - insets.left - insets.right);
    return insets.left + static_cast<int>(x * area / canvas::GetLogicalWidth());
}

int OutputY(float y, const canvas::OutputInsets &insets)
{
    float area = static_cast<float>(canvas::GetOutputHeight() - insets.top - insets.bottom);
    return insets.top + static_cast<int>(y * area / canvas::GetLogicalHeight());
}

// The box of the screen's red pixels; count 0 when there are none.
struct RedBox {
    int count = 0;
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

RedBox FindRedPixels()
{
    RedBox box;
    for (int y = 0; y < canvas::GetOutputHeight(); y++) {
        for (int x = 0; x < canvas::GetOutputWidth(); x++) {
            if (ReadPixel(x, y) != RED)
                continue;
            if (box.count == 0)
                box = RedBox{0, x, y, x, y};
            box.count++;
            box.left = x < box.left ? x : box.left;
            box.right = x > box.right ? x : box.right;
            box.bottom = y;
        }
    }
    return box;
}

// The steady frame of the allocation check: a fill, a clipped rectangle and a line of text.
void DrawSteadyFrame()
{
    FillLogicalArea(WHITE_COLOUR);
    canvas::ClipRect clip{100, 100, 50, 50};
    canvas::SetClip(&clip);
    FillLogicalArea(RED_COLOUR);
    canvas::SetClip(nullptr);
    canvas::DrawText(16, 16, RED_COLOUR, "INSETS");
    canvas::Present();
}

}  // namespace

int main()
{
    std::printf("canvas_output_insets: start\n");
    if (!canvas::Open()) {
        std::printf("canvas_output_insets: FAIL the canvas opens ()\ncanvas_output_insets: done, 0 passed, 1 failed\n");
        return 1;
    }
    int width = canvas::GetOutputWidth();
    int height = canvas::GetOutputHeight();
    float logicalWidth = canvas::GetLogicalWidth();
    std::printf("canvas_output_insets: output %d x %d\n", width, height);

    // Both buffers white to their edges first, so that black outside the insets is the canvas's doing.
    FillLogicalArea(WHITE_COLOUR);
    Show();
    FillLogicalArea(WHITE_COLOUR);
    Show();
    CheckCorners(WHITE, "without insets the logical area reaches the corners");
    Report(canvas::GetFrameStatistics().draws == 1, "a frame without insets is the title's draws alone", "1 draw");

    const canvas::OutputInsets insets{40, 30, 50, 20};
    Report(canvas::SetOutputInsets(insets.left, insets.top, insets.right, insets.bottom), "insets are set", "40, 30, 50, 20");
    canvas::OutputInsets read = canvas::GetOutputInsets();
    Report(read.left == 40 && read.top == 30 && read.right == 50 && read.bottom == 20, "and read back", "");
    Report(canvas::GetLogicalWidth() == logicalWidth, "the logical size stays", "");
    FillLogicalArea(WHITE_COLOUR);
    Show();
    CheckEdges(insets, WHITE, "the left edge is at the inset", "the top edge is at the inset", "the right edge is at the inset",
               "the bottom edge is at the inset");
    CheckCorners(BLACK, "the corners outside the insets are black");
    char detail[96];
    canvas::FrameStatistics statistics = canvas::GetFrameStatistics();
    std::snprintf(detail, sizeof(detail), "%d draws, %d vertices", statistics.draws, statistics.vertices);
    Report(statistics.draws == 2 && statistics.vertices == 20, "the black outside costs one draw of 16 vertices", detail);
    // The second buffer, which still held a white frame.
    FillLogicalArea(WHITE_COLOUR);
    Show();
    CheckEdges(insets, WHITE, "the left edge in the other buffer", "the top edge in the other buffer", "the right edge in the other buffer",
               "the bottom edge in the other buffer");

    // A clip rectangle in logical units moves and scales with the insets.
    FillLogicalArea(WHITE_COLOUR);
    canvas::ClipRect clip{100, 100, 50, 50};
    canvas::SetClip(&clip);
    FillLogicalArea(RED_COLOUR);
    canvas::SetClip(nullptr);
    Show();
    CheckPixel(OutputX(125, insets), OutputY(125, insets), RED, "a clipped fill lands where the clip is under the insets");
    CheckPixel(OutputX(102, insets), OutputY(102, insets), RED, "its top left is inside the clip");
    CheckPixel(OutputX(97, insets), OutputY(125, insets), WHITE, "left of the clip stays");
    CheckPixel(OutputX(153, insets), OutputY(125, insets), WHITE, "right of the clip stays");
    CheckPixel(OutputX(125, insets), OutputY(153, insets), WHITE, "below the clip stays");

    // A clip rectangle and a fill that reach past the logical area stay inside the insets.
    canvas::ClipRect wide{-200, -200, 400, 400};
    canvas::SetClip(&wide);
    canvas::Rect past{-200, -200, 400, 400};
    canvas::FillRects(&past, 1, RED_COLOUR, canvas::Blend::NONE);
    canvas::SetClip(nullptr);
    canvas::FillRects(&past, 1, RED_COLOUR, canvas::Blend::NONE);
    Show();
    CheckPixel(insets.left, insets.top, RED, "a fill past the corner draws up to the insets");
    CheckPixel(insets.left - 1, insets.top, BLACK, "and not left of them");
    CheckPixel(insets.left, insets.top - 1, BLACK, "nor above them");

    // The offset is in logical units as well.
    FillLogicalArea(WHITE_COLOUR);
    canvas::SetOffset(200, 100);
    canvas::Rect box{0, 0, 20, 20};
    canvas::FillRects(&box, 1, RED_COLOUR, canvas::Blend::NONE);
    canvas::SetOffset(0, 0);
    Show();
    CheckPixel(OutputX(210, insets), OutputY(110, insets), RED, "an offset fill lands at its place under the insets");
    CheckPixel(OutputX(197, insets), OutputY(110, insets), WHITE, "and not before it");

    // A line of text: all of its pixels inside the box its position and size give.
    FillLogicalArea(WHITE_COLOUR);
    canvas::DrawText(0, 0, RED_COLOUR, "INSETS");
    Show();
    RedBox text = FindRedPixels();
    float textWidth = canvas::MeasureText("INSETS", canvas::Font::MODERN_DOS_8X8);
    std::snprintf(detail, sizeof(detail), "%d red pixels, %d, %d to %d, %d", text.count, text.left, text.top, text.right, text.bottom);
    bool inside = text.count > 0 && text.left >= insets.left && text.top >= insets.top && text.right <= OutputX(textWidth, insets) + 1
                  && text.bottom <= OutputY(8, insets) + 1;
    Report(inside, "a line of text at 0, 0 starts at the insets' corner", detail);

    // Insets that leave no area, or are negative, are refused and change nothing.
    Report(!canvas::SetOutputInsets(width / 2, 0, width / 2, 0), "insets that leave no width are refused", "");
    Report(!canvas::SetOutputInsets(0, height, 0, 0), "insets that leave no height are refused", "");
    Report(!canvas::SetOutputInsets(-1, 0, 0, 0), "a negative inset is refused", "");
    read = canvas::GetOutputInsets();
    Report(read.left == 40 && read.top == 30 && read.right == 50 && read.bottom == 20, "the insets stay after a refusal", "");

    // Steady frames with insets allocate nothing.
    for (int frame = 0; frame < 4; frame++)
        DrawSteadyFrame();
    int before = allocations;
    for (int frame = 0; frame < 30; frame++)
        DrawSteadyFrame();
    std::snprintf(detail, sizeof(detail), "%d allocations in 30 frames", allocations - before);
    Report(allocations == before, "steady frames with insets allocate nothing", detail);

    // Changed while the title runs, through the C interface: smaller insets show at once, in both buffers.
    const canvas::OutputInsets smaller{12, 8, 16, 10};
    Report(xodk_canvas_set_output_insets(smaller.left, smaller.top, smaller.right, smaller.bottom), "the C interface sets other insets", "12, 8, 16, 10");
    xodk_canvas_output_insets plain = xodk_canvas_get_output_insets();
    Report(plain.left == 12 && plain.top == 8 && plain.right == 16 && plain.bottom == 10, "and reads them back", "");
    for (int buffer = 0; buffer < 2; buffer++) {
        FillLogicalArea(WHITE_COLOUR);
        Show();
        CheckEdges(smaller, WHITE, "the left edge follows the new insets", "the top edge follows the new insets", "the right edge follows the new insets",
                   "the bottom edge follows the new insets");
    }

    // Cleared: the logical area reaches the corners again.
    Report(canvas::SetOutputInsets(0, 0, 0, 0), "the insets are cleared", "");
    FillLogicalArea(WHITE_COLOUR);
    Show();
    CheckCorners(WHITE, "the corners are white again");
    Report(canvas::GetFrameStatistics().draws == 1, "and the frame is the title's draws alone again", "1 draw");

    // Left on screen for a screenshot: a white area inside the first insets, a clipped red square and a line of text.
    static_cast<void>(canvas::SetOutputInsets(insets.left, insets.top, insets.right, insets.bottom));
    for (int buffer = 0; buffer < 2; buffer++)
        DrawSteadyFrame();
    std::printf("canvas_output_insets: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
