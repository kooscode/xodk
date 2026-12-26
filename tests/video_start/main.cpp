// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// How the screen starts: SetMode keeping the picture on screen or starting black, the GPU leaving a kept picture on
// screen until its first frame (at the mode's pitch and at a different one), and Play keeping a splash until the
// video's first frame, and the debug screen drawn from another thread while modes change and the framebuffer is given
// back (the frees must wait for the drawing). Each check prints PASS or FAIL to the debug output ("video_start: PASS
// ..."), then "video_start: done, N failed". The test draws its own pictures, so it shows no status screen.

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <atomic>
#include <cstring>
#include <string>
#include <thread>
#include <xodk.hpp>

using namespace xodk::graphics;
namespace media = xodk::media::video;

namespace {

constexpr const char *CLIP = "D:\\clips\\bars_640x480.mpg";
constexpr uintptr_t PCRTC_START = 0xFD600800;
constexpr uintptr_t CRTC_INDEX = 0xFD6013D4;
constexpr uintptr_t CRTC_DATA = 0xFD6013D5;
constexpr uintptr_t PHYSICAL_ADDRESS_MASK = 0x7FFFFFFF;

int failures = 0;

void Report(bool passed, const char *check, const std::string &detail)
{
    if (!passed)
        failures++;
    xodk::debug::output::Print("video_start: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail.c_str());
}

// The physical address the display scans out.
uintptr_t ScanoutAddress()
{
    return *reinterpret_cast<volatile uint32_t *>(PCRTC_START) & PHYSICAL_ADDRESS_MASK;
}

uintptr_t PhysicalOf(const void *memory)
{
    return reinterpret_cast<uintptr_t>(memory) & PHYSICAL_ADDRESS_MASK;
}

uint8_t ReadCrtc(uint8_t index)
{
    *reinterpret_cast<volatile uint8_t *>(CRTC_INDEX) = index;
    return *reinterpret_cast<volatile uint8_t *>(CRTC_DATA);
}

// The display's pitch in bytes (CR13, CR19 bits 5-7, CR25 bit 5, in 8-byte units).
uint32_t ScanoutPitch()
{
    uint32_t units = ReadCrtc(0x13);
    units |= static_cast<uint32_t>(ReadCrtc(0x19) & 0xE0) << 3;
    units |= static_cast<uint32_t>(ReadCrtc(0x25) & 0x20) << 6;
    return units * 8;
}

uint32_t PatternAt(int x, int y)
{
    return 0xFF000000 | (static_cast<uint32_t>(x) * 0x010203) ^ (static_cast<uint32_t>(y) << 8);
}

// Draws the test pattern into the video mode's framebuffer.
void DrawPattern()
{
    video::VideoMode mode = video::GetMode();
    auto *pixels = reinterpret_cast<uint32_t *>(video::GetFramebuffer());
    for (int y = 0; y < mode.height; y++) {
        for (int x = 0; x < mode.width; x++)
            pixels[y * mode.width + x] = PatternAt(x, y);
    }
    video::FlushFramebuffer();
}

// The number of pixels of the mode's framebuffer that differ from the pattern (or from black).
int CountDifferences(bool black)
{
    video::VideoMode mode = video::GetMode();
    const auto *pixels = reinterpret_cast<const volatile uint32_t *>(video::GetFramebuffer());
    int differences = 0;
    for (int y = 0; y < mode.height; y++) {
        for (int x = 0; x < mode.width; x++) {
            uint32_t expected = black ? 0 : PatternAt(x, y);
            if (pixels[y * mode.width + x] != expected)
                differences++;
        }
    }
    return differences;
}

std::string Text(const char *format, ...) __attribute__((format(printf, 1, 2)));
std::string Text(const char *format, ...)
{
    char text[256];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    return text;
}

void TestSetMode()
{
    if (!video::SetMode(640, 480, 32, video::DEFAULT_REFRESH_HZ)) {
        Report(false, "set mode", "640 x 480 x 32 was refused");
        return;
    }
    DrawPattern();
    uint8_t *before = video::GetFramebuffer();
    bool set = video::SetMode(640, 480, 32, video::DEFAULT_REFRESH_HZ, video::StartPicture::KEEP);
    uint8_t *after = video::GetFramebuffer();
    int differences = CountDifferences(false);
    Report(set && after != before && differences == 0 && ScanoutAddress() == PhysicalOf(after), "keep picture",
           Text("a new framebuffer %s, %d pixels differ from the picture before, scanned out: %s", after != before ? "yes" : "no", differences,
                ScanoutAddress() == PhysicalOf(after) ? "yes" : "no"));
    set = video::SetMode(640, 480, 32, video::DEFAULT_REFRESH_HZ);
    differences = CountDifferences(true);
    Report(set && differences == 0, "black picture", Text("%d pixels not black", differences));
}

// The GPU started with KeepPictureUntilNextFrame leaves the mode's framebuffer on screen until its first frame.
void TestGpuKeepsPicture(int width)
{
    if (!video::SetMode(width, 480, 32, video::DEFAULT_REFRESH_HZ)) {
        Report(false, "GPU keeps picture", Text("%d x 480 was refused", width));
        return;
    }
    DrawPattern();
    uintptr_t modeFramebuffer = PhysicalOf(video::GetFramebuffer());
    uint32_t modePitch = ScanoutPitch();
    gpu::KeepPictureUntilNextFrame();
    gpu::InitializeResult started = gpu::Initialize();
    if (started != gpu::InitializeResult::SUCCESS) {
        Report(false, "GPU keeps picture", gpu::DescribeInitializeResult(started));
        return;
    }
    for (int blank = 0; blank < 3; blank++)
        static_cast<void>(gpu::WaitForVerticalBlank());
    bool kept = ScanoutAddress() == modeFramebuffer && gpu::GetFrontBuffer() == nullptr && ScanoutPitch() == modePitch;
    gpu::Fill(0, 0, width, 480, 0xFF204060);
    while (!gpu::FinishFrame())
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    for (int blank = 0; blank < 3; blank++)
        static_cast<void>(gpu::WaitForVerticalBlank());
    bool framesShown = gpu::GetFrontBuffer() != nullptr && ScanoutPitch() == gpu::GetFramebufferPitch();
    Report(kept && framesShown, "GPU keeps picture",
           Text("%d wide: kept before the first frame: %s; the GPU's frame after it: %s (pitch %lu, the mode's %lu)", width, kept ? "yes" : "no",
                framesShown ? "yes" : "no", static_cast<unsigned long>(ScanoutPitch()), static_cast<unsigned long>(modePitch)));
    gpu::Shutdown();
}

struct PlayWatch {
    std::chrono::steady_clock::time_point started;
    uintptr_t splash = 0;
    int calls = 0;
    bool keptAtFirstCall = false;
    bool videoShownLater = false;
};

bool WatchPlay(void *context)
{
    auto &watch = *static_cast<PlayWatch *>(context);
    bool splashShown = ScanoutAddress() == watch.splash;
    if (watch.calls == 0)
        watch.keptAtFirstCall = splashShown;
    else if (!splashShown && gpu::GetFrontBuffer() != nullptr)
        watch.videoShownLater = true;
    watch.calls++;
    return std::chrono::steady_clock::now() - watch.started > std::chrono::milliseconds(1200);
}

void TestPlayKeepsPicture(bool keepPicture)
{
    if (!video::SetMode(640, 480, 32, video::DEFAULT_REFRESH_HZ)) {
        Report(false, "play", "640 x 480 x 32 was refused");
        return;
    }
    DrawPattern();
    media::Video *clip = nullptr;
    if (media::Open(CLIP, &clip) != media::OpenResult::SUCCESS) {
        Report(false, "play", Text("%s did not open", CLIP));
        return;
    }
    PlayWatch watch;
    watch.started = std::chrono::steady_clock::now();
    watch.splash = PhysicalOf(video::GetFramebuffer());
    media::PlayOptions options;
    options.leadInMilliseconds = 300;
    options.shouldStop = WatchPlay;
    options.context = &watch;
    options.logStatistics = false;
    options.keepPicture = keepPicture;
    media::PlayResult result = media::Play(*clip, options);
    media::Close(clip);
    bool passed = watch.calls > 1 && watch.videoShownLater && watch.keptAtFirstCall == keepPicture;
    Report(passed, keepPicture ? "play keeps picture" : "play starts black",
           Text("%s, %d calls, splash on screen in the lead-in: %s, the video later: %s", media::DescribePlayResult(result), watch.calls,
                watch.keptAtFirstCall ? "yes" : "no", watch.videoShownLater ? "yes" : "no"));
}

// A thread prints on the debug screen without a pause while the main thread changes the mode 30 times (32- and 16-bit,
// 640 x 480 and 720 x 480) and gives the framebuffer back between: each free waits for a print in progress, so the
// title survives (a free under a print was a bug check), and the prints went on throughout.
void TestDebugScreenDuringModeChanges()
{
    std::atomic<bool> stop{false};
    std::atomic<uint32_t> prints{0};
    std::thread printer([&stop, &prints] {
        while (!stop.load()) {
            xodk::debug::screen::Print("video_start: debug text drawn while modes change %u\n", prints.load());
            prints++;
        }
    });
    const int sizes[2][2] = {{640, 480}, {720, 480}};
    int changes = 0;
    for (int round = 0; round < 30; round++) {
        const int *size = sizes[round % 2];
        if (video::SetMode(size[0], size[1], round % 3 == 0 ? 16 : 32, video::DEFAULT_REFRESH_HZ))
            changes++;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        static_cast<void>(video::ReleaseFramebuffer());
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    stop = true;
    printer.join();
    Report(changes == 30 && prints.load() > 30, "the debug screen drawn from a thread while the mode changes 30 times",
           std::to_string(changes) + " changes, " + std::to_string(prints.load()) + " prints");
}

}  // namespace

int main()
{
    TestSetMode();
    TestGpuKeepsPicture(640);
    TestGpuKeepsPicture(720);
    TestPlayKeepsPicture(true);
    TestPlayKeepsPicture(false);
    TestDebugScreenDuringModeChanges();
    xodk::debug::output::Print("video_start: done, %d failed\n", failures);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
