// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The picture a title leaves for the next one, over four runs of this title, which launches itself:
// 1. draws a pattern through the GPU (its tiled framebuffers) and launches run 2; the GPU's shutdown at the reboot
//    copies the frame on screen into the block the kernel keeps.
// 2. checks that the display still shows that copy, that TakePreviousTitleFrame gives it with the mode's size and
//    depth and the pattern's pixels, that SetMode keeping the picture copies it, and that ReleasePreviousTitleFrame
//    frees it; then draws the pattern inverted and launches run 3.
// 3. is a launcher that passes through: it sets no video mode and starts no GPU, reports whether the kernel still holds
//    the frame and shows it, waits (for a screenshot) and launches run 4 with a launch page.
// 4. checks that the frame run 2 left came through the launcher: taken, with its size, pitch and pixels, and kept by
//    SetMode.
// Each check prints "previous_title_frame: PASS|FAIL <check> (<detail>)" to the debug output and to log.txt in the
// title's folder; the counts go from run to run in the launch data, and the last run (or one that cannot go on) prints
// "previous_title_frame: done, N passed, M failed". The test draws its own pictures, so it shows no status screen.

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <xodk.hpp>
#include <xodk/console/kernel.h>

using namespace xodk::graphics;

namespace {

constexpr uintptr_t PCRTC_START = 0xFD600800;
constexpr uintptr_t PHYSICAL_ADDRESS_MASK = 0x7FFFFFFF;
constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

// How long the launcher of run 3 stays, for a screenshot of what the screen shows meanwhile.
constexpr std::chrono::seconds LAUNCHER_STAY(8);

// The launch data each run hands the next: the mark, the run it starts, and the checks counted so far.
struct RunData {
    char mark[32];
    uint32_t run;
    int32_t passed;
    int32_t failed;
};

constexpr char MARK[32] = "previous_title_frame run";

int passed = 0;
int failed = 0;

// Each line goes to the debug output and to log.txt in the title's folder, which outlives the relaunch.
void Log(const char *line)
{
    xodk::debug::output::Print("%s", line);
    if (FILE *file = std::fopen("D:\\log.txt", "a")) {
        std::fputs(line, file);
        std::fclose(file);
    }
}

void Report(bool success, const char *check, const char *detail)
{
    if (success)
        passed++;
    else
        failed++;
    char line[256];
    std::snprintf(line, sizeof(line), "previous_title_frame: %s %s (%s)\n", success ? "PASS" : "FAIL", check, detail);
    Log(line);
}

[[noreturn]] void Finish()
{
    char line[96];
    std::snprintf(line, sizeof(line), "previous_title_frame: done, %d passed, %d failed\n", passed, failed);
    Log(line);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}

// The pattern of runs 1 and 2: run 2's is run 1's inverted, so a frame left over from run 1 does not pass for it.
uint32_t PatternAt(int x, int y, bool inverted)
{
    uint32_t color = (static_cast<uint32_t>(x) * 0x010203) ^ (static_cast<uint32_t>(y) << 8);
    return 0xFF000000 | ((inverted ? ~color : color) & 0x00FFFFFF);
}

// How many of a grid of the picture's pixels differ from the pattern.
int CountMismatches(const uint8_t *pixels, uint32_t pitch, bool inverted)
{
    int mismatches = 0;
    for (int y = 0; y < HEIGHT; y += 7) {
        const auto *line = reinterpret_cast<const uint32_t *>(pixels + y * pitch);
        for (int x = 0; x < WIDTH; x += 5) {
            if ((line[x] & 0x00FFFFFF) != (PatternAt(x, y, inverted) & 0x00FFFFFF))
                mismatches++;
        }
    }
    return mismatches;
}

// Launches this title again as run, with the counts so far; returns only when the launch failed.
void LaunchRun(uint32_t run, bool withLaunchPage)
{
    RunData data{};
    std::memcpy(data.mark, MARK, sizeof(MARK));
    data.run = run;
    // The launch itself counts as passed: the run it starts would not report otherwise.
    data.passed = passed + 1;
    data.failed = failed;
    // Time for the log reader to take the lines before the reboot.
    std::this_thread::sleep_for(std::chrono::seconds(3));
    char path[256];
    bool launched = false;
    if (xodk::title::GetImagePath(path, sizeof(path))) {
        if (withLaunchPage) {
            xodk::title::LaunchPage page{static_cast<uint32_t>(xodk::title::LaunchKind::BY_TITLE), xodk::title::GetTitleId(), &data, sizeof(data)};
            launched = xodk::title::LaunchTitle(path, page);
        } else {
            std::array<uint8_t, xodk::title::LAUNCH_DATA_BYTES> bytes{};
            std::memcpy(bytes.data(), &data, sizeof(data));
            launched = xodk::title::LaunchTitle(path, bytes.data());
        }
    }
    char detail[32];
    std::snprintf(detail, sizeof(detail), "run %lu", static_cast<unsigned long>(run));
    Report(launched, "launch the next run", detail);
}

// The pattern on screen through the GPU, in the mode already set; false when the GPU did not start or show it.
bool ShowPattern(bool inverted)
{
    char detail[160];
    gpu::InitializeResult started = gpu::Initialize();
    if (started != gpu::InitializeResult::SUCCESS) {
        Report(false, "start the GPU", gpu::DescribeInitializeResult(started));
        return false;
    }
    // Every framebuffer gets the pattern, so whichever is on screen at the reboot holds it.
    for (int frame = 0; frame < gpu::GetFramebufferCount() + 1; frame++) {
        gpu::WaitForIdle();
        auto *back = reinterpret_cast<uint8_t *>(gpu::GetBackBuffer());
        uint32_t pitch = gpu::GetFramebufferPitch();
        for (int y = 0; y < HEIGHT; y++) {
            auto *line = reinterpret_cast<uint32_t *>(back + y * pitch);
            for (int x = 0; x < WIDTH; x++)
                line[x] = PatternAt(x, y, inverted);
        }
        // A frame waits while the one before it is still queued.
        int tries = 0;
        while (!gpu::FinishFrame() && tries++ < 30)
            static_cast<void>(gpu::WaitForVerticalBlank());
        if (tries > 30) {
            Report(false, "show the pattern", "a frame stayed queued for 30 vertical blanks");
            return false;
        }
    }
    for (int wait = 0; wait < 10; wait++)
        static_cast<void>(gpu::WaitForVerticalBlank());
    std::snprintf(detail, sizeof(detail), "%s, pitch %lu", inverted ? "inverted" : "plain", static_cast<unsigned long>(gpu::GetFramebufferPitch()));
    Report(true, "pattern on screen", detail);
    return true;
}

// Run 1: the pattern on screen through the GPU, then the launch of run 2.
void DrawFirstPattern()
{
    if (!video::SetMode(WIDTH, HEIGHT, 32, video::DEFAULT_REFRESH_HZ)) {
        Report(false, "set mode", "640 x 480 x 32 refused");
        return;
    }
    if (ShowPattern(false))
        LaunchRun(2, false);
}

// The frame the previous run left: taken, with the mode's size and the pattern's pixels, and kept by SetMode. name
// starts each check's name. False when there was none to take.
bool CheckFrame(const char *name, bool inverted)
{
    char check[96];
    char detail[160];
    video::PreviousTitleFrame picture{};
    bool taken = video::TakePreviousTitleFrame(&picture);
    std::snprintf(check, sizeof(check), "%stake the previous title's frame", name);
    Report(taken, check, taken ? "taken" : "none left");
    if (!taken)
        return false;

    std::snprintf(check, sizeof(check), "%sits size", name);
    std::snprintf(detail, sizeof(detail), "%d x %d x %d, pitch %lu", picture.width, picture.height, picture.bitsPerPixel,
                  static_cast<unsigned long>(picture.pitch));
    Report(picture.width == WIDTH && picture.height == HEIGHT && picture.bitsPerPixel == 32 && picture.pitch == WIDTH * 4, check, detail);

    uintptr_t scanout = *reinterpret_cast<volatile uint32_t *>(PCRTC_START) & PHYSICAL_ADDRESS_MASK;
    uintptr_t pixels = reinterpret_cast<uintptr_t>(picture.pixels) & PHYSICAL_ADDRESS_MASK;
    std::snprintf(check, sizeof(check), "%son screen at the start", name);
    std::snprintf(detail, sizeof(detail), "scan-out %08lx, picture %08lx", static_cast<unsigned long>(scanout), static_cast<unsigned long>(pixels));
    Report(scanout == pixels, check, detail);

    int mismatches = CountMismatches(picture.pixels, picture.pitch, inverted);
    std::snprintf(check, sizeof(check), "%sits pixels", name);
    std::snprintf(detail, sizeof(detail), "%d of the sampled pixels differ", mismatches);
    Report(mismatches == 0, check, detail);

    bool modeSet = video::SetMode(WIDTH, HEIGHT, 32, video::DEFAULT_REFRESH_HZ, video::StartPicture::KEEP);
    mismatches = modeSet ? CountMismatches(video::GetFramebuffer(), WIDTH * 4, inverted) : -1;
    std::snprintf(check, sizeof(check), "%sSetMode keeping it", name);
    std::snprintf(detail, sizeof(detail), "%d of the sampled pixels differ", mismatches);
    Report(modeSet && mismatches == 0, check, detail);

    video::ReleasePreviousTitleFrame();
    video::PreviousTitleFrame again{};
    std::snprintf(check, sizeof(check), "%sreleased", name);
    Report(!video::TakePreviousTitleFrame(&again), check, "nothing left to take");
    return true;
}

// Run 2: run 1's frame checked, then the inverted pattern for the launcher of run 3 to pass on.
void CheckFirstPattern()
{
    // CheckFrame sets the mode once it has a frame.
    bool modeSet = CheckFrame("", false);
    if (!modeSet && !video::SetMode(WIDTH, HEIGHT, 32, video::DEFAULT_REFRESH_HZ)) {
        Report(false, "set mode", "640 x 480 x 32 refused");
        return;
    }
    if (ShowPattern(true))
        LaunchRun(3, false);
}

// What the kernel holds of the previous title's frame, as a check's detail: the block's address and the physical
// address of its pixels (the block's second word), beside the address the display scans out.
void DescribeSavedBlock(char *detail, size_t size)
{
    auto *block = static_cast<const uint32_t *>(AvGetSavedDataAddress());
    uintptr_t scanout = *reinterpret_cast<volatile uint32_t *>(PCRTC_START) & PHYSICAL_ADDRESS_MASK;
    if (block == nullptr) {
        std::snprintf(detail, size, "AvGetSavedDataAddress is null, scan-out %08lx", static_cast<unsigned long>(scanout));
        return;
    }
    std::snprintf(detail, size, "block %p, pixels %08lx, scan-out %08lx", static_cast<const void *>(block), static_cast<unsigned long>(block[1]),
                  static_cast<unsigned long>(scanout));
}

// Run 3: a launcher that sets no video mode and starts no GPU, and only launches run 4 with a launch page.
void PassThrough()
{
    char detail[160];
    DescribeSavedBlock(detail, sizeof(detail));
    auto *block = static_cast<const uint32_t *>(AvGetSavedDataAddress());
    Report(block != nullptr, "launcher: the kernel holds the frame", detail);
    uintptr_t scanout = *reinterpret_cast<volatile uint32_t *>(PCRTC_START) & PHYSICAL_ADDRESS_MASK;
    Report(block != nullptr && scanout == block[1], "launcher: the frame is on screen", detail);
    Log("previous_title_frame: launcher staying\n");
    std::this_thread::sleep_for(LAUNCHER_STAY);
    LaunchRun(4, true);
}

// Run 4: the frame run 2 left, handed on by the launcher.
void CheckPassedFrame()
{
    char detail[160];
    DescribeSavedBlock(detail, sizeof(detail));
    Report(AvGetSavedDataAddress() != nullptr, "after the launcher: the kernel holds the frame", detail);
    static_cast<void>(CheckFrame("after the launcher: ", true));
}

}  // namespace

int main()
{
    const uint8_t *launchData = nullptr;
    uint32_t run = 1;
    if (xodk::title::GetLaunchData(&launchData) == xodk::title::LaunchKind::BY_TITLE && launchData != nullptr) {
        RunData data;
        std::memcpy(&data, launchData, sizeof(data));
        if (std::memcmp(data.mark, MARK, sizeof(MARK)) == 0) {
            run = data.run;
            passed = data.passed;
            failed = data.failed;
        }
    }
    char line[64];
    std::snprintf(line, sizeof(line), "previous_title_frame: run %lu\n", static_cast<unsigned long>(run));
    Log(line);
    switch (run) {
    case 1:
        DrawFirstPattern();
        break;
    case 2:
        CheckFirstPattern();
        break;
    case 3:
        PassThrough();
        break;
    default:
        CheckPassedFrame();
        break;
    }
    // The last run, or one that could not launch the next.
    Finish();
}
