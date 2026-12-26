// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests shapes XODK UI draws (<xodk/ui/ui.hpp>) in xemu or on a console, by reading the screen's buffer after a frame:
// ui::DrawSpinner's ring, its bright arc and its turning, its cost in draws and vertices, and that frames with it
// allocate nothing; ui::DrawRoundedTexture's cut corners and the picture's place inside them; ui::DrawSweepBar's band
// and its sweep; ui::DrawStar's points and the hollows between them. Each check prints
//     ui_drawing: PASS|FAIL <check> (<detail>)
// then "ui_drawing: done, P passed, F failed".

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <numbers>
#include <thread>
#include <xodk.h>
#include <xodk.hpp>

namespace canvas = xodk::graphics::canvas;
namespace gpu = xodk::graphics::gpu;
namespace ui = xodk::ui;

// Every allocation through operator new is counted, for the checks that steady frames make none.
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

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    std::printf("ui_drawing: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

void FillScreen(canvas::Colour colour)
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

// The screen's pixel at a logical position, as 0xRRGGBB.
uint32_t ReadPixel(float x, float y)
{
    const uint32_t *front = gpu::GetFrontBuffer();
    if (front == nullptr)
        return 0xDEADBEEF;
    auto column = static_cast<uint32_t>(x * static_cast<float>(canvas::GetOutputWidth()) / canvas::GetLogicalWidth());
    auto row = static_cast<uint32_t>(y * static_cast<float>(canvas::GetOutputHeight()) / canvas::GetLogicalHeight());
    return front[row * (gpu::GetFramebufferPitch() / 4) + column] & 0x00FFFFFF;
}

// The canvas takes a new block for its vertices each time one is full, and the first few times it allocates for its
// lists of blocks. Frames of many rectangles fill several blocks here, before the checks that steady frames allocate
// nothing, so that none of them counts those first times.
void FillVertexBlocks()
{
    constexpr int RECTS = 2048;
    static canvas::Rect rects[RECTS];
    for (int index = 0; index < RECTS; index++)
        rects[index] = canvas::Rect{static_cast<float>(index % 64) * 8, static_cast<float>(index / 64) * 8, 4, 4};
    for (int frame = 0; frame < 8; frame++) {
        canvas::FillRects(rects, RECTS, BLACK, canvas::Blend::NONE);
        Show();
    }
}

// --- The spinner

constexpr float SPINNER_X = 200;
constexpr float SPINNER_Y = 200;
constexpr float SPINNER_RADIUS = 40;
// The points around the ring that are read: where the spinner's own points are.
constexpr int RING_SAMPLES = 24;
// The vertices the canvas counts for the spinner: two triangles between each point and the next.
constexpr int SPINNER_VERTICES = RING_SAMPLES * 6;

// What a frame with the spinner in white on black shows around its ring.
struct RingReading {
    int darkest = 255;
    int brightest = 0;
    int brightestSample = 0;
};

RingReading DrawAndReadSpinner()
{
    FillScreen(BLACK);
    ui::DrawSpinner(SPINNER_X, SPINNER_Y, SPINNER_RADIUS, WHITE);
    Show();
    RingReading reading;
    for (int sample = 0; sample < RING_SAMPLES; sample++) {
        float angle = static_cast<float>(sample) * 2 * std::numbers::pi_v<float> / RING_SAMPLES;
        int value = static_cast<int>(ReadPixel(SPINNER_X + SPINNER_RADIUS * std::cos(angle), SPINNER_Y + SPINNER_RADIUS * std::sin(angle)) & 0xFF);
        reading.darkest = value < reading.darkest ? value : reading.darkest;
        if (value > reading.brightest) {
            reading.brightest = value;
            reading.brightestSample = sample;
        }
    }
    return reading;
}

void TestSpinner()
{
    char detail[96];
    // The frame's time is BeginFrame's: one frame at the start of a turn's second, one 0.4 s later.
    ui::BeginFrame();
    RingReading first = DrawAndReadSpinner();
    std::snprintf(detail, sizeof(detail), "brightest %d at point %d, darkest %d", first.brightest, first.brightestSample, first.darkest);
    Report(first.brightest >= 230, "the spinner's arc is in its colour at its head", detail);
    Report(first.darkest >= 25 && first.darkest <= 60, "its ring shows faintly all the way round", detail);
    uint32_t centre = ReadPixel(SPINNER_X, SPINNER_Y);
    uint32_t outside = ReadPixel(SPINNER_X + SPINNER_RADIUS + 12, SPINNER_Y);
    std::snprintf(detail, sizeof(detail), "centre 0x%06X, outside 0x%06X", static_cast<unsigned>(centre), static_cast<unsigned>(outside));
    Report(centre == 0 && outside == 0, "nothing is drawn inside or outside the ring", detail);
    canvas::FrameStatistics statistics = canvas::GetFrameStatistics();
    std::snprintf(detail, sizeof(detail), "%d draws, %d vertices", statistics.draws, statistics.vertices);
    Report(statistics.draws == 2 && statistics.vertices == 4 + SPINNER_VERTICES, "the spinner is one draw of 48 triangles", detail);

    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    ui::BeginFrame();
    RingReading second = DrawAndReadSpinner();
    int moved = (second.brightestSample - first.brightestSample + RING_SAMPLES) % RING_SAMPLES;
    std::snprintf(detail, sizeof(detail), "the head went from point %d to %d in 0.4 s", first.brightestSample, second.brightestSample);
    Report(moved >= 6 && moved <= 14, "the arc turns once a second with the frame's time", detail);

    xodk_ui_colour plain{1, 1, 1, 1};
    FillScreen(BLACK);
    xodk_ui_draw_spinner(SPINNER_X, SPINNER_Y, SPINNER_RADIUS, plain);
    Show();
    Report(canvas::GetFrameStatistics().vertices == 4 + SPINNER_VERTICES, "the C interface draws the same spinner", "");

    for (int frame = 0; frame < 4; frame++) {
        ui::BeginFrame();
        DrawAndReadSpinner();
    }
    int before = allocations;
    for (int frame = 0; frame < 30; frame++) {
        ui::BeginFrame();
        FillScreen(BLACK);
        ui::DrawSpinner(SPINNER_X, SPINNER_Y, SPINNER_RADIUS, WHITE);
        canvas::Present();
    }
    std::snprintf(detail, sizeof(detail), "%d allocations in 30 frames", allocations - before);
    Report(allocations == before, "frames with a spinner allocate nothing", detail);
}

// --- The rounded texture

constexpr uint32_t RED = 0xFF0000;
constexpr uint32_t GREEN = 0x00FF00;
constexpr uint32_t BLUE = 0x0000FF;
constexpr uint32_t YELLOW = 0xFFFF00;
constexpr int PICTURE_SIZE = 64;
constexpr ui::Rect PICTURE_BOX{300, 100, 200, 120};
constexpr float PICTURE_RADIUS = 40;

// A picture of four quarters: red and green above, blue and yellow below.
canvas::Texture *MakeQuarters()
{
    static uint32_t pixels[PICTURE_SIZE * PICTURE_SIZE];
    for (int row = 0; row < PICTURE_SIZE; row++) {
        for (int column = 0; column < PICTURE_SIZE; column++) {
            bool right = column >= PICTURE_SIZE / 2;
            bool lower = row >= PICTURE_SIZE / 2;
            uint32_t colour = lower ? (right ? YELLOW : BLUE) : (right ? GREEN : RED);
            pixels[row * PICTURE_SIZE + column] = 0xFF000000 | colour;
        }
    }
    return canvas::CreateTexture(PICTURE_SIZE, PICTURE_SIZE, pixels, canvas::Filter::LINEAR);
}

void CheckPixel(float x, float y, uint32_t expected, const char *check)
{
    uint32_t pixel = ReadPixel(x, y);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "0x%06X at %.0f, %.0f, expected 0x%06X", static_cast<unsigned>(pixel), static_cast<double>(x),
                  static_cast<double>(y), static_cast<unsigned>(expected));
    Report(pixel == expected, check, detail);
}

void TestRoundedTexture()
{
    canvas::Texture *picture = MakeQuarters();
    Report(picture != nullptr, "the picture's texture is made", "");
    if (picture == nullptr)
        return;
    const ui::Rect &box = PICTURE_BOX;
    FillScreen(BLACK);
    ui::DrawRoundedTexture(picture, box, PICTURE_RADIUS, WHITE, canvas::Blend::NONE);
    Show();
    // The top left corner's arc is centred a radius in from the corner; along its diagonal the arc is a radius away.
    float diagonal = PICTURE_RADIUS * std::numbers::sqrt2_v<float> / 2;
    float arcX = box.x + PICTURE_RADIUS;
    float arcY = box.y + PICTURE_RADIUS;
    CheckPixel(box.x + 1, box.y + 1, 0x000000, "the corner's tip is cut");
    CheckPixel(arcX - diagonal * 1.08f, arcY - diagonal * 1.08f, 0x000000, "just outside the arc is cut");
    CheckPixel(arcX - diagonal * 0.92f, arcY - diagonal * 0.92f, RED, "just inside the arc is the picture");
    CheckPixel(box.x + box.w - 2, box.y + box.h - 2, 0x000000, "the opposite corner's tip is cut");
    CheckPixel(box.x + box.w - PICTURE_RADIUS + diagonal * 0.92f, box.y + box.h - PICTURE_RADIUS + diagonal * 0.92f, YELLOW,
               "just inside the opposite arc is the picture");
    // The picture's quarters meet at the middle of the box, so it is stretched over the box and nowhere else.
    CheckPixel(box.x + box.w / 2 - 4, box.y + box.h / 2 - 4, RED, "the top left quarter reaches the middle");
    CheckPixel(box.x + box.w / 2 + 4, box.y + box.h / 2 - 4, GREEN, "the top right quarter starts at the middle");
    CheckPixel(box.x + box.w / 2 - 4, box.y + box.h / 2 + 4, BLUE, "the bottom left quarter starts at the middle");
    CheckPixel(box.x + box.w / 2 + 4, box.y + box.h / 2 + 4, YELLOW, "the bottom right quarter starts at the middle");
    CheckPixel(box.x + 2, box.y + box.h / 2 - 4, RED, "the left edge is the picture's");
    CheckPixel(box.x + box.w / 2 + 4, box.y + 2, GREEN, "the top edge is the picture's");
    CheckPixel(box.x - 2, box.y + box.h / 2, 0x000000, "nothing is drawn left of the box");
    char detail[64];
    canvas::FrameStatistics statistics = canvas::GetFrameStatistics();
    std::snprintf(detail, sizeof(detail), "%d draws", statistics.draws);
    Report(statistics.draws == 2, "the rounded picture is one draw", detail);

    // Tinted through the C interface: the picture's colours times the colour given.
    FillScreen(BLACK);
    xodk_ui_draw_rounded_texture(reinterpret_cast<const xodk_canvas_texture *>(picture), xodk_ui_rect{box.x, box.y, box.w, box.h}, PICTURE_RADIUS,
                                 xodk_ui_colour{1, 0, 0, 1}, XODK_CANVAS_BLEND_NONE);
    Show();
    CheckPixel(box.x + box.w / 2 + 4, box.y + box.h / 2 + 4, RED, "the C interface draws it, tinted");
    CheckPixel(box.x + 1, box.y + 1, 0x000000, "with its corners cut");

    for (int frame = 0; frame < 4; frame++) {
        FillScreen(BLACK);
        ui::DrawRoundedTexture(picture, box, PICTURE_RADIUS);
        canvas::Present();
    }
    int before = allocations;
    for (int frame = 0; frame < 30; frame++) {
        FillScreen(BLACK);
        ui::DrawRoundedTexture(picture, box, PICTURE_RADIUS);
        canvas::Present();
    }
    std::snprintf(detail, sizeof(detail), "%d allocations in 30 frames", allocations - before);
    Report(allocations == before, "frames with a rounded picture allocate nothing", detail);
    gpu::WaitForIdle();
    canvas::DestroyTexture(picture);
}

// --- The sweeping bar

constexpr ui::Rect SWEEP_BAR{100, 300, 400, 12};

// Where the band of a sweeping bar drawn now is: the units along the bar's middle row that are brighter than the
// empty bar, and the first of them. The bar is drawn in a theme whose accent is white, on black.
struct BandReading {
    int width = 0;
    int first = -1;
};

BandReading DrawAndReadSweepBar()
{
    ui::BeginFrame();
    FillScreen(BLACK);
    ui::DrawSweepBar(SWEEP_BAR);
    Show();
    BandReading reading;
    for (int unit = 0; unit < static_cast<int>(SWEEP_BAR.w); unit++) {
        uint32_t pixel = ReadPixel(SWEEP_BAR.x + static_cast<float>(unit) + 0.5f, SWEEP_BAR.y + SWEEP_BAR.h / 2);
        if ((pixel & 0xFF) < 0x80)
            continue;
        reading.width++;
        if (reading.first < 0)
            reading.first = unit;
    }
    return reading;
}

void TestSweepBar()
{
    // The band in near white and the empty bar dark, whatever the plain theme's colours are.
    ui::Theme theme = ui::GetTheme();
    ui::Theme plain = theme;
    plain.accentLight = WHITE;
    plain.accentDark = canvas::Colour{0.8f, 0.8f, 0.8f, 1};
    plain.plateTop = canvas::Colour{0.1f, 0.1f, 0.1f, 1};
    plain.plateBottom = canvas::Colour{0.1f, 0.1f, 0.1f, 1};
    ui::SetTheme(plain);
    char detail[96];
    // The band is a quarter of the bar wide while it is whole; it enters and leaves at the ends, so a frame in the
    // middle of the sweep is waited for.
    BandReading first;
    for (int attempt = 0; attempt < 120; attempt++) {
        first = DrawAndReadSweepBar();
        if (first.width >= 95 && first.first >= 20 && first.first <= 150)
            break;
    }
    std::snprintf(detail, sizeof(detail), "%d units from %d", first.width, first.first);
    Report(first.width >= 95 && first.width <= 105, "the band is a quarter of the bar wide", detail);
    uint32_t empty = ReadPixel(SWEEP_BAR.x + SWEEP_BAR.w - 20, SWEEP_BAR.y + SWEEP_BAR.h / 2);
    uint32_t outside = ReadPixel(SWEEP_BAR.x + SWEEP_BAR.w / 2, SWEEP_BAR.y + SWEEP_BAR.h + 6);
    std::snprintf(detail, sizeof(detail), "empty bar 0x%06X, under it 0x%06X", static_cast<unsigned>(empty), static_cast<unsigned>(outside));
    Report(empty != 0 && (empty & 0xFF) < 0x80 && outside == 0, "the rest of the bar is the empty bar, and nothing is drawn outside it", detail);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    BandReading second = DrawAndReadSweepBar();
    std::snprintf(detail, sizeof(detail), "from %d to %d in 0.15 s", first.first, second.first);
    Report(second.first > first.first + 20, "the band sweeps along the bar with the frame's time", detail);

    for (int frame = 0; frame < 4; frame++)
        static_cast<void>(DrawAndReadSweepBar());
    int before = allocations;
    for (int frame = 0; frame < 30; frame++) {
        ui::BeginFrame();
        FillScreen(BLACK);
        xodk_ui_draw_sweep_bar(xodk_ui_rect{SWEEP_BAR.x, SWEEP_BAR.y, SWEEP_BAR.w, SWEEP_BAR.h});
        canvas::Present();
    }
    std::snprintf(detail, sizeof(detail), "%d allocations in 30 frames", allocations - before);
    Report(allocations == before, "frames with a sweeping bar, through the C interface, allocate nothing", detail);
    ui::SetTheme(theme);
}

// --- The star

void TestStar()
{
    constexpr float X = 600;
    constexpr float Y = 300;
    constexpr float OUTER = 60;
    constexpr float INNER = 24;
    constexpr uint32_t YELLOW_STAR = 0xFFFF00;
    ui::BeginFrame();
    FillScreen(BLACK);
    ui::DrawStar(X, Y, OUTER, INNER, canvas::Colour{1, 1, 0, 1}, canvas::Blend::NONE);
    Show();
    CheckPixel(X, Y, YELLOW_STAR, "the star's centre is filled");
    // Each point 72 degrees from the last, the first straight up: filled most of the way out, and hollow halfway
    // between two points past the inner radius.
    bool points = true;
    bool hollows = true;
    for (int point = 0; point < 5; point++) {
        float angle = (static_cast<float>(point) / 5 - 0.25f) * 2 * std::numbers::pi_v<float>;
        float between = angle + std::numbers::pi_v<float> / 5;
        points = points && ReadPixel(X + OUTER * 0.85f * std::cos(angle), Y + OUTER * 0.85f * std::sin(angle)) == YELLOW_STAR;
        hollows = hollows && ReadPixel(X + INNER * 0.8f * std::cos(between), Y + INNER * 0.8f * std::sin(between)) == YELLOW_STAR;
        hollows = hollows && ReadPixel(X + INNER * 1.3f * std::cos(between), Y + INNER * 1.3f * std::sin(between)) == 0;
    }
    Report(points, "its five points reach out, the first straight up", "0.85 of the outer radius along each");
    Report(hollows, "between the points it ends at the inner radius", "inside 0.8 of it, outside 1.3");
    CheckPixel(X, Y - OUTER - 4, 0x000000, "nothing is drawn past a point");
    char detail[64];
    canvas::FrameStatistics statistics = canvas::GetFrameStatistics();
    std::snprintf(detail, sizeof(detail), "%d draws, %d vertices", statistics.draws, statistics.vertices);
    Report(statistics.draws == 2 && statistics.vertices == 4 + 30, "the star is one draw of ten triangles", detail);

    FillScreen(BLACK);
    xodk_ui_draw_star(X, Y, OUTER, INNER, xodk_ui_colour{1, 1, 0, 1}, XODK_CANVAS_BLEND_NONE);
    Show();
    CheckPixel(X, Y - OUTER * 0.85f, YELLOW_STAR, "the C interface draws the same star");
    for (int frame = 0; frame < 4; frame++) {
        FillScreen(BLACK);
        ui::DrawStar(X, Y, OUTER, INNER, WHITE);
        canvas::Present();
    }
    int before = allocations;
    for (int frame = 0; frame < 30; frame++) {
        FillScreen(BLACK);
        ui::DrawStar(X, Y, OUTER, INNER, WHITE);
        canvas::Present();
    }
    std::snprintf(detail, sizeof(detail), "%d allocations in 30 frames", allocations - before);
    Report(allocations == before, "frames with a star allocate nothing", detail);
}

}  // namespace

int main()
{
    std::printf("ui_drawing: start\n");
    // No background of the theme's: the test fills the screen itself.
    ui::Theme theme = ui::PlainTheme();
    theme.background = ui::Background::NONE;
    if (!ui::Open(theme, false)) {
        std::printf("ui_drawing: FAIL the widgets open ()\nui_drawing: done, 0 passed, 1 failed\n");
        return 1;
    }
    FillVertexBlocks();
    TestSpinner();
    TestRoundedTexture();
    TestSweepBar();
    TestStar();

    // Left on screen for a screenshot.
    canvas::Texture *picture = MakeQuarters();
    for (int buffer = 0; buffer < 2; buffer++) {
        ui::BeginFrame();
        FillScreen(BLACK);
        ui::DrawRoundedTexture(picture, PICTURE_BOX, PICTURE_RADIUS);
        ui::DrawSweepBar(SWEEP_BAR);
        ui::DrawStar(600, 300, 60, 24, canvas::Colour{1, 0.8f, 0, 1});
        ui::DrawSpinner(SPINNER_X, SPINNER_Y, SPINNER_RADIUS, ui::GetTheme().accentLight);
        canvas::Present();
    }
    std::printf("ui_drawing: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
