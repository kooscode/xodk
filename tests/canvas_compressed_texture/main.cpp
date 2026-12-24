// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Tests canvas::CreateCompressedTexture (<xodk/graphics/canvas.hpp>) in xemu or on a console: a picture with a red and a
// blue half is compressed, drawn at its own size, larger, smaller and tinted, between draws of a linear texture and of
// text, and read back from the screen's buffer. Each check prints
//     canvas_compressed_texture: PASS|FAIL <check> (<detail>)
// then "canvas_compressed_texture: done, P passed, F failed".

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>
#include <xodk.h>
#include <xodk.hpp>

namespace canvas = xodk::graphics::canvas;
namespace gpu = xodk::graphics::gpu;
namespace image = xodk::graphics::image;

namespace {

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    std::printf("canvas_compressed_texture: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

constexpr uint32_t RED = 0xFFFF0000;
constexpr uint32_t BLUE = 0xFF0000FF;
constexpr uint32_t GREEN = 0xFF00FF00;
constexpr canvas::Colour WHITE{1, 1, 1, 1};

// The left half one colour and the right half another.
image::Image MakeHalves(uint32_t size, uint32_t left, uint32_t right)
{
    image::Image picture{size, size, std::vector<uint32_t>(size * size)};
    for (uint32_t row = 0; row < size; row++) {
        for (uint32_t column = 0; column < size; column++)
            picture.pixels[row * size + column] = column < size / 2 ? left : right;
    }
    return picture;
}

void BeginPicture()
{
    canvas::Rect all{0, 0, canvas::GetLogicalWidth(), canvas::GetLogicalHeight()};
    canvas::FillRects(&all, 1, canvas::Colour{0, 0, 0, 1}, canvas::Blend::NONE);
}

// Shows what was drawn and checks the pixel at x, y of the screen; a channel may be off by a 5- or 6-bit step.
void ShowAndCheck(int x, int y, uint32_t expected, const char *check)
{
    canvas::Present();
    gpu::WaitForIdle();
    const uint32_t *front = gpu::GetFrontBuffer();
    uint32_t pixel = front == nullptr ? 0xDEADBEEF : front[static_cast<uint32_t>(y) * (gpu::GetFramebufferPitch() / 4) + static_cast<uint32_t>(x)];
    bool close = true;
    for (int shift = 0; shift < 24; shift += 8) {
        int difference = static_cast<int>((pixel >> shift) & 0xFF) - static_cast<int>((expected >> shift) & 0xFF);
        close = close && difference >= -8 && difference <= 8;
    }
    char detail[64];
    std::snprintf(detail, sizeof(detail), "0x%06X, expected 0x%06X", static_cast<unsigned>(pixel & 0xFFFFFF), static_cast<unsigned>(expected & 0xFFFFFF));
    Report(close, check, detail);
}

}  // namespace

int main()
{
    std::printf("canvas_compressed_texture: start\n");
    if (!canvas::Open()) {
        std::printf("canvas_compressed_texture: FAIL the canvas opens ()\ncanvas_compressed_texture: done, 0 passed, 1 failed\n");
        return 1;
    }
    image::CompressedImage halves;
    bool compressed = image::Compress(MakeHalves(64, RED, BLUE), image::CompressedFormat::DXT1, image::Mipmaps::ALL, image::CompressionQuality::FAST, &halves);
    Report(compressed, "a 64 x 64 picture compresses with its mipmap levels", "");
    canvas::Texture *texture = compressed ? canvas::CreateCompressedTexture(halves) : nullptr;
    Report(texture != nullptr, "a compressed texture is created from it", "");
    image::Image plainPicture = MakeHalves(40, GREEN, RED);
    canvas::Texture *plain = canvas::CreateTexture(40, 40, plainPicture.pixels.data(), canvas::Filter::LINEAR);
    Report(plain != nullptr, "a texture of pixels is created beside it", "");

    if (texture != nullptr && plain != nullptr) {
        BeginPicture();
        canvas::DrawTexture(texture, canvas::Rect{100, 100, 64, 64}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(110, 130, RED, "its left half is drawn at its own size");
        BeginPicture();
        canvas::DrawTexture(texture, canvas::Rect{100, 100, 64, 64}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(150, 130, BLUE, "its right half is drawn at its own size");
        BeginPicture();
        canvas::DrawTexture(texture, canvas::Rect{100, 100, 64, 64}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(170, 130, 0xFF000000, "nothing is drawn past it");

        BeginPicture();
        canvas::DrawTexture(texture, canvas::Rect{100, 100, 256, 256}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(300, 300, BLUE, "it is drawn four times as large");
        BeginPicture();
        canvas::DrawTexture(texture, canvas::Rect{100, 100, 16, 16}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(103, 108, RED, "it is drawn at a quarter of its size from a mipmap level");
        BeginPicture();
        canvas::DrawTexture(texture, canvas::Rect{100, 100, 16, 16}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(112, 108, BLUE, "the mipmap level keeps its halves");
        BeginPicture();
        canvas::DrawTexture(texture, canvas::Rect{100, 100, 64, 64}, canvas::Colour{0.5f, 1, 1, 1}, canvas::Blend::NONE);
        ShowAndCheck(110, 130, 0xFF7F0000, "the draw's colour tints it");

        // The linear texture after the compressed one, and the other way round, each with its own coordinates.
        BeginPicture();
        canvas::DrawTexture(texture, canvas::Rect{100, 100, 64, 64}, WHITE, canvas::Blend::NONE);
        canvas::DrawTexture(plain, canvas::Rect{200, 100, 40, 40}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(230, 120, RED, "a texture of pixels drawn after it keeps its own coordinates");
        BeginPicture();
        canvas::DrawTexture(plain, canvas::Rect{200, 100, 40, 40}, WHITE, canvas::Blend::NONE);
        canvas::DrawTexture(texture, canvas::Rect{100, 100, 64, 64}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(150, 130, BLUE, "the compressed texture drawn after a texture of pixels keeps its own");
        BeginPicture();
        canvas::DrawTexture(texture, canvas::Rect{100, 100, 64, 64}, WHITE, canvas::Blend::NONE);
        canvas::SetScale(2);
        canvas::DrawText(100, 100, canvas::Colour{0, 1, 0, 1}, "MMMM");
        canvas::SetScale(1);
        canvas::DrawTexture(texture, canvas::Rect{300, 100, 64, 64}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(350, 130, BLUE, "it is drawn again after scaled text");

        // A region of it through DrawGeometry, whose coordinates run from 0 to 1.
        BeginPicture();
        canvas::Vertex corners[4] = {{{100, 100}, WHITE, {0.5f, 0}}, {{164, 100}, WHITE, {1, 0}}, {{164, 164}, WHITE, {1, 1}}, {{100, 164}, WHITE, {0.5f, 1}}};
        const int indexes[6] = {0, 1, 2, 0, 2, 3};
        canvas::DrawGeometry(texture, corners, 4, indexes, 6, canvas::Blend::NONE);
        ShowAndCheck(105, 130, BLUE, "DrawGeometry draws its right half alone");

        // Coordinates from 0 to 2 across 128 pixels: clamped, the second half is the edge's blue; repeated, the picture again.
        canvas::Vertex twice[4] = {{{100, 100}, WHITE, {0, 0}}, {{228, 100}, WHITE, {2, 0}}, {{228, 164}, WHITE, {2, 1}}, {{100, 164}, WHITE, {0, 1}}};
        BeginPicture();
        canvas::DrawGeometry(texture, twice, 4, indexes, 6, canvas::Blend::NONE);
        ShowAndCheck(180, 130, BLUE, "past its edge a clamped texture shows its edge");
        Report(canvas::SetTextureWrap(texture, canvas::Wrap::REPEAT), "a compressed texture is set to repeat", "");
        BeginPicture();
        canvas::DrawGeometry(texture, twice, 4, indexes, 6, canvas::Blend::NONE);
        ShowAndCheck(180, 130, RED, "past its edge a repeating texture shows itself again");
        Report(!canvas::SetTextureWrap(plain, canvas::Wrap::REPEAT), "a texture of pixels is refused repeating", "");
        Report(canvas::SetTextureWrap(texture, canvas::Wrap::CLAMP), "it is set back to clamp", "");
        BeginPicture();
        canvas::DrawGeometry(texture, twice, 4, indexes, 6, canvas::Blend::NONE);
        ShowAndCheck(180, 130, BLUE, "and clamps again");
    }

    image::CompressedImage odd;
    if (image::Compress(MakeHalves(40, RED, BLUE), image::CompressedFormat::DXT1, image::Mipmaps::NONE, image::CompressionQuality::FAST, &odd))
        Report(canvas::CreateCompressedTexture(odd) == nullptr, "a picture whose sides are not powers of two is refused", "");
    Report(canvas::CreateCompressedTexture(image::CompressedImage{}) == nullptr, "an empty image is refused", "");

    xodk_compressed_image view{halves.width, halves.height, XODK_IMAGE_DXT1, false, 1, halves.levelCount, halves.blocks.data(),
                               halves.blocks.size()};
    xodk_canvas_texture *fromC = xodk_canvas_create_compressed_texture(&view);
    Report(fromC != nullptr, "the C interface creates the texture", "");
    xodk_canvas_destroy_texture(fromC);

    // A texture of pixels takes new pixels, whole or in an area, also in the middle of a frame that drew with the old
    // ones; a compressed texture and an area past the edge are refused.
    if (plain != nullptr) {
        float scale = static_cast<float>(gpu::GetFramebufferHeight()) / canvas::GetLogicalHeight();
        std::vector<uint32_t> blue(40 * 40, BLUE);
        std::vector<uint32_t> green(16 * 16, GREEN);
        Report(canvas::UpdateTexture(plain, blue.data()), "a texture of pixels takes new pixels", "");
        BeginPicture();
        canvas::DrawTexture(plain, canvas::Rect{100, 100, 40, 40}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(static_cast<int>(110 * scale), static_cast<int>(110 * scale), BLUE, "the new pixels are drawn");
        BeginPicture();
        canvas::DrawTexture(plain, canvas::Rect{100, 100, 40, 40}, WHITE, canvas::Blend::NONE);
        Report(canvas::UpdateTextureArea(plain, 20, 20, 16, 16, green.data()), "an area takes new pixels in the middle of a frame", "");
        canvas::DrawTexture(plain, canvas::Rect{200, 100, 40, 40}, WHITE, canvas::Blend::NONE);
        canvas::Present();
        gpu::WaitForIdle();
        BeginPicture();
        canvas::DrawTexture(plain, canvas::Rect{100, 100, 40, 40}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(static_cast<int>(128 * scale), static_cast<int>(128 * scale), GREEN, "the area's pixels are drawn");
        BeginPicture();
        canvas::DrawTexture(plain, canvas::Rect{100, 100, 40, 40}, WHITE, canvas::Blend::NONE);
        ShowAndCheck(static_cast<int>(110 * scale), static_cast<int>(110 * scale), BLUE, "the pixels outside the area stay");
        Report(!canvas::UpdateTextureArea(plain, 30, 30, 16, 16, green.data()), "an area past the edge is refused", "");
        Report(texture == nullptr || !canvas::UpdateTexture(texture, blue.data()), "a compressed texture is refused", "");
        Report(xodk_canvas_update_texture(reinterpret_cast<xodk_canvas_texture *>(plain), blue.data()), "the C interface updates a texture", "");
    }
    canvas::DestroyTexture(texture);
    canvas::DestroyTexture(plain);

    std::printf("canvas_compressed_texture: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
