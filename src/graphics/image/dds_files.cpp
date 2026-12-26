// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// DDS files (<xodk/graphics/image.hpp>): DXT1 to DXT5 compressed images read and written as Microsoft's public DDS
// documentation lays them out ("DDS_HEADER structure", "DDS_PIXELFORMAT structure", "DDS_HEADER_DXT10 structure" and
// "Programming Guide for DDS"): the magic "DDS ", a 124-byte header with a 32-byte pixel format, an optional 20-byte DX10
// header, then each face's levels, largest first. All numbers are 32-bit little-endian. Builds on the build machine
// too (tools/texture_compressor).

#include "graphics/image/image_private.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

namespace xodk::graphics::image {

namespace {

constexpr uint32_t MAGIC = 0x20534444;  // "DDS "
constexpr size_t HEADER_BYTES = 124;
constexpr size_t PIXEL_FORMAT_BYTES = 32;
constexpr size_t DX10_HEADER_BYTES = 20;
constexpr size_t MAGIC_BYTES = 4;

// The header's byte offsets.
constexpr size_t HEADER_FLAGS = 4;
constexpr size_t HEADER_HEIGHT = 8;
constexpr size_t HEADER_WIDTH = 12;
constexpr size_t HEADER_LINEAR_SIZE = 16;
constexpr size_t HEADER_MIPMAP_COUNT = 24;
constexpr size_t HEADER_PIXEL_FORMAT = 72;
constexpr size_t HEADER_CAPS = 104;
constexpr size_t HEADER_CAPS2 = 108;

// The pixel format's byte offsets (from its start).
constexpr size_t PIXEL_FORMAT_FLAGS = 4;
constexpr size_t PIXEL_FORMAT_FOUR_CC = 8;

// The DX10 header's byte offsets.
constexpr size_t DX10_FORMAT = 0;
constexpr size_t DX10_DIMENSION = 4;
constexpr size_t DX10_MISC_FLAGS = 8;
constexpr size_t DX10_ARRAY_SIZE = 12;
constexpr size_t DX10_MISC_FLAGS2 = 16;

// The header's flags.
constexpr uint32_t DDSD_CAPS = 0x1;
constexpr uint32_t DDSD_HEIGHT = 0x2;
constexpr uint32_t DDSD_WIDTH = 0x4;
constexpr uint32_t DDSD_PIXELFORMAT = 0x1000;
constexpr uint32_t DDSD_MIPMAPCOUNT = 0x20000;
constexpr uint32_t DDSD_LINEARSIZE = 0x80000;
constexpr uint32_t DDSD_DEPTH = 0x800000;

// The pixel format's flags.
constexpr uint32_t DDPF_ALPHAPIXELS = 0x1;
constexpr uint32_t DDPF_FOURCC = 0x4;

// The caps.
constexpr uint32_t DDSCAPS_COMPLEX = 0x8;
constexpr uint32_t DDSCAPS_TEXTURE = 0x1000;
constexpr uint32_t DDSCAPS_MIPMAP = 0x400000;
constexpr uint32_t DDSCAPS2_CUBEMAP = 0x200;
constexpr uint32_t DDSCAPS2_CUBEMAP_ALL_FACES = 0xFC00;  // +X, -X, +Y, -Y, +Z, -Z
constexpr uint32_t DDSCAPS2_VOLUME = 0x200000;

// The DX10 header's values: BC1 to BC3 (typeless, UNORM and UNORM_SRGB each), a 2D texture, a cube map, premultiplied alpha.
constexpr uint32_t DXGI_FORMAT_BC1_TYPELESS = 70;
constexpr uint32_t DXGI_FORMAT_BC1_UNORM_SRGB = 72;
constexpr uint32_t DXGI_FORMAT_BC2_TYPELESS = 73;
constexpr uint32_t DXGI_FORMAT_BC2_UNORM_SRGB = 75;
constexpr uint32_t DXGI_FORMAT_BC3_TYPELESS = 76;
constexpr uint32_t DXGI_FORMAT_BC3_UNORM_SRGB = 78;
constexpr uint32_t DIMENSION_TEXTURE2D = 3;
constexpr uint32_t MISC_TEXTURECUBE = 0x4;
constexpr uint32_t ALPHA_MODE_MASK = 0x7;
constexpr uint32_t ALPHA_MODE_PREMULTIPLIED = 2;

// A four-character code as the file holds it.
constexpr uint32_t FourCC(const char (&code)[5])
{
    return static_cast<uint32_t>(code[0]) | static_cast<uint32_t>(code[1]) << 8 | static_cast<uint32_t>(code[2]) << 16
           | static_cast<uint32_t>(code[3]) << 24;
}

uint32_t ReadNumber(const uint8_t *bytes)
{
    return static_cast<uint32_t>(bytes[0]) | static_cast<uint32_t>(bytes[1]) << 8 | static_cast<uint32_t>(bytes[2]) << 16
           | static_cast<uint32_t>(bytes[3]) << 24;
}

void WriteNumber(uint8_t *bytes, uint32_t number)
{
    for (int byte = 0; byte < 4; byte++)
        bytes[byte] = static_cast<uint8_t>(number >> (byte * 8));
}

// --- Reading

// What the pixel format or the DX10 header says the blocks are.
struct BlockKind {
    LoadResult result = LoadResult::SUCCESS;
    CompressedFormat format = CompressedFormat::DXT1;
    bool premultipliedAlpha = false;
    bool cubeMap = false;
};

// The kind of a DX10 header's blocks: BC1 is DXT1, BC2 DXT3, BC3 DXT5.
BlockKind ReadDX10Header(const uint8_t *header)
{
    uint32_t format = ReadNumber(header + DX10_FORMAT);
    BlockKind kind;
    if (format >= DXGI_FORMAT_BC1_TYPELESS && format <= DXGI_FORMAT_BC1_UNORM_SRGB)
        kind.format = CompressedFormat::DXT1;
    else if (format >= DXGI_FORMAT_BC2_TYPELESS && format <= DXGI_FORMAT_BC2_UNORM_SRGB)
        kind.format = CompressedFormat::DXT3;
    else if (format >= DXGI_FORMAT_BC3_TYPELESS && format <= DXGI_FORMAT_BC3_UNORM_SRGB)
        kind.format = CompressedFormat::DXT5;
    else
        kind.result = LoadResult::UNSUPPORTED;
    if (ReadNumber(header + DX10_DIMENSION) != DIMENSION_TEXTURE2D || ReadNumber(header + DX10_ARRAY_SIZE) != 1)
        kind.result = LoadResult::UNSUPPORTED;
    kind.cubeMap = (ReadNumber(header + DX10_MISC_FLAGS) & MISC_TEXTURECUBE) != 0;
    kind.premultipliedAlpha = (ReadNumber(header + DX10_MISC_FLAGS2) & ALPHA_MODE_MASK) == ALPHA_MODE_PREMULTIPLIED;
    return kind;
}

// The kind of the classic pixel format's blocks, by its four-character code.
BlockKind ReadPixelFormat(const uint8_t *pixelFormat, uint32_t caps2)
{
    BlockKind kind;
    uint32_t flags = ReadNumber(pixelFormat + PIXEL_FORMAT_FLAGS);
    uint32_t code = ReadNumber(pixelFormat + PIXEL_FORMAT_FOUR_CC);
    kind.cubeMap = (caps2 & DDSCAPS2_CUBEMAP) != 0;
    if (kind.cubeMap && (caps2 & DDSCAPS2_CUBEMAP_ALL_FACES) != DDSCAPS2_CUBEMAP_ALL_FACES)
        kind.result = LoadResult::UNSUPPORTED;
    if ((flags & DDPF_FOURCC) == 0) {
        kind.result = LoadResult::UNSUPPORTED;
    } else if (code == FourCC("DXT1")) {
        kind.format = (flags & DDPF_ALPHAPIXELS) != 0 ? CompressedFormat::DXT1_WITH_ALPHA : CompressedFormat::DXT1;
    } else if (code == FourCC("DXT2") || code == FourCC("DXT3")) {
        kind.format = CompressedFormat::DXT3;
        kind.premultipliedAlpha = code == FourCC("DXT2");
    } else if (code == FourCC("DXT4") || code == FourCC("DXT5")) {
        kind.format = CompressedFormat::DXT5;
        kind.premultipliedAlpha = code == FourCC("DXT4");
    } else {
        kind.result = LoadResult::UNSUPPORTED;
    }
    return kind;
}

}  // namespace

LoadResult LoadDDSFromMemory(const void *data, size_t bytes, CompressedImage *image)
{
    const auto *file = static_cast<const uint8_t *>(data);
    if (bytes < MAGIC_BYTES + HEADER_BYTES || ReadNumber(file) != MAGIC || ReadNumber(file + MAGIC_BYTES) != HEADER_BYTES)
        return LoadResult::UNREADABLE;
    const uint8_t *header = file + MAGIC_BYTES;
    uint32_t flags = ReadNumber(header + HEADER_FLAGS);
    uint32_t caps2 = ReadNumber(header + HEADER_CAPS2);
    if ((flags & DDSD_DEPTH) != 0 || (caps2 & DDSCAPS2_VOLUME) != 0)
        return LoadResult::UNSUPPORTED;
    const uint8_t *pixelFormat = header + HEADER_PIXEL_FORMAT;
    size_t blocksStart = MAGIC_BYTES + HEADER_BYTES;
    BlockKind kind;
    if ((ReadNumber(pixelFormat + PIXEL_FORMAT_FLAGS) & DDPF_FOURCC) != 0 && ReadNumber(pixelFormat + PIXEL_FORMAT_FOUR_CC) == FourCC("DX10")) {
        if (bytes < blocksStart + DX10_HEADER_BYTES)
            return LoadResult::UNREADABLE;
        kind = ReadDX10Header(file + blocksStart);
        blocksStart += DX10_HEADER_BYTES;
    } else {
        kind = ReadPixelFormat(pixelFormat, caps2);
    }
    if (kind.result != LoadResult::SUCCESS)
        return kind.result;
    uint32_t width = ReadNumber(header + HEADER_WIDTH);
    uint32_t height = ReadNumber(header + HEADER_HEIGHT);
    uint32_t levelCount = (flags & DDSD_MIPMAPCOUNT) != 0 ? ReadNumber(header + HEADER_MIPMAP_COUNT) : 1;
    levelCount = levelCount == 0 ? 1 : levelCount;
    uint32_t faceCount = kind.cubeMap ? 6 : 1;
    if (kind.cubeMap && width != height)
        return LoadResult::UNREADABLE;
    size_t imageBytes = ImageBytes(kind.format, width, height, faceCount, levelCount);
    if (imageBytes == 0 || bytes - blocksStart < imageBytes)
        return LoadResult::UNREADABLE;
    CompressedImage loaded{width, height, kind.format, kind.premultipliedAlpha, faceCount, levelCount, {}};
    // With the memory gone the load says so; the exception would end the title (titles build without exceptions, and C
    // callers cannot take one).
    try {
        loaded.blocks.assign(file + blocksStart, file + blocksStart + imageBytes);
    } catch (const std::bad_alloc &) {
        return LoadResult::OUT_OF_MEMORY;
    }
    *image = std::move(loaded);
    return LoadResult::SUCCESS;
}

LoadResult LoadDDS(const char *path, CompressedImage *image)
{
    std::vector<uint8_t> bytes;
    LoadResult result = ReadWholeFile(path, &bytes);
    if (result != LoadResult::SUCCESS)
        return result;
    return LoadDDSFromMemory(bytes.data(), bytes.size(), image);
}

// --- Writing

namespace {

struct FileCloser {
    void operator()(FILE *file) const
    {
        fclose(file);
    }
};

// The four-character code of a format: DXT2 and DXT4 for premultiplied DXT3 and DXT5.
uint32_t FourCCOf(CompressedFormat format, bool premultipliedAlpha)
{
    switch (format) {
    case CompressedFormat::DXT1:
    case CompressedFormat::DXT1_WITH_ALPHA:
        return FourCC("DXT1");
    case CompressedFormat::DXT3:
        return premultipliedAlpha ? FourCC("DXT2") : FourCC("DXT3");
    case CompressedFormat::DXT5:
        return premultipliedAlpha ? FourCC("DXT4") : FourCC("DXT5");
    }
    return FourCC("DXT1");
}

}  // namespace

bool SaveDDS(const CompressedImageView &image, const char *path)
{
    size_t imageBytes = ImageBytes(image.format, image.width, image.height, image.faceCount, image.levelCount);
    bool cubeMap = image.faceCount == 6;
    if (imageBytes == 0 || image.bytes < imageBytes || (image.faceCount != 1 && !cubeMap) || (cubeMap && image.width != image.height))
        return false;
    std::array<uint8_t, MAGIC_BYTES + HEADER_BYTES> start{};
    uint8_t *header = start.data() + MAGIC_BYTES;
    WriteNumber(start.data(), MAGIC);
    WriteNumber(header, HEADER_BYTES);
    bool mipmapped = image.levelCount > 1;
    WriteNumber(header + HEADER_FLAGS, DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_LINEARSIZE | (mipmapped ? DDSD_MIPMAPCOUNT : 0));
    WriteNumber(header + HEADER_HEIGHT, image.height);
    WriteNumber(header + HEADER_WIDTH, image.width);
    WriteNumber(header + HEADER_LINEAR_SIZE, static_cast<uint32_t>(LevelBytes(image.format, image.width, image.height)));
    WriteNumber(header + HEADER_MIPMAP_COUNT, image.levelCount);
    uint8_t *pixelFormat = header + HEADER_PIXEL_FORMAT;
    WriteNumber(pixelFormat, PIXEL_FORMAT_BYTES);
    WriteNumber(pixelFormat + PIXEL_FORMAT_FLAGS, DDPF_FOURCC | (image.format == CompressedFormat::DXT1_WITH_ALPHA ? DDPF_ALPHAPIXELS : 0));
    WriteNumber(pixelFormat + PIXEL_FORMAT_FOUR_CC, FourCCOf(image.format, image.premultipliedAlpha));
    WriteNumber(header + HEADER_CAPS, DDSCAPS_TEXTURE | (mipmapped || cubeMap ? DDSCAPS_COMPLEX : 0) | (mipmapped ? DDSCAPS_MIPMAP : 0));
    WriteNumber(header + HEADER_CAPS2, cubeMap ? DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALL_FACES : 0);
    std::unique_ptr<FILE, FileCloser> file(fopen(path, "wb"));
    if (file == nullptr)
        return false;
    if (fwrite(start.data(), 1, start.size(), file.get()) != start.size() || fwrite(image.blocks, 1, imageBytes, file.get()) != imageBytes)
        return false;
    return fclose(file.release()) == 0;
}

bool SaveDDS(const CompressedImage &image, const char *path)
{
    return SaveDDS(ViewOf(image), path);
}

}  // namespace xodk::graphics::image
