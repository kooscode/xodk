// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests the canvas's and XODK UI's choice of video mode (canvas::OpenSettings, <xodk/graphics/canvas.hpp>; ui::Open,
// <xodk/ui/ui.hpp>) in xemu or on a console: the canvas is opened, closed and opened again with other preferred
// modes, through the C++ and the C interface, and each time the mode set, the logical size and a pixel drawn are
// checked against what the console offers (video::NextMode). Each check prints
//     canvas_output_mode: PASS|FAIL <check> (<detail>)
// then "canvas_output_mode: done, P passed, F failed".

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <xodk.h>
#include <xodk.hpp>

namespace canvas = xodk::graphics::canvas;
namespace gpu = xodk::graphics::gpu;
namespace ui = xodk::ui;
namespace video = xodk::graphics::video;

namespace {

using canvas::OutputMode;

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    std::printf("canvas_output_mode: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

const char *Describe(OutputMode mode)
{
    switch (mode) {
    case OutputMode::MODE_720P:
        return "720p";
    case OutputMode::MODE_480P:
        return "480p";
    case OutputMode::MODE_480I:
        return "480i";
    case OutputMode::AUTOMATIC:
        break;
    }
    return "automatic";
}

// Whether the console lists mode (video::NextMode) at its own refresh.
bool IsOffered(OutputMode mode)
{
    int width = mode == OutputMode::MODE_720P ? 1280 : 640;
    int height = mode == OutputMode::MODE_720P ? 720 : 480;
    video::ModeListPosition position;
    video::VideoMode listed;
    while (video::NextMode(position, 32, video::DEFAULT_REFRESH_HZ, &listed)) {
        if (listed.width == width && listed.height == height)
            return video::IsProgressive(listed) == (mode != OutputMode::MODE_480I);
    }
    return false;
}

// The mode a list of preferred modes must give on this console: its first offered one, else 720p when offered, else
// the console's 640 x 480 mode.
OutputMode ExpectedMode(const canvas::OpenSettings &settings)
{
    for (OutputMode mode : settings.preferredModes) {
        if (mode == OutputMode::AUTOMATIC)
            break;
        if (IsOffered(mode))
            return mode;
    }
    if (IsOffered(OutputMode::MODE_720P))
        return OutputMode::MODE_720P;
    return IsOffered(OutputMode::MODE_480P) ? OutputMode::MODE_480P : OutputMode::MODE_480I;
}

// Checks the mode that is set, and the canvas's output size, against expected.
void CheckMode(OutputMode expected, const char *check)
{
    video::VideoMode mode = video::GetMode();
    int width = expected == OutputMode::MODE_720P ? 1280 : 640;
    int height = expected == OutputMode::MODE_720P ? 720 : 480;
    bool progressive = video::IsProgressive(mode);
    char detail[128];
    std::snprintf(detail, sizeof(detail), "%d x %d %s, output %d x %d, expected %s", mode.width, mode.height, progressive ? "progressive" : "interlaced",
                  canvas::GetOutputWidth(), canvas::GetOutputHeight(), Describe(expected));
    bool sameMode = mode.width == width && mode.height == height && progressive == (expected != OutputMode::MODE_480I);
    Report(sameMode && canvas::GetOutputWidth() == width && canvas::GetOutputHeight() == height, check, detail);
}

void CheckLogicalSize(float width, float height, float expectedWidth, float expectedHeight, const char *check)
{
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%.0f x %.0f, expected %.0f x %.0f", static_cast<double>(width), static_cast<double>(height),
                  static_cast<double>(expectedWidth), static_cast<double>(expectedHeight));
    Report(width == expectedWidth && height == expectedHeight, check, detail);
}

// Fills the logical area green, shows it and checks the screen's last pixel.
void CheckDrawing(const char *check)
{
    canvas::Rect all{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
    canvas::FillRects(&all, 1, canvas::Colour{0, 1, 0, 1}, canvas::Blend::NONE);
    canvas::Present();
    gpu::WaitForIdle();
    const uint32_t *front = gpu::GetFrontBuffer();
    auto x = static_cast<uint32_t>(canvas::GetOutputWidth() - 1);
    auto y = static_cast<uint32_t>(canvas::GetOutputHeight() - 1);
    uint32_t pixel = front != nullptr ? front[y * (gpu::GetFramebufferPitch() / 4) + x] & 0x00FFFFFF : 0xDEADBEEF;
    char detail[64];
    std::snprintf(detail, sizeof(detail), "0x%06X at %u, %u, expected 0x00FF00", static_cast<unsigned>(pixel), static_cast<unsigned>(x),
                  static_cast<unsigned>(y));
    Report(pixel == 0x00FF00, check, detail);
}

// Opens the canvas with settings, checks the mode, the logical size and a frame, and closes it.
void TestCanvasOpen(const canvas::OpenSettings &settings, const char *modeCheck, const char *sizeCheck, const char *drawCheck)
{
    OutputMode expected = ExpectedMode(settings);
    if (!canvas::Open(settings)) {
        Report(false, modeCheck, "the canvas did not open");
        return;
    }
    CheckMode(expected, modeCheck);
    CheckLogicalSize(canvas::GetLogicalWidth(), canvas::GetLogicalHeight(), expected == OutputMode::MODE_720P ? 1280 : 640,
                     expected == OutputMode::MODE_720P ? 720 : 480, sizeCheck);
    CheckDrawing(drawCheck);
    canvas::Close();
}

// Opens the widgets with settings and checks the mode and the screen area: 854 units wide at 720p or with the
// console's widescreen setting, else 640.
void TestWidgetsOpen(const canvas::OpenSettings &settings, const char *modeCheck, const char *sizeCheck)
{
    OutputMode expected = ExpectedMode(settings);
    if (!ui::Open(ui::PlainTheme(), false, settings)) {
        Report(false, modeCheck, "the widgets did not open");
        return;
    }
    CheckMode(expected, modeCheck);
    bool wide = expected == OutputMode::MODE_720P || (video::GetEncoderSettings() & video::ENCODER_WIDESCREEN) != 0;
    ui::Rect screen = ui::GetScreenArea();
    CheckLogicalSize(screen.w, screen.h, wide ? 854 : 640, 480, sizeCheck);
    ui::Close();
}

}  // namespace

int main()
{
    std::printf("canvas_output_mode: start\n");
    std::printf("canvas_output_mode: the console offers 720p %d, 480p %d, 480i %d, widescreen %d\n", IsOffered(OutputMode::MODE_720P),
                IsOffered(OutputMode::MODE_480P), IsOffered(OutputMode::MODE_480I),
                (video::GetEncoderSettings() & video::ENCODER_WIDESCREEN) != 0);
    Report(IsOffered(OutputMode::MODE_480P) != IsOffered(OutputMode::MODE_480I), "the console offers 480 lines one way", "progressive or interlaced");

    TestCanvasOpen(canvas::OpenSettings{.preferredModes = {OutputMode::MODE_480P, OutputMode::MODE_480I}}, "preferring 480 lines sets 640 x 480",
                   "its logical size is the mode's", "it draws at 640 x 480");
    TestCanvasOpen(canvas::OpenSettings{.preferredModes = {OutputMode::MODE_720P}}, "reopened preferring 720p", "its logical size is the mode's",
                   "it draws after the reopening");
    // One of 480p and 480i is never offered: the list goes on past it.
    OutputMode missing = IsOffered(OutputMode::MODE_480P) ? OutputMode::MODE_480I : OutputMode::MODE_480P;
    OutputMode offered = IsOffered(OutputMode::MODE_480P) ? OutputMode::MODE_480P : OutputMode::MODE_480I;
    TestCanvasOpen(canvas::OpenSettings{.preferredModes = {missing, offered}}, "a mode the console does not offer gives the next of the list",
                   "its logical size is the mode's", "it draws in that mode");
    TestCanvasOpen(canvas::OpenSettings{.preferredModes = {missing}}, "a list with no offered mode opens as Open() does", "its logical size is the mode's",
                   "it draws in that mode");
    TestCanvasOpen(canvas::OpenSettings{}, "no preferred mode opens as Open() does", "its logical size is the mode's", "it draws in that mode");

    xodk_canvas_open_settings plain{{XODK_CANVAS_OUTPUT_MODE_480P, XODK_CANVAS_OUTPUT_MODE_480I, XODK_CANVAS_OUTPUT_MODE_AUTOMATIC}};
    if (xodk_canvas_open_with_settings(&plain)) {
        CheckMode(offered, "the C interface opens in a preferred mode");
        xodk_video_mode set = xodk_video_get_mode();
        Report(xodk_video_is_progressive(&set) == (offered == OutputMode::MODE_480P), "and tells progressive from interlaced", "");
        xodk_canvas_close();
    } else {
        Report(false, "the C interface opens in a preferred mode", "the canvas did not open");
    }

    TestWidgetsOpen(canvas::OpenSettings{.preferredModes = {offered}}, "the widgets open at 480 lines", "their screen area follows the widescreen setting");
    TestWidgetsOpen(canvas::OpenSettings{.preferredModes = {OutputMode::MODE_720P}}, "the widgets open again at 720p", "their screen area is 854 x 480");
    if (xodk_ui_open_with_settings(nullptr, false, &plain)) {
        CheckMode(offered, "the widgets' C interface opens in a preferred mode");
        xodk_ui_close();
    } else {
        Report(false, "the widgets' C interface opens in a preferred mode", "the widgets did not open");
    }

    // Left open, so the screen shows the last mode set.
    if (canvas::Open(canvas::OpenSettings{.preferredModes = {OutputMode::MODE_720P}}))
        CheckDrawing("the canvas draws once more after the widgets");
    std::printf("canvas_output_mode: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
