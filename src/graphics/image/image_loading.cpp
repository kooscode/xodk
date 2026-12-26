// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Image loading (<xodk/graphics/image.hpp>) on stb_image (third_party/stb), which stays inside libxodk: its functions
// are static here, so they cannot clash with a title's own copy. stb_image gives R, G, B, A bytes; the GPU takes A8R8G8B8.

#include "graphics/image/image_private.h"

#include <bit>
#include <cstring>
#include <memory>
#include <new>
#include <xodk/graphics/gpu.hpp>
#include <xodk/graphics/swizzle.hpp>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#include <stb_image.h>

namespace xodk::graphics::image {

namespace {

constexpr uint32_t BYTES_PER_PIXEL = 4;

struct DecodedPixelsFreer {
    void operator()(stbi_uc *pixels) const
    {
        stbi_image_free(pixels);
    }
};

// R, G, B, A bytes to 0xAARRGGBB.
uint32_t ToArgb(const stbi_uc *rgba)
{
    return static_cast<uint32_t>(rgba[3]) << 24 | static_cast<uint32_t>(rgba[0]) << 16 | static_cast<uint32_t>(rgba[1]) << 8 | rgba[2];
}

}  // namespace

const char *DescribeLoadResult(LoadResult result)
{
    switch (result) {
    case LoadResult::SUCCESS:
        return "success";
    case LoadResult::CANNOT_OPEN:
        return "the file cannot be opened";
    case LoadResult::READ_FAILED:
        return "the file could not be read";
    case LoadResult::UNREADABLE:
        return "not a PNG, JPEG, BMP or TGA image (a DDS file for LoadDDS), or a damaged one";
    case LoadResult::OUT_OF_MEMORY:
        return "out of memory";
    case LoadResult::UNSUPPORTED:
        return "a DDS file of another kind than DXT1 to DXT5 in 2D or a whole cube map";
    }
    return "unknown result";
}

LoadResult LoadFromMemory(const void *data, size_t bytes, Image *image)
{
    if (bytes > static_cast<size_t>(INT32_MAX))
        return LoadResult::UNREADABLE;
    int width = 0;
    int height = 0;
    int channels = 0;
    std::unique_ptr<stbi_uc, DecodedPixelsFreer> rgba(
        stbi_load_from_memory(static_cast<const stbi_uc *>(data), static_cast<int>(bytes), &width, &height, &channels, BYTES_PER_PIXEL));
    if (rgba == nullptr)
        return std::strcmp(stbi_failure_reason(), "outofmem") == 0 ? LoadResult::OUT_OF_MEMORY : LoadResult::UNREADABLE;
    size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
    // With the memory gone the load says so; the exception would end the title (titles build without exceptions, and C
    // callers cannot take one).
    try {
        image->pixels.resize(pixelCount);
    } catch (const std::bad_alloc &) {
        return LoadResult::OUT_OF_MEMORY;
    }
    image->width = static_cast<uint32_t>(width);
    image->height = static_cast<uint32_t>(height);
    for (size_t pixel = 0; pixel < pixelCount; pixel++)
        image->pixels[pixel] = ToArgb(rgba.get() + pixel * BYTES_PER_PIXEL);
    return LoadResult::SUCCESS;
}

LoadResult Load(const char *path, Image *image)
{
    std::vector<uint8_t> bytes;
    LoadResult result = ReadWholeFile(path, &bytes);
    if (result != LoadResult::SUCCESS)
        return result;
    return LoadFromMemory(bytes.data(), bytes.size(), image);
}

void *CreateTextureFromPixels(uint32_t width, uint32_t height, const uint32_t *pixels, TextureLayout layout)
{
    if (layout == TextureLayout::SWIZZLED && (!std::has_single_bit(width) || !std::has_single_bit(height)))
        return nullptr;
    size_t pitch = static_cast<size_t>(width) * BYTES_PER_PIXEL;
    size_t bytes = pitch * height;
    auto *texture = static_cast<uint8_t *>(gpu::AllocateMemory(bytes == 0 ? 1 : bytes));
    if (texture == nullptr)
        return nullptr;
    const auto *linear = reinterpret_cast<const uint8_t *>(pixels);
    if (layout == TextureLayout::SWIZZLED)
        gpu::SwizzleRectangle(linear, width, height, texture, static_cast<unsigned int>(pitch), BYTES_PER_PIXEL);
    else
        std::memcpy(texture, linear, bytes);
    return texture;
}

void *CreateTexture(const Image &image, TextureLayout layout)
{
    return CreateTextureFromPixels(image.width, image.height, image.pixels.data(), layout);
}

}  // namespace xodk::graphics::image
