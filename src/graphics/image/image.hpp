// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Images for titles: PNG, JPEG, BMP and TGA files (or the same in memory) decoded into the A8R8G8B8 pixels the GPU and
// the framebuffer take, and copied into GPU memory as a texture; and compressed images: DXT (S3TC) blocks with their
// mipmap levels, which the GPU samples as they are, read from and written to DDS files or compressed from pixels. The
// C API is <xodk/graphics/image.h>.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace xodk::graphics::image {

enum class LoadResult : uint8_t {
    SUCCESS,
    CANNOT_OPEN,     // no such file, or it cannot be opened
    READ_FAILED,     // the file could not be read to its end
    UNREADABLE,      // not a PNG, JPEG, BMP or TGA image (a DDS file for LoadDDS), or a damaged one
    OUT_OF_MEMORY,   // the memory for the file or its pixels ran out
    UNSUPPORTED,     // a DDS file of another kind than DXT1 to DXT5 blocks in 2D or a whole cube map (uncompressed, a volume)
};

[[nodiscard]] const char *DescribeLoadResult(LoadResult result);

// width x height pixels, row after row with no gap (pitch width * 4 bytes), each 0xAARRGGBB: A8R8G8B8, the GPU's and the
// framebuffer's 32-bit format. An image without alpha is opaque (alpha 0xFF).
struct Image {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint32_t> pixels;
};

// Decodes the image file at path, or the image file's bytes at data, into image.
[[nodiscard]] LoadResult Load(const char *path, Image *image);
[[nodiscard]] LoadResult LoadFromMemory(const void *data, size_t bytes, Image *image);

enum class TextureLayout : uint8_t {
    LINEAR,    // rows as in the image (a linear A8R8G8B8 texture; any size)
    SWIZZLED,  // the GPU's swizzled order (a swizzled A8R8G8B8 texture; width and height powers of two)
};

// The image's pixels copied into new GPU memory (gpu::AllocateMemory) in layout, or null when there is no memory or a
// swizzled texture's sides are not powers of two. Free it with gpu::FreeMemory.
[[nodiscard]] void *CreateTexture(const Image &image, TextureLayout layout);

// --- Compressed images

// The S3TC (DXT) block formats: each holds 4 x 4 texels, which the GPU decodes as it samples them.
enum class CompressedFormat : uint8_t {
    DXT1,             // 8 bytes a block: colour only (4 bits a texel)
    DXT1_WITH_ALPHA,  // 8 bytes a block: colour, each texel opaque or transparent (cut-outs)
    DXT3,             // 16 bytes a block: colour and 4 bits of alpha a texel (sharp changes of alpha)
    DXT5,             // 16 bytes a block: colour and interpolated alpha (smooth alpha)
};

// The format's name for logs and screens: "DXT1", "DXT1 with alpha", "DXT3" or "DXT5".
[[nodiscard]] const char *DescribeCompressedFormat(CompressedFormat format);

// A compressed texture: a 2D image or a cube map, each face with its mipmap levels.
struct CompressedImage {
    uint32_t width = 0;  // the largest level's
    uint32_t height = 0;
    CompressedFormat format = CompressedFormat::DXT1;
    bool premultipliedAlpha = false;  // colours already multiplied by alpha (a DDS file's DXT2 and DXT4): blend with GL_ONE
    uint32_t faceCount = 1;           // 1, or 6 for a cube map: +X, -X, +Y, -Y, +Z, -Z
    uint32_t levelCount = 0;          // each face's mipmap levels, from width x height down (halving each side, at least 1)
    std::vector<uint8_t> blocks;      // face after face, each face's levels largest first, each level's blocks row by row
};

// One level of one face: its size in texels and its blocks inside the image.
struct CompressedLevel {
    uint32_t width = 0;
    uint32_t height = 0;
    const uint8_t *blocks = nullptr;  // null when the image has no such face or level
    size_t bytes = 0;
};

[[nodiscard]] CompressedLevel FindLevel(const CompressedImage &image, uint32_t face, uint32_t level);

// Reads a DDS file, or a DDS file's bytes at data, into image: DXT1, DXT2, DXT3, DXT4 or DXT5 blocks (also as BC1 to
// BC3 in a DX10 header), a 2D image or a cube map with all six faces, with its mipmap levels.
[[nodiscard]] LoadResult LoadDDS(const char *path, CompressedImage *image);
[[nodiscard]] LoadResult LoadDDSFromMemory(const void *data, size_t bytes, CompressedImage *image);

// Writes image as a DDS file; false when the file cannot be written or the image is not whole.
[[nodiscard]] bool SaveDDS(const CompressedImage &image, const char *path);

// Whether every level is made down to 1 x 1 texel (mipmaps for minified textures) or only the image itself.
enum class Mipmaps : uint8_t {
    NONE,
    ALL,
};

// FAST suits compressing while a title runs; BEST takes about a third longer for fewer colour errors (tools, loading screens).
enum class CompressionQuality : uint8_t {
    FAST,
    BEST,
};

// The format an image needs: DXT1 when every pixel is opaque, DXT1_WITH_ALPHA when each is opaque or fully transparent,
// else DXT5.
[[nodiscard]] CompressedFormat ChooseCompressedFormat(const Image &image);

// Compresses image (any size; the GPU takes compressed textures with power-of-two sides) into compressed, each mipmap
// level the average of the one above it, 2 x 2 texels for one. DXT1_WITH_ALPHA makes texels with alpha below 128
// transparent. Any thread. False for an empty image, or when the memory for the levels or the blocks runs out.
[[nodiscard]] bool Compress(const Image &image, CompressedFormat format, Mipmaps mipmaps, CompressionQuality quality, CompressedImage *compressed);

// The same for a cube map's six faces (+X, -X, +Y, -Y, +Z, -Z), square and of one size; false otherwise.
[[nodiscard]] bool CompressCubeMap(std::span<const Image, 6> faces, CompressedFormat format, Mipmaps mipmaps, CompressionQuality quality,
                                   CompressedImage *compressed);

}  // namespace xodk::graphics::image
