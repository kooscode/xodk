// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Compressed images (<xodk/graphics/image.hpp>): their layout (faces, mipmap levels, rows of 4 x 4 blocks, as S3TC and
// DDS files lay them out), and compressing A8R8G8B8 pixels into them with every mipmap level. Builds on the build
// machine too (tools/texture_compressor).

#include "graphics/image/image_private.h"

#include <algorithm>
#include <array>
#include <bit>
#include <new>

namespace xodk::graphics::image {

namespace {

constexpr uint32_t BLOCK_SIDE = 4;
constexpr uint32_t BYTES_PER_TEXEL = 4;
// Fully transparent and opaque alpha.
constexpr uint32_t TRANSPARENT = 0;
constexpr uint32_t OPAQUE = 255;

// The side of a level: halved for each level, at least 1.
uint32_t LevelSide(uint32_t side, uint32_t level)
{
    return std::max(1u, side >> level);
}

// The mipmap levels of a width x height image, down to 1 x 1.
uint32_t FullChainLevels(uint32_t width, uint32_t height)
{
    return static_cast<uint32_t>(std::bit_width(std::max(width, height)));
}

// --- Mipmap levels

// One level of A8R8G8B8 pixels.
struct Level {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint32_t> pixels;
};

// The channel of a pixel at shift (0 blue, 8 green, 16 red, 24 alpha).
uint32_t Channel(uint32_t pixel, uint32_t shift)
{
    return (pixel >> shift) & 0xFF;
}

// The next smaller level: each pixel the average of the 2 x 2 above it (of 2 x 1 or 1 x 2 where a side is 1 already).
Level HalveLevel(const Level &level)
{
    Level half{std::max(1u, level.width / 2), std::max(1u, level.height / 2), {}};
    half.pixels.resize(static_cast<size_t>(half.width) * half.height);
    uint32_t stepX = level.width > 1 ? 1 : 0;
    uint32_t stepY = level.height > 1 ? 1 : 0;
    for (uint32_t y = 0; y < half.height; y++) {
        for (uint32_t x = 0; x < half.width; x++) {
            uint32_t left = x * 2;
            uint32_t top = y * 2;
            std::array<uint32_t, 4> pixels = {
                level.pixels[static_cast<size_t>(top) * level.width + left],
                level.pixels[static_cast<size_t>(top) * level.width + left + stepX],
                level.pixels[static_cast<size_t>(top + stepY) * level.width + left],
                level.pixels[static_cast<size_t>(top + stepY) * level.width + left + stepX],
            };
            uint32_t average = 0;
            for (uint32_t shift = 0; shift < 32; shift += 8) {
                uint32_t sum = 0;
                for (uint32_t pixel : pixels)
                    sum += Channel(pixel, shift);
                average |= ((sum + 2) / 4) << shift;
            }
            half.pixels[static_cast<size_t>(y) * half.width + x] = average;
        }
    }
    return half;
}

// --- A level's blocks

// A level's blocks appended to blocks; the texels of blocks past the level's right or bottom edge repeat its last
// column or row.
void CompressLevel(const Level &level, CompressedFormat format, CompressionQuality quality, std::vector<uint8_t> &blocks)
{
    uint32_t blockBytes = BytesPerBlock(format);
    std::array<uint8_t, BLOCK_SIDE * BLOCK_SIDE * BYTES_PER_TEXEL> rgba;
    for (uint32_t blockY = 0; blockY < level.height; blockY += BLOCK_SIDE) {
        for (uint32_t blockX = 0; blockX < level.width; blockX += BLOCK_SIDE) {
            for (uint32_t row = 0; row < BLOCK_SIDE; row++) {
                for (uint32_t column = 0; column < BLOCK_SIDE; column++) {
                    uint32_t x = std::min(blockX + column, level.width - 1);
                    uint32_t y = std::min(blockY + row, level.height - 1);
                    uint32_t pixel = level.pixels[static_cast<size_t>(y) * level.width + x];
                    uint8_t *texel = rgba.data() + (row * BLOCK_SIDE + column) * BYTES_PER_TEXEL;
                    texel[0] = static_cast<uint8_t>(Channel(pixel, 16));
                    texel[1] = static_cast<uint8_t>(Channel(pixel, 8));
                    texel[2] = static_cast<uint8_t>(Channel(pixel, 0));
                    texel[3] = static_cast<uint8_t>(Channel(pixel, 24));
                }
            }
            size_t offset = blocks.size();
            blocks.resize(offset + blockBytes);
            CompressBlock(rgba.data(), format, quality, blocks.data() + offset);
        }
    }
}

}  // namespace

// --- Layout

const char *DescribeCompressedFormat(CompressedFormat format)
{
    switch (format) {
    case CompressedFormat::DXT1:
        return "DXT1";
    case CompressedFormat::DXT1_WITH_ALPHA:
        return "DXT1 with alpha";
    case CompressedFormat::DXT3:
        return "DXT3";
    case CompressedFormat::DXT5:
        return "DXT5";
    }
    return "unknown format";
}

uint32_t BytesPerBlock(CompressedFormat format)
{
    return format == CompressedFormat::DXT1 || format == CompressedFormat::DXT1_WITH_ALPHA ? 8 : 16;
}

size_t LevelBytes(CompressedFormat format, uint32_t width, uint32_t height)
{
    size_t blocksWide = (static_cast<size_t>(width) + BLOCK_SIDE - 1) / BLOCK_SIDE;
    size_t blocksHigh = (static_cast<size_t>(height) + BLOCK_SIDE - 1) / BLOCK_SIDE;
    return blocksWide * blocksHigh * BytesPerBlock(format);
}

size_t ImageBytes(CompressedFormat format, uint32_t width, uint32_t height, uint32_t faceCount, uint32_t levelCount)
{
    if (width == 0 || height == 0 || levelCount == 0 || levelCount > FullChainLevels(width, height))
        return 0;
    size_t faceBytes = 0;
    for (uint32_t level = 0; level < levelCount; level++)
        faceBytes += LevelBytes(format, LevelSide(width, level), LevelSide(height, level));
    return faceBytes * faceCount;
}

CompressedImageView ViewOf(const CompressedImage &image)
{
    return CompressedImageView{image.width,      image.height,     image.format,       image.premultipliedAlpha,
                               image.faceCount,  image.levelCount, image.blocks.data(), image.blocks.size()};
}

CompressedLevel FindLevel(const CompressedImageView &image, uint32_t face, uint32_t level)
{
    size_t imageBytes = ImageBytes(image.format, image.width, image.height, image.faceCount, image.levelCount);
    if (face >= image.faceCount || level >= image.levelCount || imageBytes == 0 || image.bytes < imageBytes)
        return {};
    size_t offset = imageBytes / image.faceCount * face;
    for (uint32_t earlier = 0; earlier < level; earlier++)
        offset += LevelBytes(image.format, LevelSide(image.width, earlier), LevelSide(image.height, earlier));
    uint32_t width = LevelSide(image.width, level);
    uint32_t height = LevelSide(image.height, level);
    return CompressedLevel{width, height, image.blocks + offset, LevelBytes(image.format, width, height)};
}

CompressedLevel FindLevel(const CompressedImage &image, uint32_t face, uint32_t level)
{
    return FindLevel(ViewOf(image), face, level);
}

// --- Compressing

CompressedFormat ChooseCompressedFormat(const uint32_t *pixels, size_t count)
{
    CompressedFormat format = CompressedFormat::DXT1;
    for (size_t pixel = 0; pixel < count; pixel++) {
        uint32_t alpha = Channel(pixels[pixel], 24);
        if (alpha == OPAQUE)
            continue;
        if (alpha != TRANSPARENT)
            return CompressedFormat::DXT5;
        format = CompressedFormat::DXT1_WITH_ALPHA;
    }
    return format;
}

CompressedFormat ChooseCompressedFormat(const Image &image)
{
    return ChooseCompressedFormat(image.pixels.data(), image.pixels.size());
}

namespace {

bool CompressPixelsOrThrow(std::span<const uint32_t *const> faces, uint32_t width, uint32_t height, CompressedFormat format, Mipmaps mipmaps,
                           CompressionQuality quality, CompressedImage *compressed)
{
    if (width == 0 || height == 0 || (faces.size() != 1 && faces.size() != 6) || (faces.size() == 6 && width != height))
        return false;
    uint32_t levelCount = mipmaps == Mipmaps::ALL ? FullChainLevels(width, height) : 1;
    CompressedImage result{width, height, format, false, static_cast<uint32_t>(faces.size()), levelCount, {}};
    result.blocks.reserve(ImageBytes(format, width, height, result.faceCount, levelCount));
    for (const uint32_t *pixels : faces) {
        if (pixels == nullptr)
            return false;
        Level level{width, height, std::vector<uint32_t>(pixels, pixels + static_cast<size_t>(width) * height)};
        for (uint32_t index = 0; index < levelCount; index++) {
            if (index > 0)
                level = HalveLevel(level);
            CompressLevel(level, format, quality, result.blocks);
        }
    }
    *compressed = std::move(result);
    return true;
}

}  // namespace

bool CompressPixels(std::span<const uint32_t *const> faces, uint32_t width, uint32_t height, CompressedFormat format, Mipmaps mipmaps,
                    CompressionQuality quality, CompressedImage *compressed)
{
    // Without memory for the blocks or a level the compression fails like any other: false, never an exception (titles
    // build without exceptions, and C callers cannot take one).
    try {
        return CompressPixelsOrThrow(faces, width, height, format, mipmaps, quality, compressed);
    } catch (const std::bad_alloc &) {
        return false;
    }
}

bool Compress(const Image &image, CompressedFormat format, Mipmaps mipmaps, CompressionQuality quality, CompressedImage *compressed)
{
    if (image.pixels.size() != static_cast<size_t>(image.width) * image.height)
        return false;
    std::array<const uint32_t *, 1> faces = {image.pixels.data()};
    return CompressPixels(faces, image.width, image.height, format, mipmaps, quality, compressed);
}

bool CompressCubeMap(std::span<const Image, 6> faces, CompressedFormat format, Mipmaps mipmaps, CompressionQuality quality, CompressedImage *compressed)
{
    std::array<const uint32_t *, 6> pixels;
    for (size_t face = 0; face < faces.size(); face++) {
        const Image &image = faces[face];
        if (image.width != faces[0].width || image.height != faces[0].height || image.pixels.size() != static_cast<size_t>(image.width) * image.height)
            return false;
        pixels[face] = image.pixels.data();
    }
    return CompressPixels(pixels, faces[0].width, faces[0].height, format, mipmaps, quality, compressed);
}

}  // namespace xodk::graphics::image
