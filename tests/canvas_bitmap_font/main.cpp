// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests canvas::LoadBitmapFont (<xodk/graphics/canvas.hpp>) in xemu or on a console: a font of two solid glyphs is
// measured, drawn and read back from the screen's buffer, at its own size and at twice it, through the C++ and the C
// interface. Each check prints
//     canvas_bitmap_font: PASS|FAIL <check> (<detail>)
// then "canvas_bitmap_font: done, P passed, F failed".

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <thread>
#include <vector>
#include <xodk.h>
#include <xodk.hpp>

namespace canvas = xodk::graphics::canvas;
namespace gpu = xodk::graphics::gpu;

namespace {

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    std::printf("canvas_bitmap_font: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

void CheckNumber(float value, float expected, const char *check)
{
    char detail[64];
    std::snprintf(detail, sizeof(detail), "%.2f, expected %.2f", static_cast<double>(value), static_cast<double>(expected));
    Report(std::fabs(value - expected) < 0.01f, check, detail);
}

// The picture: 'A' a solid block 4 texels wide at 0, 0 and 'B' one 6 wide at 8, 0, both 8 tall, white and opaque.
constexpr int PICTURE_WIDTH = 64;
constexpr int PICTURE_HEIGHT = 16;
constexpr int GLYPH_HEIGHT = 8;
constexpr canvas::BitmapGlyph GLYPHS[] = {{0, 0, 4}, {8, 0, 6}, {0, 0, 0}};

std::vector<uint32_t> MakePicture()
{
    std::vector<uint32_t> pixels(PICTURE_WIDTH * PICTURE_HEIGHT, 0x00FFFFFF);
    for (int row = 0; row < GLYPH_HEIGHT; row++) {
        for (int column = 0; column < 4; column++)
            pixels[row * PICTURE_WIDTH + column] = 0xFFFFFFFF;
        for (int column = 8; column < 14; column++)
            pixels[row * PICTURE_WIDTH + column] = 0xFFFFFFFF;
    }
    return pixels;
}

// Draws text in red on black, shows it and reads the pixel at x, y of the screen.
uint32_t DrawAndRead(const char *text, canvas::Font font, int x, int y)
{
    canvas::Rect all{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
    canvas::FillRects(&all, 1, canvas::Colour{0, 0, 0, 1}, canvas::Blend::NONE);
    canvas::DrawText(100, 100, canvas::Colour{1, 0, 0, 1}, text, font);
    canvas::Present();
    gpu::WaitForIdle();
    const uint32_t *front = gpu::GetFrontBuffer();
    if (front == nullptr)
        return 0xDEADBEEF;
    return front[static_cast<uint32_t>(y) * (gpu::GetFramebufferPitch() / 4) + static_cast<uint32_t>(x)] & 0x00FFFFFF;
}

void CheckPixel(uint32_t pixel, uint32_t expected, const char *check)
{
    char detail[64];
    std::snprintf(detail, sizeof(detail), "0x%06X, expected 0x%06X", static_cast<unsigned>(pixel), static_cast<unsigned>(expected));
    Report(pixel == expected, check, detail);
}

}  // namespace

int main()
{
    std::printf("canvas_bitmap_font: start\n");
    if (!canvas::Open()) {
        std::printf("canvas_bitmap_font: FAIL the canvas opens ()\ncanvas_bitmap_font: done, 0 passed, 1 failed\n");
        return 1;
    }
    std::vector<uint32_t> pixels = MakePicture();
    canvas::BitmapFont description{
        .pixels = pixels.data(),
        .width = PICTURE_WIDTH,
        .height = PICTURE_HEIGHT,
        .glyphs = GLYPHS,
        .glyphCount = 3,
        .firstCharacter = 'A',
        .glyphHeight = GLYPH_HEIGHT,
        .gap = 2,
        .spaceWidth = 3,
    };

    std::optional<canvas::Font> font = canvas::LoadBitmapFont(description, 8);
    Report(font.has_value(), "a bitmap font loads", "");
    if (font) {
        CheckNumber(canvas::GetFontHeight(*font), 8, "its height is the height asked for");
        CheckNumber(canvas::MeasureText("AB", *font), 14, "two glyphs measure their widths and gaps");
        CheckNumber(canvas::MeasureText("A B", *font), 17, "a space measures the space width");
        CheckNumber(canvas::MeasureText("C", *font), 3, "a glyph of width 0 measures a space");
        CheckNumber(canvas::MeasureText("z", *font), 3, "a character outside the table measures a space");
        CheckPixel(DrawAndRead("AB", *font, 102, 104), 0xFF0000, "the first glyph is drawn in the text's colour");
        CheckPixel(DrawAndRead("AB", *font, 104, 104), 0x000000, "the gap after it stays empty");
        CheckPixel(DrawAndRead("AB", *font, 109, 104), 0xFF0000, "the second glyph follows the gap");
        CheckPixel(DrawAndRead("AB", *font, 114, 104), 0x000000, "nothing is drawn past the second glyph");
        CheckPixel(DrawAndRead("CA", *font, 101, 104), 0x000000, "a glyph of width 0 draws nothing");
        CheckPixel(DrawAndRead("CA", *font, 105, 104), 0xFF0000, "the glyph after it stands a space further");
        canvas::UnloadFont(*font);
    }

    std::optional<canvas::Font> large = canvas::LoadBitmapFont(description, 16);
    Report(large.has_value(), "the same picture loads at twice the height", "");
    if (large) {
        CheckNumber(canvas::GetFontHeight(*large), 16, "its height is doubled");
        CheckNumber(canvas::MeasureText("AB", *large), 28, "its widths are doubled");
        CheckPixel(DrawAndRead("AB", *large, 104, 110), 0xFF0000, "the first glyph is drawn twice as large");
        CheckPixel(DrawAndRead("AB", *large, 118, 110), 0xFF0000, "the second glyph starts twice as far");
        canvas::UnloadFont(*large);
    }

    canvas::BitmapFont withoutPicture = description;
    withoutPicture.pixels = nullptr;
    Report(!canvas::LoadBitmapFont(withoutPicture, 8).has_value(), "a font without a picture does not load", "");
    Report(!canvas::LoadBitmapFont(description, 0).has_value(), "a height of 0 does not load", "");
    canvas::BitmapGlyph outside[] = {{60, 0, 8}};
    canvas::BitmapFont pastEdge = description;
    pastEdge.glyphs = outside;
    pastEdge.glyphCount = 1;
    std::optional<canvas::Font> clipped = canvas::LoadBitmapFont(pastEdge, 8);
    Report(clipped.has_value(), "a font with a glyph past the picture's edge loads", "");
    if (clipped) {
        CheckNumber(canvas::MeasureText("A", *clipped), 3, "that glyph counts as missing");
        canvas::UnloadFont(*clipped);
    }

    xodk_canvas_bitmap_glyph plainGlyphs[] = {{0, 0, 4}, {8, 0, 6}};
    xodk_canvas_bitmap_font plain{pixels.data(), PICTURE_WIDTH, PICTURE_HEIGHT, plainGlyphs, 2, 'A', GLYPH_HEIGHT, 2, 3, nullptr};
    xodk_canvas_font plainFont{};
    bool loaded = xodk_canvas_load_bitmap_font(&plain, 8, &plainFont);
    Report(loaded, "the C interface loads the font", "");
    if (loaded) {
        CheckNumber(xodk_canvas_measure_text("AB", plainFont), 14, "and measures it the same");
        xodk_canvas_unload_font(plainFont);
    }

    // The same picture compressed (DXT5 keeps the glyphs' alpha), through both interfaces.
    xodk::graphics::image::Image picture{PICTURE_WIDTH, PICTURE_HEIGHT, pixels};
    xodk::graphics::image::CompressedImage blocks;
    bool compressed = xodk::graphics::image::Compress(picture, xodk::graphics::image::CompressedFormat::DXT5, xodk::graphics::image::Mipmaps::NONE,
                                                      xodk::graphics::image::CompressionQuality::FAST, &blocks);
    Report(compressed, "the picture compresses", "");
    if (compressed) {
        canvas::BitmapFont fromBlocks = description;
        fromBlocks.pixels = nullptr;
        fromBlocks.compressedPicture = &blocks;
        std::optional<canvas::Font> compressedFont = canvas::LoadBitmapFont(fromBlocks, 8);
        Report(compressedFont.has_value(), "a bitmap font loads from a compressed picture", "");
        if (compressedFont) {
            CheckNumber(canvas::MeasureText("AB", *compressedFont), 14, "it measures as the font of pixels does");
            CheckPixel(DrawAndRead("AB", *compressedFont, 102, 104), 0xFF0000, "its first glyph is drawn in the text's colour");
            CheckPixel(DrawAndRead("AB", *compressedFont, 104, 104), 0x000000, "the gap after it stays empty");
            CheckPixel(DrawAndRead("AB", *compressedFont, 109, 104), 0xFF0000, "its second glyph follows the gap");
            canvas::UnloadFont(*compressedFont);
        }
        xodk_compressed_image view{blocks.width, blocks.height, XODK_IMAGE_DXT5, false, 1, blocks.levelCount, blocks.blocks.data(), blocks.blocks.size()};
        xodk_canvas_bitmap_font plainCompressed{nullptr, 0, 0, plainGlyphs, 2, 'A', GLYPH_HEIGHT, 2, 3, &view};
        xodk_canvas_font plainCompressedFont{};
        bool loadedCompressed = xodk_canvas_load_bitmap_font(&plainCompressed, 8, &plainCompressedFont);
        Report(loadedCompressed, "the C interface loads it from a compressed picture", "");
        if (loadedCompressed) {
            CheckNumber(xodk_canvas_measure_text("AB", plainCompressedFont), 14, "and measures it the same");
            xodk_canvas_unload_font(plainCompressedFont);
        }
    }

    std::printf("canvas_bitmap_font: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
