// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests that the canvas (<xodk/graphics/canvas.hpp>) keeps a texture's memory until the GPU has drawn with it, in xemu
// or on a console: a texture destroyed after it was drawn in a frame, and others created at once in the memory it
// left, must still show its own pixels in that frame; the same for a texture drawn in the frame before, for one
// destroyed while its draw still waits to be merged, and for more pixel-art magnifications in one frame than the
// canvas keeps correction tables for. Each check prints
//     canvas_texture_lifetime: PASS|FAIL <check> (<detail>)
// then "canvas_texture_lifetime: done, P passed, F failed".

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>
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
    std::printf("canvas_texture_lifetime: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

constexpr int TEXTURE_SIZE = 64;
constexpr uint32_t RED = 0xFFFF0000;
constexpr uint32_t GREEN = 0xFF00FF00;
constexpr uint32_t BLUE = 0xFF0000FF;
constexpr uint32_t YELLOW = 0xFFFFFF00;
constexpr canvas::Colour WHITE{1, 1, 1, 1};

int outputWidth = 0;
int outputHeight = 0;
std::vector<uint32_t> frame;

canvas::Texture *MakeSolidTexture(uint32_t colour)
{
    static std::vector<uint32_t> texels;
    texels.assign(TEXTURE_SIZE * TEXTURE_SIZE, colour);
    return canvas::CreateTexture(TEXTURE_SIZE, TEXTURE_SIZE, texels.data(), canvas::Filter::LINEAR);
}

void ClearFrame()
{
    canvas::Rect all{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
    canvas::FillRects(&all, 1, canvas::Colour{0, 0, 0, 1}, canvas::Blend::NONE);
}

// Presents the frame and reads it back; the pixel at x, y of it.
bool ShowFrame()
{
    canvas::Present();
    return canvas::ReadFrame(frame.data(), outputWidth, outputHeight);
}

uint32_t PixelAt(int x, int y)
{
    return frame[static_cast<size_t>(y) * static_cast<size_t>(outputWidth) + static_cast<size_t>(x)];
}

// Destroys texture and at once creates others of its size in other colours, which take the memory a destroyed texture
// leaves when it is freed too early; they are destroyed again.
void ReplaceTexture(canvas::Texture *texture)
{
    canvas::DestroyTexture(texture);
    std::array<canvas::Texture *, 4> others{};
    for (canvas::Texture *&other : others)
        other = MakeSolidTexture(YELLOW);
    for (canvas::Texture *other : others)
        canvas::DestroyTexture(other);
}

// A texture drawn and destroyed in one frame shows its own pixels in it: alone, then with a second texture drawn
// from the memory it left.
void TestDestroyedInFrame()
{
    char detail[96];
    ClearFrame();
    canvas::Texture *red = MakeSolidTexture(RED);
    canvas::DrawTexture(red, canvas::Rect{40, 40, 100, 100}, WHITE, canvas::Blend::NONE);
    ReplaceTexture(red);
    canvas::Texture *blue = MakeSolidTexture(BLUE);
    canvas::DrawTexture(blue, canvas::Rect{200, 40, 100, 100}, WHITE, canvas::Blend::NONE);
    bool read = ShowFrame();
    std::snprintf(detail, sizeof(detail), "first %08lX, second %08lX", static_cast<unsigned long>(PixelAt(90, 90)),
                  static_cast<unsigned long>(PixelAt(250, 90)));
    Report(read && PixelAt(90, 90) == RED && PixelAt(250, 90) == BLUE, "a texture destroyed in the frame it was drawn in keeps its pixels", detail);
    canvas::DestroyTexture(blue);
}

// A texture drawn in one frame and destroyed at the start of the next, before the GPU need have finished the first.
void TestDestroyedNextFrame()
{
    char detail[96];
    bool every = true;
    uint32_t wrong = 0;
    for (int round = 0; round < 20; round++) {
        ClearFrame();
        canvas::Texture *green = MakeSolidTexture(GREEN);
        // Many draws before it, so the GPU is still busy with the frame when the texture goes.
        for (int row = 0; row < 40; row++) {
            canvas::Rect bar{0, 200 + static_cast<float>(row) * 4, canvas::GetLogicalWidth(), 2};
            canvas::FillRects(&bar, 1, canvas::Colour{0.2f, 0.2f, 0.2f, 1}, canvas::Blend::BLEND);
            canvas::DrawTexture(green, canvas::Rect{40, 40, 100, 100}, WHITE, canvas::Blend::NONE);
        }
        canvas::Present();
        ReplaceTexture(green);
        if (!canvas::ReadFrame(frame.data(), outputWidth, outputHeight) || PixelAt(90, 90) != GREEN) {
            every = false;
            wrong = PixelAt(90, 90);
        }
    }
    std::snprintf(detail, sizeof(detail), "20 frames, a wrong pixel %08lX", static_cast<unsigned long>(wrong));
    Report(every, "a texture destroyed right after its frame was presented keeps its pixels in it", detail);
}

// Pixel-art quads at more magnifications in one frame than there are correction tables: each must look as it does
// drawn alone in a frame.
void TestPixelArtTables()
{
    constexpr int SIZES = 12;
    constexpr int ART = 8;
    std::array<uint32_t, ART * ART> art{};
    for (int index = 0; index < ART * ART; index++)
        art[static_cast<size_t>(index)] = ((index + index / ART) & 1) != 0 ? 0xFFFFFFFF : 0xFF202020;
    canvas::Texture *texture = canvas::CreateTexture(ART, ART, art.data(), canvas::Filter::PIXEL_ART);
    auto place = [](int size) {
        float side = 20 + static_cast<float>(size) * 7.3f;
        return canvas::Rect{20 + static_cast<float>(size % 6) * 110, 380 + static_cast<float>(size / 6) * 110, side, side * 0.93f};
    };
    constexpr int BOX = 110;
    std::vector<uint32_t> alone(static_cast<size_t>(SIZES) * BOX * BOX);
    auto copyBox = [&place](int size, uint32_t *out) {
        canvas::Rect at = place(size);
        for (int y = 0; y < BOX; y++) {
            for (int x = 0; x < BOX; x++)
                out[y * BOX + x] = PixelAt(static_cast<int>(at.x) + x, static_cast<int>(at.y) + y);
        }
    };
    bool read = true;
    for (int size = 0; size < SIZES; size++) {
        ClearFrame();
        canvas::DrawTexture(texture, place(size), WHITE, canvas::Blend::NONE);
        read = ShowFrame() && read;
        copyBox(size, &alone[static_cast<size_t>(size) * BOX * BOX]);
    }
    ClearFrame();
    for (int size = 0; size < SIZES; size++)
        canvas::DrawTexture(texture, place(size), WHITE, canvas::Blend::NONE);
    read = ShowFrame() && read;
    int different = 0;
    int firstDifferent = -1;
    std::vector<uint32_t> together(BOX * BOX);
    for (int size = 0; size < SIZES; size++) {
        copyBox(size, together.data());
        for (int index = 0; index < BOX * BOX; index++) {
            if (together[static_cast<size_t>(index)] == alone[static_cast<size_t>(size) * BOX * BOX + static_cast<size_t>(index)])
                continue;
            different++;
            if (firstDifferent < 0)
                firstDifferent = size;
        }
    }
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%d pixels differ, first in quad %d of %d", different, firstDifferent, SIZES);
    Report(read && different == 0, "pixel-art quads at 12 magnifications in one frame look as each does alone", detail);
    canvas::DestroyTexture(texture);
}

}  // namespace

int main()
{
    std::printf("canvas_texture_lifetime: start\n");
    if (!canvas::Open()) {
        std::printf("canvas_texture_lifetime: FAIL the canvas opens ()\ncanvas_texture_lifetime: done, 0 passed, 1 failed\n");
        return 1;
    }
    outputWidth = canvas::GetOutputWidth();
    outputHeight = canvas::GetOutputHeight();
    frame.resize(static_cast<size_t>(outputWidth) * static_cast<size_t>(outputHeight));
    TestDestroyedInFrame();
    TestDestroyedNextFrame();
    TestPixelArtTables();
    std::printf("canvas_texture_lifetime: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
