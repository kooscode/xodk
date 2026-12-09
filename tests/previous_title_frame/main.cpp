// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The picture a title leaves for the next one: the first run draws a pattern through the GPU (its tiled framebuffers),
// then relaunches itself; the GPU's shutdown at the reboot copies the frame on screen into the block the kernel keeps.
// The relaunched run checks that the display still shows that copy, that TakePreviousTitleFrame gives it with the mode's
// size and depth and the pattern's pixels, that SetMode keeping the picture copies it, and that ReleasePreviousTitleFrame
// frees it. Each check prints PASS or FAIL to the debug output ("previous_title_frame: PASS ..."), then
// "previous_title_frame: done, N passed, M failed". The test draws its own pictures, so it shows no status screen.

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <xodk.hpp>

using namespace xodk::graphics;

namespace {

constexpr uintptr_t PCRTC_START = 0xFD600800;
constexpr uintptr_t PHYSICAL_ADDRESS_MASK = 0x7FFFFFFF;
constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

// The launch data the first run hands the relaunched one.
constexpr char RELAUNCHED[] = "previous_title_frame relaunched";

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
    std::snprintf(line, sizeof(line), "previous_title_frame: %s %s %s\n", success ? "PASS" : "FAIL", check, detail);
    Log(line);
}

void Finish()
{
    char line[96];
    std::snprintf(line, sizeof(line), "previous_title_frame: done, %d passed, %d failed\n", passed, failed);
    Log(line);
}

uint32_t PatternAt(int x, int y)
{
    return 0xFF000000 | ((static_cast<uint32_t>(x) * 0x010203) ^ (static_cast<uint32_t>(y) << 8));
}

// How many of a grid of the picture's pixels differ from the pattern.
int CountMismatches(const uint8_t *pixels, uint32_t pitch)
{
    int mismatches = 0;
    for (int y = 0; y < HEIGHT; y += 7) {
        const auto *line = reinterpret_cast<const uint32_t *>(pixels + y * pitch);
        for (int x = 0; x < WIDTH; x += 5) {
            if ((line[x] & 0x00FFFFFF) != (PatternAt(x, y) & 0x00FFFFFF))
                mismatches++;
        }
    }
    return mismatches;
}

// The first run: the pattern on screen through the GPU, then the relaunch.
int DrawAndRelaunch()
{
    char detail[160];
    if (!video::SetMode(WIDTH, HEIGHT, 32, video::DEFAULT_REFRESH_HZ)) {
        Report(false, "set mode", "640 x 480 x 32 refused");
        Finish();
        return 1;
    }
    gpu::InitializeResult started = gpu::Initialize();
    if (started != gpu::InitializeResult::SUCCESS) {
        Report(false, "start the GPU", gpu::DescribeInitializeResult(started));
        Finish();
        return 1;
    }
    // Every framebuffer gets the pattern, so whichever is on screen at the reboot holds it.
    for (int frame = 0; frame < gpu::GetFramebufferCount() + 1; frame++) {
        gpu::WaitForIdle();
        auto *back = reinterpret_cast<uint8_t *>(gpu::GetBackBuffer());
        uint32_t pitch = gpu::GetFramebufferPitch();
        for (int y = 0; y < HEIGHT; y++) {
            auto *line = reinterpret_cast<uint32_t *>(back + y * pitch);
            for (int x = 0; x < WIDTH; x++)
                line[x] = PatternAt(x, y);
        }
        // A frame waits while the one before it is still queued.
        int tries = 0;
        while (!gpu::FinishFrame() && tries++ < 30)
            static_cast<void>(gpu::WaitForVerticalBlank());
        if (tries > 30) {
            Report(false, "show the pattern", "a frame stayed queued for 30 vertical blanks");
            Finish();
            return 1;
        }
    }
    for (int wait = 0; wait < 10; wait++)
        static_cast<void>(gpu::WaitForVerticalBlank());
    std::snprintf(detail, sizeof(detail), "pitch %lu", static_cast<unsigned long>(gpu::GetFramebufferPitch()));
    Report(true, "pattern on screen", detail);
    Finish();
    // Time for the log reader to take the lines before the reboot.
    std::this_thread::sleep_for(std::chrono::seconds(3));

    char path[256];
    std::array<uint8_t, xodk::title::LAUNCH_DATA_BYTES> data{};
    std::memcpy(data.data(), RELAUNCHED, sizeof(RELAUNCHED));
    bool launched = xodk::title::GetImagePath(path, sizeof(path)) && xodk::title::LaunchTitle(path, data.data());
    Report(launched, "relaunch", "LaunchTitle returned");
    return 1;
}

// The relaunched run: the previous frame checked, kept, and freed.
void CheckPreviousTitleFrame()
{
    char detail[160];
    video::PreviousTitleFrame picture{};
    bool taken = video::TakePreviousTitleFrame(&picture);
    Report(taken, "take the previous title's frame", taken ? "" : "none left");
    if (!taken)
        return;

    std::snprintf(detail, sizeof(detail), "%d x %d x %d, pitch %lu", picture.width, picture.height, picture.bitsPerPixel,
                  static_cast<unsigned long>(picture.pitch));
    Report(picture.width == WIDTH && picture.height == HEIGHT && picture.bitsPerPixel == 32 && picture.pitch == WIDTH * 4, "its size", detail);

    uintptr_t scanout = *reinterpret_cast<volatile uint32_t *>(PCRTC_START) & PHYSICAL_ADDRESS_MASK;
    uintptr_t pixels = reinterpret_cast<uintptr_t>(picture.pixels) & PHYSICAL_ADDRESS_MASK;
    std::snprintf(detail, sizeof(detail), "scan-out %08lx, picture %08lx", static_cast<unsigned long>(scanout), static_cast<unsigned long>(pixels));
    Report(scanout == pixels, "on screen at the start", detail);

    int mismatches = CountMismatches(picture.pixels, picture.pitch);
    std::snprintf(detail, sizeof(detail), "%d of the sampled pixels differ", mismatches);
    Report(mismatches == 0, "its pixels", detail);

    bool modeSet = video::SetMode(WIDTH, HEIGHT, 32, video::DEFAULT_REFRESH_HZ, video::StartPicture::KEEP);
    mismatches = modeSet ? CountMismatches(video::GetFramebuffer(), WIDTH * 4) : -1;
    std::snprintf(detail, sizeof(detail), "%d of the sampled pixels differ", mismatches);
    Report(modeSet && mismatches == 0, "SetMode keeping it", detail);

    video::ReleasePreviousTitleFrame();
    video::PreviousTitleFrame again{};
    Report(!video::TakePreviousTitleFrame(&again), "released", "");
}

}  // namespace

int main()
{
    const uint8_t *launchData = nullptr;
    bool relaunched = xodk::title::GetLaunchData(&launchData) == xodk::title::LaunchKind::BY_TITLE && launchData != nullptr
                      && std::memcmp(launchData, RELAUNCHED, sizeof(RELAUNCHED)) == 0;
    if (!relaunched)
        return DrawAndRelaunch();
    Log("previous_title_frame: relaunched\n");
    CheckPreviousTitleFrame();
    Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
