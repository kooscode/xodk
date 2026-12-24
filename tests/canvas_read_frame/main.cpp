// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests canvas::ReadFrame (<xodk/graphics/canvas.hpp>) in xemu or on a console: frames of a known pattern, each in a
// colour of its own, are presented and read back at once, so a read that gave the frame before the one shown would
// be caught; what is drawn after a Present must not be in the read, and a wrong size is refused. Each check prints
//     canvas_read_frame: PASS|FAIL <check> (<detail>)
// then "canvas_read_frame: done, P passed, F failed".

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>
#include <xodk.h>
#include <xodk.hpp>

namespace canvas = xodk::graphics::canvas;

namespace {

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    std::printf("canvas_read_frame: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

// The pattern of a frame: the screen in colour, a black square 40 units in from the top left corner, 60 units a
// side, and a white one at the bottom right corner.
void DrawPattern(canvas::Colour colour)
{
    float width = canvas::GetLogicalWidth();
    float height = canvas::GetLogicalHeight();
    canvas::Rect all{0, 0, width, height};
    canvas::FillRects(&all, 1, colour, canvas::Blend::NONE);
    canvas::Rect square{40, 40, 60, 60};
    canvas::FillRects(&square, 1, canvas::Colour{0, 0, 0, 1}, canvas::Blend::NONE);
    canvas::Rect corner{width - 60, height - 60, 60, 60};
    canvas::FillRects(&corner, 1, canvas::Colour{1, 1, 1, 1}, canvas::Blend::NONE);
}

// Whether pixels hold the pattern in colour (0xAARRGGBB with alpha 0xFF).
bool HoldsPattern(const std::vector<uint32_t> &pixels, int width, int height, uint32_t colour, char *detail, size_t detailSize)
{
    auto at = [&pixels, width](int x, int y) {
        return pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
    };
    uint32_t first = at(0, 0);
    uint32_t inSquare = at(70, 70);
    uint32_t afterSquare = at(110, 70);
    uint32_t middle = at(width / 2, height / 2);
    uint32_t last = at(width - 1, height - 1);
    uint32_t beforeCorner = at(width - 70, height - 70);
    std::snprintf(detail, detailSize, "corner %08lX square %08lX middle %08lX last %08lX, colour %08lX", static_cast<unsigned long>(first),
                  static_cast<unsigned long>(inSquare), static_cast<unsigned long>(middle), static_cast<unsigned long>(last),
                  static_cast<unsigned long>(colour));
    return first == colour && inSquare == 0xFF000000 && afterSquare == colour && middle == colour && last == 0xFFFFFFFF && beforeCorner == colour;
}

}  // namespace

int main()
{
    std::printf("canvas_read_frame: start\n");
    if (!canvas::Open()) {
        std::printf("canvas_read_frame: FAIL the canvas opens ()\ncanvas_read_frame: done, 0 passed, 1 failed\n");
        return 1;
    }
    int width = canvas::GetOutputWidth();
    int height = canvas::GetOutputHeight();
    std::vector<uint32_t> pixels(static_cast<size_t>(width) * static_cast<size_t>(height));
    char detail[160];
    Report(!canvas::ReadFrame(pixels.data(), width, height), "no frame is read before the first is shown", "");

    // Six frames, each in another colour, each read as soon as it is presented: the read is the frame just shown.
    struct Frame {
        canvas::Colour colour;
        uint32_t pixel;
    };
    const Frame frames[6] = {{{1, 0, 0, 1}, 0xFFFF0000}, {{0, 1, 0, 1}, 0xFF00FF00}, {{0, 0, 1, 1}, 0xFF0000FF},
                             {{1, 1, 0, 1}, 0xFFFFFF00}, {{0, 1, 1, 1}, 0xFF00FFFF}, {{1, 0, 1, 1}, 0xFFFF00FF}};
    bool every = true;
    for (const Frame &frame : frames) {
        DrawPattern(frame.colour);
        canvas::Present();
        bool read = canvas::ReadFrame(pixels.data(), width, height);
        bool holds = read && HoldsPattern(pixels, width, height, frame.pixel, detail, sizeof(detail));
        if (!holds)
            Report(false, "a frame read after its Present is that frame", read ? detail : "ReadFrame returned false");
        every = every && holds;
    }
    Report(every, "six frames in a row are each read as they were shown", "the pattern in the frame's own colour");

    // Drawing after the Present is not on screen yet: the read is still the last frame shown.
    DrawPattern(canvas::Colour{0.5f, 0.5f, 0.5f, 1});
    bool read = canvas::ReadFrame(pixels.data(), width, height);
    Report(read && HoldsPattern(pixels, width, height, frames[5].pixel, detail, sizeof(detail)), "what is drawn after the Present is not in the read", detail);
    canvas::Present();
    read = canvas::ReadFrame(pixels.data(), width, height);
    Report(read && (pixels[0] & 0x00FFFFFF) == 0x808080, "and is in it once presented, the read having left the frame's draws alone", "");

    Report(!canvas::ReadFrame(pixels.data(), width - 1, height) && !canvas::ReadFrame(pixels.data(), width, height + 1), "another size is refused", "");
    Report(!canvas::ReadFrame(nullptr, width, height), "no buffer is refused", "");

    // Under insets the read is the whole output: black outside them.
    static_cast<void>(canvas::SetOutputInsets(20, 10, 20, 10));
    DrawPattern(frames[0].colour);
    canvas::Present();
    read = xodk_canvas_read_frame(pixels.data(), width, height);
    auto at = [&pixels, width](int x, int y) {
        return pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
    };
    std::snprintf(detail, sizeof(detail), "outside %08lX, inside %08lX", static_cast<unsigned long>(at(19, 9)), static_cast<unsigned long>(at(20, 10)));
    Report(read && at(19, 9) == 0xFF000000 && at(20, 10) == 0xFFFF0000 && at(width - 1, height - 1) == 0xFF000000,
           "the C interface reads the whole output, insets included", detail);

    std::printf("canvas_read_frame: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
