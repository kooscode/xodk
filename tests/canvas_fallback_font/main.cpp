// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests canvas::SetFallbackFontFile and PrepareGlyphs (<xodk/graphics/canvas.hpp>) in xemu or on a console: characters
// a Latin font lacks are measured and drawn from a second font file, made as they are needed into an atlas of a few
// glyphs whose oldest make way. The second font comes from the PC at build time (the Makefile); without it the checks
// skip. Each check prints
//     canvas_fallback_font: PASS|FAIL|SKIP <check> (<detail>)
// then "canvas_fallback_font: done, P passed, F failed".

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <thread>
#include <xodk.hpp>

namespace canvas = xodk::graphics::canvas;
namespace gpu = xodk::graphics::gpu;

namespace {

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const std::string &detail)
{
    (ok ? passed : failed)++;
    std::printf("canvas_fallback_font: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail.c_str());
}

constexpr float TEXT_X = 100;
constexpr float TEXT_Y = 100;
constexpr float FONT_HEIGHT = 24;

// Draws text in white on black, shows it, and counts the lit pixels in the box of the character at place (each
// character taken as advance units wide).
int DrawAndCount(const char *text, canvas::Font font, int place, float advance)
{
    canvas::Rect all{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
    canvas::FillRects(&all, 1, canvas::Colour{0, 0, 0, 1}, canvas::Blend::NONE);
    canvas::DrawText(TEXT_X, TEXT_Y, canvas::Colour{1, 1, 1, 1}, text, font);
    canvas::Present();
    gpu::WaitForIdle();
    const uint32_t *front = gpu::GetFrontBuffer();
    if (front == nullptr)
        return -1;
    float scale = static_cast<float>(gpu::GetFramebufferHeight()) / canvas::GetLogicalHeight();
    auto left = static_cast<int>((TEXT_X + static_cast<float>(place) * advance) * scale);
    auto right = static_cast<int>((TEXT_X + static_cast<float>(place + 1) * advance) * scale);
    auto top = static_cast<int>(TEXT_Y * scale);
    auto bottom = static_cast<int>((TEXT_Y + canvas::GetFontHeight(font)) * scale);
    int lit = 0;
    for (int y = top; y < bottom; y++) {
        for (int x = left; x < right; x++)
            lit += (front[static_cast<uint32_t>(y) * (gpu::GetFramebufferPitch() / 4) + static_cast<uint32_t>(x)] & 0xFF) > 0x80 ? 1 : 0;
    }
    return lit;
}

}  // namespace

int main()
{
    if (!canvas::Open()) {
        std::printf("canvas_fallback_font: FAIL the canvas opens ()\ncanvas_fallback_font: done, 0 passed, 1 failed\n");
        return 1;
    }
    std::optional<canvas::Font> font = canvas::LoadFontFile("D:\\fonts\\latin.ttf", FONT_HEIGHT);
    Report(font.has_value(), "the Latin font loads", "");
    std::FILE *present = std::fopen("D:\\fonts\\fallback.ttf", "rb");
    if (!font || present == nullptr) {
        std::printf("canvas_fallback_font: SKIP the fallback checks (no D:\\fonts\\fallback.ttf: the PC had no such font at build time)\n");
        std::printf("canvas_fallback_font: done, %d passed, %d failed\n", passed, failed);
        for (;;)
            std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    std::fclose(present);

    // U+65E5 U+672C U+8A9E, U+6F22 U+5B57, and a private-use character no font has.
    const char *japanese = "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E";
    const char *prepared = "\xE6\xBC\xA2\xE5\xAD\x97";
    const char *nobodys = "\xEE\x80\x80";
    float question = canvas::MeasureText("?", *font);
    float before = canvas::MeasureText(japanese, *font);
    Report(before == 3 * question, "without a fallback such characters measure as '?'", std::to_string(before));
    Report(!canvas::SetFallbackFontFile(canvas::Font::MODERN_DOS_8X16, "D:\\fonts\\fallback.ttf"), "a built-in font takes no fallback", "");
    size_t memoryBefore = gpu::GetMemoryStatistics().usedBytes;
    Report(canvas::SetFallbackFontFile(*font, "D:\\fonts\\fallback.ttf", 4), "the fallback is named", "4 glyphs of room");
    Report(gpu::GetMemoryStatistics().usedBytes == memoryBefore && canvas::MeasureText("Latin", *font) > 0,
           "nothing is opened or set aside before the first such character", "");

    float advance = canvas::MeasureText(japanese, *font) / 3;
    Report(advance > FONT_HEIGHT * 0.7f && advance < FONT_HEIGHT * 1.5f, "three characters measure about the font's height each", std::to_string(advance));
    Report(canvas::MeasureText(nobodys, *font) == question, "a character neither font has measures as '?'", "");
    Report(gpu::GetMemoryStatistics().usedBytes > memoryBefore, "the atlas is set aside at the first such character", "");

    // What '?' lights in a character's box, to tell a glyph from it.
    int questionLit = DrawAndCount("?", *font, 0, advance);
    int lit = DrawAndCount(japanese, *font, 0, advance);
    Report(lit > 40 && lit != questionLit, "a fallback glyph is drawn", std::to_string(lit) + " lit pixels, '?' has " + std::to_string(questionLit));
    int mixed = DrawAndCount("A\xE6\x97\xA5", *font, 0, canvas::MeasureText("A", *font));
    Report(mixed > 20, "a Latin glyph beside it is drawn from the font itself", std::to_string(mixed) + " lit pixels");

    // Five more characters than the atlas holds, a frame apart: each is drawn when its turn comes, and the first again
    // after it made way.
    // U+672C U+8A9E U+5B57 U+6F22 U+4E2D U+6587.
    const char *others[] = {"\xE6\x9C\xAC", "\xE8\xAA\x9E", "\xE5\xAD\x97", "\xE6\xBC\xA2", "\xE4\xB8\xAD", "\xE6\x96\x87"};
    bool allDrawn = true;
    for (int round = 0; round < 3; round++) {
        for (const char *other : others) {
            int count = DrawAndCount(other, *font, 0, advance);
            allDrawn = allDrawn && count > 40 && count != questionLit;
        }
    }
    Report(allDrawn, "more characters than the atlas holds are drawn in turn", "6 characters, 4 glyphs of room");
    int again = DrawAndCount(japanese, *font, 0, advance);
    Report(again == lit, "a glyph that made way is made again the same", std::to_string(again) + " lit pixels");

    // More new characters in one frame than there is room: the rest are '?' in that frame and nothing breaks.
    std::string crowd = std::string("\xE4\xB8\x80\xE4\xBA\x8C\xE4\xB8\x89\xE5\x9B\x9B\xE4\xBA\x94\xE5\x85\xAD\xE4\xB8\x83\xE5\x85\xAB");
    int crowded = DrawAndCount(crowd.c_str(), *font, 0, advance);
    Report(crowded >= 0, "a frame with more new characters than room is drawn", std::to_string(crowded) + " lit pixels in the first");

    // Two frames without them, so the crowd's glyphs may make way.
    DrawAndCount("A", *font, 0, advance);
    DrawAndCount("A", *font, 0, advance);
    canvas::PrepareGlyphs(*font, prepared);
    int preparedLit = DrawAndCount(prepared, *font, 1, advance);
    Report(preparedLit > 40 && preparedLit != questionLit, "prepared glyphs are drawn", std::to_string(preparedLit) + " lit pixels");
    // The last frame, for a screenshot: both fonts in one line.
    DrawAndCount("XODK \xE6\x97\xA5\xE6\x9C\xAC \xE4\xB8\xAD\xE6\x96\x87", *font, 0, advance);
    canvas::UnloadFont(*font);
    Report(gpu::GetMemoryStatistics().usedBytes <= memoryBefore, "unloading the font frees the fallback's atlas", "");
    std::printf("canvas_fallback_font: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
