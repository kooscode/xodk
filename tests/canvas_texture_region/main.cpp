// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests canvas::DrawTextureRegion and ui::DrawRoundedTexture with a source rectangle (<xodk/graphics/canvas.hpp>,
// <xodk/ui/ui.hpp>) in xemu or on a console: a picture of four coloured quarters, as a texture of pixels and as a
// compressed one, has one quarter drawn into a box, a source that reaches past the texture and one outside it, through
// the C++ and the C interface, and the screen's buffer is read back. Each check prints
//     canvas_texture_region: PASS|FAIL <check> (<detail>)
// then "canvas_texture_region: done, P passed, F failed".

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include <xodk.h>
#include <xodk.hpp>

namespace canvas = xodk::graphics::canvas;
namespace gpu = xodk::graphics::gpu;
namespace image = xodk::graphics::image;
namespace ui = xodk::ui;

namespace {

constexpr uint32_t RED = 0xFF0000;
constexpr uint32_t GREEN = 0x00FF00;
constexpr uint32_t BLUE = 0x0000FF;
constexpr uint32_t YELLOW = 0xFFFF00;
constexpr uint32_t BLACK = 0x000000;
constexpr canvas::Colour WHITE{1, 1, 1, 1};
constexpr uint32_t PICTURE_SIZE = 64;
constexpr float HALF = PICTURE_SIZE / 2;
constexpr canvas::Rect BOX{100, 100, 160, 120};

int passed = 0;
int failed = 0;

void Report(bool ok, const std::string &check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    std::printf("canvas_texture_region: %s %s (%s)\n", ok ? "PASS" : "FAIL", check.c_str(), detail);
}

// A picture of four quarters: red and green above, blue and yellow below.
image::Image MakeQuarters()
{
    image::Image picture{PICTURE_SIZE, PICTURE_SIZE, std::vector<uint32_t>(PICTURE_SIZE * PICTURE_SIZE)};
    for (uint32_t row = 0; row < PICTURE_SIZE; row++) {
        for (uint32_t column = 0; column < PICTURE_SIZE; column++) {
            bool right = column >= PICTURE_SIZE / 2;
            bool lower = row >= PICTURE_SIZE / 2;
            picture.pixels[row * PICTURE_SIZE + column] = 0xFF000000 | (lower ? (right ? YELLOW : BLUE) : (right ? GREEN : RED));
        }
    }
    return picture;
}

void BeginPicture()
{
    canvas::Rect all{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
    canvas::FillRects(&all, 1, canvas::Colour{0, 0, 0, 1}, canvas::Blend::NONE);
}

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

// Whether a pixel is expected's colour; a channel may be off by a 5- or 6-bit step (a compressed texture's colours).
bool IsColour(uint32_t pixel, uint32_t expected)
{
    for (int shift = 0; shift < 24; shift += 8) {
        int difference = static_cast<int>((pixel >> shift) & 0xFF) - static_cast<int>((expected >> shift) & 0xFF);
        if (difference < -8 || difference > 8)
            return false;
    }
    return true;
}

// Checks that the box shows one colour: at its middle and a tenth of its size in from each corner.
void CheckBox(uint32_t expected, const std::string &check)
{
    const canvas::Rect &box = BOX;
    const canvas::Point places[5] = {{box.x + box.w / 2, box.y + box.h / 2},
                                     {box.x + box.w * 0.1f, box.y + box.h * 0.1f},
                                     {box.x + box.w * 0.9f, box.y + box.h * 0.1f},
                                     {box.x + box.w * 0.1f, box.y + box.h * 0.9f},
                                     {box.x + box.w * 0.9f, box.y + box.h * 0.9f}};
    bool all = true;
    for (const canvas::Point &place : places)
        all = all && IsColour(ReadPixel(place.x, place.y), expected);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "middle 0x%06X, corners 0x%06X 0x%06X, expected 0x%06X", static_cast<unsigned>(ReadPixel(places[0].x, places[0].y)),
                  static_cast<unsigned>(ReadPixel(places[1].x, places[1].y)), static_cast<unsigned>(ReadPixel(places[4].x, places[4].y)),
                  static_cast<unsigned>(expected));
    Report(all, check, detail);
}

void CheckPixel(float x, float y, uint32_t expected, const std::string &check)
{
    uint32_t pixel = ReadPixel(x, y);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "0x%06X at %.0f, %.0f, expected 0x%06X", static_cast<unsigned>(pixel), static_cast<double>(x),
                  static_cast<double>(y), static_cast<unsigned>(expected));
    Report(IsColour(pixel, expected), check, detail);
}

// The checks for one texture; kind names it in each check.
void TestTexture(const canvas::Texture *texture, const std::string &kind)
{
    char detail[64];
    std::snprintf(detail, sizeof(detail), "%d x %d", canvas::GetTextureWidth(texture), canvas::GetTextureHeight(texture));
    Report(canvas::GetTextureWidth(texture) == static_cast<int>(PICTURE_SIZE) && canvas::GetTextureHeight(texture) == static_cast<int>(PICTURE_SIZE),
           kind + ": its size is read", detail);

    struct Quarter {
        canvas::Rect source;
        uint32_t colour;
        const char *name;
    };
    const Quarter quarters[4] = {{{0, 0, HALF, HALF}, RED, "top left"},
                                 {{HALF, 0, HALF, HALF}, GREEN, "top right"},
                                 {{0, HALF, HALF, HALF}, BLUE, "bottom left"},
                                 {{HALF, HALF, HALF, HALF}, YELLOW, "bottom right"}};
    for (const Quarter &quarter : quarters) {
        BeginPicture();
        canvas::DrawTextureRegion(texture, quarter.source, BOX, WHITE, canvas::Blend::NONE);
        Show();
        CheckBox(quarter.colour, kind + ": the " + quarter.name + " quarter fills the box");
    }
    CheckPixel(BOX.x - 3, BOX.y + BOX.h / 2, BLACK, kind + ": nothing is drawn outside the box");
    Report(canvas::GetFrameStatistics().draws == 2, kind + ": a region is one draw", "");

    // The whole picture as a region is what DrawTexture draws.
    BeginPicture();
    canvas::DrawTextureRegion(texture, canvas::Rect{0, 0, PICTURE_SIZE, PICTURE_SIZE}, BOX, WHITE, canvas::Blend::NONE);
    Show();
    CheckPixel(BOX.x + BOX.w * 0.25f, BOX.y + BOX.h * 0.25f, RED, kind + ": the whole picture as a region starts with its first quarter");
    CheckPixel(BOX.x + BOX.w * 0.75f, BOX.y + BOX.h * 0.75f, YELLOW, kind + ": and ends with its last");

    // A source reaching past the texture is cut to the part inside it; one outside it draws nothing.
    BeginPicture();
    canvas::DrawTextureRegion(texture, canvas::Rect{HALF + 8, HALF + 8, 200, 200}, BOX, WHITE, canvas::Blend::NONE);
    Show();
    CheckBox(YELLOW, kind + ": a source past the texture's end is cut to the texture");
    BeginPicture();
    canvas::DrawTextureRegion(texture, canvas::Rect{-100, -100, 100 + HALF - 8, 100 + HALF - 8}, BOX, WHITE, canvas::Blend::NONE);
    Show();
    CheckBox(RED, kind + ": a source before the texture's start is cut to the texture");
    BeginPicture();
    canvas::DrawTextureRegion(texture, canvas::Rect{PICTURE_SIZE + 4, 0, 16, 16}, BOX, WHITE, canvas::Blend::NONE);
    canvas::DrawTextureRegion(texture, canvas::Rect{8, 8, 0, 16}, BOX, WHITE, canvas::Blend::NONE);
    Show();
    CheckBox(BLACK, kind + ": a source outside the texture, or an empty one, draws nothing");

    // The C interface, tinted.
    BeginPicture();
    xodk_canvas_rect source{HALF, HALF, HALF, HALF};
    xodk_canvas_rect destination{BOX.x, BOX.y, BOX.w, BOX.h};
    xodk_canvas_draw_texture_region(reinterpret_cast<const xodk_canvas_texture *>(texture), &source, &destination, xodk_canvas_colour{1, 0, 0, 1},
                                    XODK_CANVAS_BLEND_NONE);
    Show();
    CheckBox(RED, kind + ": the C interface draws a region, tinted");
    Report(xodk_canvas_get_texture_width(reinterpret_cast<const xodk_canvas_texture *>(texture)) == static_cast<int>(PICTURE_SIZE)
               && xodk_canvas_get_texture_height(reinterpret_cast<const xodk_canvas_texture *>(texture)) == static_cast<int>(PICTURE_SIZE),
           kind + ": and reads the size", "");

    // A rounded picture of one quarter: the quarter fills the box, and the corners are cut.
    constexpr float RADIUS = 30;
    BeginPicture();
    ui::DrawRoundedTexture(texture, BOX, RADIUS, canvas::Rect{HALF, 0, HALF, HALF}, WHITE, canvas::Blend::NONE);
    Show();
    CheckPixel(BOX.x + BOX.w / 2, BOX.y + BOX.h / 2, GREEN, kind + ": a rounded picture of a quarter shows that quarter");
    CheckPixel(BOX.x + BOX.w * 0.1f, BOX.y + BOX.h / 2, GREEN, kind + ": up to its left edge");
    CheckPixel(BOX.x + BOX.w * 0.9f, BOX.y + BOX.h / 2, GREEN, kind + ": and its right edge");
    CheckPixel(BOX.x + 1, BOX.y + 1, BLACK, kind + ": with its corner cut");
    BeginPicture();
    xodk_ui_draw_rounded_texture_region(reinterpret_cast<const xodk_canvas_texture *>(texture), xodk_ui_rect{BOX.x, BOX.y, BOX.w, BOX.h}, RADIUS,
                                        xodk_ui_rect{0, HALF, HALF, HALF}, xodk_ui_colour{1, 1, 1, 1}, XODK_CANVAS_BLEND_NONE);
    Show();
    CheckPixel(BOX.x + BOX.w / 2, BOX.y + BOX.h / 2, BLUE, kind + ": the C interface draws a rounded quarter");
    CheckPixel(BOX.x + BOX.w - 2, BOX.y + BOX.h - 2, BLACK, kind + ": with its corner cut");
}

}  // namespace

int main()
{
    std::printf("canvas_texture_region: start\n");
    if (!canvas::Open()) {
        std::printf("canvas_texture_region: FAIL the canvas opens ()\ncanvas_texture_region: done, 0 passed, 1 failed\n");
        return 1;
    }
    canvas::SetLogicalSize(640, 480);
    image::Image picture = MakeQuarters();
    canvas::Texture *plain = canvas::CreateTexture(PICTURE_SIZE, PICTURE_SIZE, picture.pixels.data(), canvas::Filter::LINEAR);
    Report(plain != nullptr, "a texture of pixels is made", "");
    if (plain != nullptr)
        TestTexture(plain, "pixels");

    image::CompressedImage blocks;
    bool compressed = image::Compress(picture, image::CompressedFormat::DXT1, image::Mipmaps::NONE, image::CompressionQuality::FAST, &blocks);
    canvas::Texture *fromBlocks = compressed ? canvas::CreateCompressedTexture(blocks) : nullptr;
    Report(fromBlocks != nullptr, "a compressed texture is made", "");
    if (fromBlocks != nullptr)
        TestTexture(fromBlocks, "compressed");

    Report(canvas::GetTextureWidth(nullptr) == 0 && canvas::GetTextureHeight(nullptr) == 0, "no texture has no size", "");
    BeginPicture();
    canvas::DrawTextureRegion(nullptr, canvas::Rect{0, 0, 8, 8}, BOX, WHITE, canvas::Blend::NONE);
    Show();
    CheckBox(BLACK, "a region of no texture draws nothing");

    // Left on screen for a screenshot: the whole picture, and its top right quarter rounded beside it.
    for (int buffer = 0; buffer < 2 && plain != nullptr; buffer++) {
        BeginPicture();
        canvas::DrawTexture(plain, BOX, WHITE, canvas::Blend::NONE);
        ui::DrawRoundedTexture(plain, canvas::Rect{BOX.x + BOX.w + 40, BOX.y, BOX.w, BOX.h}, 30, canvas::Rect{HALF, 0, HALF, HALF});
        canvas::Present();
    }
    std::printf("canvas_texture_region: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
