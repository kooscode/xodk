// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Compressed images on the build machine (src/graphics/image): Compress lays every face's mipmap levels out as S3TC and
// DDS do, averages each level from the one above and keeps the colours and alpha a decoder reads back; DDS files written
// by SaveDDS load back the same, and hand-made headers (DXT1 to DXT5, DX10's BC1 to BC3, cube maps, premultiplied alpha,
// volumes, uncompressed and truncated files) load or fail as image.hpp says; tools/texture_compressor writes what
// Compress makes; with the memory gone, the loads and the compression answer OUT_OF_MEMORY or false instead of throwing
// (titles build without exceptions, and C callers cannot take one). The DXT decoder here follows the
// EXT_texture_compression_s3tc specification. Each check prints
// "image_host: PASS name" or "image_host: FAIL name" with what it got; the exit status is the number of failures.
//     image_host TEXTURE_COMPRESSOR

#include "graphics/image/image_private.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <new>
#include <string>
#include <unistd.h>
#include <vector>

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

using namespace xodk::graphics;

// While true, every allocation of more than LARGE_ALLOCATION bytes fails as when a console's memory is gone.
bool failingLargeAllocations = false;
constexpr size_t LARGE_ALLOCATION = 64 * 1024;

void *operator new(size_t bytes)
{
    if (failingLargeAllocations && bytes > LARGE_ALLOCATION)
        throw std::bad_alloc();
    void *memory = std::malloc(bytes == 0 ? 1 : bytes);
    if (memory == nullptr)
        throw std::bad_alloc();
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

int failures = 0;
// A folder of this run's own for the files the checks write.
std::filesystem::path folder;

// Where a command line sends output nobody reads.
#ifdef _WIN32
const char *const NULL_DEVICE = "NUL";
#else
const char *const NULL_DEVICE = "/dev/null";
#endif

void Check(const std::string &name, bool passed, const std::string &detail = "")
{
    if (passed) {
        std::printf("image_host: PASS %s\n", name.c_str());
        return;
    }
    failures++;
    std::printf("image_host: FAIL %s %s\n", name.c_str(), detail.c_str());
}

// --- A DXT decoder (EXT_texture_compression_s3tc)

using Texel = std::array<int, 4>;  // red, green, blue, alpha

Texel Expand565(uint16_t color)
{
    int red = (color >> 11) & 0x1F;
    int green = (color >> 5) & 0x3F;
    int blue = color & 0x1F;
    return {(red << 3) | (red >> 2), (green << 2) | (green >> 4), (blue << 3) | (blue >> 2), 255};
}

// A colour block's 16 texels; with oneBitAlpha a DXT1 block's index 3 in the three-colour mode is transparent black.
std::array<Texel, 16> DecodeColorBlock(const uint8_t *block, bool dxt1, bool oneBitAlpha)
{
    uint16_t first = static_cast<uint16_t>(block[0] | block[1] << 8);
    uint16_t second = static_cast<uint16_t>(block[2] | block[3] << 8);
    Texel c0 = Expand565(first);
    Texel c1 = Expand565(second);
    std::array<Texel, 4> palette;
    palette[0] = c0;
    palette[1] = c1;
    if (!dxt1 || first > second) {
        for (int channel = 0; channel < 3; channel++) {
            palette[2][channel] = (2 * c0[channel] + c1[channel]) / 3;
            palette[3][channel] = (c0[channel] + 2 * c1[channel]) / 3;
        }
        palette[2][3] = 255;
        palette[3][3] = 255;
    } else {
        for (int channel = 0; channel < 3; channel++)
            palette[2][channel] = (c0[channel] + c1[channel]) / 2;
        palette[2][3] = 255;
        palette[3] = {0, 0, 0, oneBitAlpha ? 0 : 255};
    }
    uint32_t indices = static_cast<uint32_t>(block[4] | block[5] << 8 | block[6] << 16) | static_cast<uint32_t>(block[7]) << 24;
    std::array<Texel, 16> texels;
    for (int texel = 0; texel < 16; texel++)
        texels[texel] = palette[(indices >> (texel * 2)) & 3];
    return texels;
}

std::array<int, 16> DecodeInterpolatedAlpha(const uint8_t *block)
{
    int a0 = block[0];
    int a1 = block[1];
    std::array<int, 8> palette = {a0, a1};
    if (a0 > a1) {
        for (int index = 2; index < 8; index++)
            palette[index] = ((8 - index) * a0 + (index - 1) * a1) / 7;
    } else {
        for (int index = 2; index < 6; index++)
            palette[index] = ((6 - index) * a0 + (index - 1) * a1) / 5;
        palette[6] = 0;
        palette[7] = 255;
    }
    uint64_t indices = 0;
    for (int byte = 0; byte < 6; byte++)
        indices |= static_cast<uint64_t>(block[2 + byte]) << (byte * 8);
    std::array<int, 16> alpha;
    for (int texel = 0; texel < 16; texel++)
        alpha[texel] = palette[(indices >> (texel * 3)) & 7];
    return alpha;
}

// A level decoded into width x height texels.
std::vector<Texel> DecodeLevel(const image::CompressedLevel &level, image::CompressedFormat format)
{
    std::vector<Texel> texels(static_cast<size_t>(level.width) * level.height);
    uint32_t blockBytes = image::BytesPerBlock(format);
    const uint8_t *block = level.blocks;
    for (uint32_t blockY = 0; blockY < level.height; blockY += 4) {
        for (uint32_t blockX = 0; blockX < level.width; blockX += 4) {
            std::array<Texel, 16> decoded;
            if (format == image::CompressedFormat::DXT1 || format == image::CompressedFormat::DXT1_WITH_ALPHA) {
                decoded = DecodeColorBlock(block, true, format == image::CompressedFormat::DXT1_WITH_ALPHA);
            } else {
                decoded = DecodeColorBlock(block + 8, false, false);
                std::array<int, 16> alpha;
                if (format == image::CompressedFormat::DXT3) {
                    for (int texel = 0; texel < 16; texel++)
                        alpha[texel] = ((block[texel / 2] >> ((texel % 2) * 4)) & 0xF) * 17;
                } else {
                    alpha = DecodeInterpolatedAlpha(block);
                }
                for (int texel = 0; texel < 16; texel++)
                    decoded[texel][3] = alpha[texel];
            }
            for (uint32_t row = 0; row < 4; row++) {
                for (uint32_t column = 0; column < 4; column++) {
                    if (blockX + column < level.width && blockY + row < level.height)
                        texels[(blockY + row) * level.width + blockX + column] = decoded[row * 4 + column];
                }
            }
            block += blockBytes;
        }
    }
    return texels;
}

Texel ToTexel(uint32_t pixel)
{
    return {static_cast<int>((pixel >> 16) & 0xFF), static_cast<int>((pixel >> 8) & 0xFF), static_cast<int>(pixel & 0xFF), static_cast<int>(pixel >> 24)};
}

// The mean absolute difference of the colour channels (of opaque source texels only when skipTransparent), and of alpha.
std::array<double, 2> MeanErrors(const std::vector<Texel> &decoded, const std::vector<uint32_t> &pixels, bool skipTransparent)
{
    double color = 0;
    double alpha = 0;
    for (size_t texel = 0; texel < pixels.size(); texel++) {
        Texel source = ToTexel(pixels[texel]);
        alpha += std::abs(decoded[texel][3] - source[3]);
        if (skipTransparent && source[3] < 128)
            continue;
        for (int channel = 0; channel < 3; channel++)
            color += std::abs(decoded[texel][channel] - source[channel]) / 3.0;
    }
    return {color / static_cast<double>(pixels.size()), alpha / static_cast<double>(pixels.size())};
}

// --- Pictures

uint32_t Pixel(uint32_t alpha, uint32_t red, uint32_t green, uint32_t blue)
{
    return alpha << 24 | red << 16 | green << 8 | blue;
}

// Smooth gradients with a disc, alpha as given per pixel.
image::Image MakePicture(uint32_t width, uint32_t height, uint32_t (*alphaAt)(uint32_t x, uint32_t y, uint32_t width, uint32_t height))
{
    image::Image picture{width, height, {}};
    for (uint32_t y = 0; y < height; y++) {
        for (uint32_t x = 0; x < width; x++) {
            uint32_t red = x * 255 / (width - 1);
            uint32_t green = y * 255 / (height - 1);
            int dx = static_cast<int>(x) - static_cast<int>(width / 2);
            int dy = static_cast<int>(y) - static_cast<int>(height / 2);
            uint32_t blue = dx * dx + dy * dy < static_cast<int>(width * width / 16) ? 220 : 40;
            picture.pixels.push_back(Pixel(alphaAt(x, y, width, height), red, green, blue));
        }
    }
    return picture;
}

uint32_t OpaqueAlpha(uint32_t, uint32_t, uint32_t, uint32_t)
{
    return 255;
}

uint32_t CutOutAlpha(uint32_t x, uint32_t, uint32_t width, uint32_t)
{
    return x < width / 2 ? 0 : 255;
}

uint32_t SmoothAlpha(uint32_t x, uint32_t, uint32_t width, uint32_t)
{
    return x * 255 / (width - 1);
}

// --- Checks

void CheckLayout()
{
    image::Image picture = MakePicture(8, 4, OpaqueAlpha);
    image::CompressedImage compressed;
    bool done = image::Compress(picture, image::CompressedFormat::DXT1, image::Mipmaps::ALL, image::CompressionQuality::FAST, &compressed);
    // Levels 8 x 4, 4 x 2, 2 x 1, 1 x 1: 2 blocks, then 1 each, 8 bytes a block.
    Check("an 8 x 4 DXT1 image has 4 levels in 40 bytes", done && compressed.levelCount == 4 && compressed.blocks.size() == 40,
          std::to_string(compressed.levelCount) + " levels, " + std::to_string(compressed.blocks.size()) + " bytes");
    image::CompressedLevel third = image::FindLevel(compressed, 0, 2);
    Check("level 2 is 2 x 1 at byte 24", third.width == 2 && third.height == 1 && third.blocks == compressed.blocks.data() + 24 && third.bytes == 8);
    Check("there is no level 4 and no face 1", image::FindLevel(compressed, 0, 4).blocks == nullptr && image::FindLevel(compressed, 1, 0).blocks == nullptr);
    done = image::Compress(picture, image::CompressedFormat::DXT5, image::Mipmaps::NONE, image::CompressionQuality::FAST, &compressed);
    Check("without mipmaps one level of 16-byte blocks", done && compressed.levelCount == 1 && compressed.blocks.size() == 32);
    Check("an empty picture does not compress",
          !image::Compress(image::Image{}, image::CompressedFormat::DXT1, image::Mipmaps::ALL, image::CompressionQuality::FAST, &compressed));
    std::array<image::Image, 6> faces;
    faces.fill(MakePicture(16, 16, OpaqueAlpha));
    done = image::CompressCubeMap(faces, image::CompressedFormat::DXT1, image::Mipmaps::ALL, image::CompressionQuality::FAST, &compressed);
    // Each face: 16 x 16 (16 blocks), 8 x 8 (4), 4 x 4, 2 x 2, 1 x 1 (1 each): 23 blocks.
    Check("a 16 x 16 cube map has 6 faces of 5 levels",
          done && compressed.faceCount == 6 && compressed.levelCount == 5 && compressed.blocks.size() == 6 * 23 * 8);
    Check("face 3 starts at its share of the blocks", image::FindLevel(compressed, 3, 0).blocks == compressed.blocks.data() + 3 * 23 * 8);
    faces[2] = MakePicture(8, 8, OpaqueAlpha);
    Check("a cube map's faces must be of one size",
          !image::CompressCubeMap(faces, image::CompressedFormat::DXT1, image::Mipmaps::ALL, image::CompressionQuality::FAST, &compressed));
}

void CheckFormatChoice()
{
    Check("an opaque picture needs DXT1", image::ChooseCompressedFormat(MakePicture(8, 8, OpaqueAlpha)) == image::CompressedFormat::DXT1);
    Check("a cut-out needs DXT1 with alpha", image::ChooseCompressedFormat(MakePicture(8, 8, CutOutAlpha)) == image::CompressedFormat::DXT1_WITH_ALPHA);
    Check("smooth alpha needs DXT5", image::ChooseCompressedFormat(MakePicture(8, 8, SmoothAlpha)) == image::CompressedFormat::DXT5);
}

void CheckQuality()
{
    struct Case {
        const char *name;
        image::CompressedFormat format;
        uint32_t (*alpha)(uint32_t, uint32_t, uint32_t, uint32_t);
        double colorLimit;
        double alphaLimit;
    };
    // Gradients cost DXT a few levels of each channel; 4-bit alpha up to 8, interpolated alpha about 1.
    std::array<Case, 4> cases = {{
        {"DXT1", image::CompressedFormat::DXT1, OpaqueAlpha, 4.0, 0.0},
        {"DXT1 with alpha", image::CompressedFormat::DXT1_WITH_ALPHA, CutOutAlpha, 4.0, 0.0},
        {"DXT3", image::CompressedFormat::DXT3, SmoothAlpha, 4.0, 5.0},
        {"DXT5", image::CompressedFormat::DXT5, SmoothAlpha, 4.0, 2.0},
    }};
    for (const Case &test : cases) {
        image::Image picture = MakePicture(64, 64, test.alpha);
        for (image::CompressionQuality quality : {image::CompressionQuality::FAST, image::CompressionQuality::BEST}) {
            image::CompressedImage compressed;
            bool done = image::Compress(picture, test.format, image::Mipmaps::NONE, quality, &compressed);
            std::array<double, 2> errors = MeanErrors(DecodeLevel(image::FindLevel(compressed, 0, 0), test.format), picture.pixels,
                                                      test.format == image::CompressedFormat::DXT1_WITH_ALPHA);
            char detail[96];
            std::snprintf(detail, sizeof(detail), "colour %.2f, alpha %.2f", errors[0], errors[1]);
            std::string name = std::string(test.name) + (quality == image::CompressionQuality::BEST ? " (best)" : " (fast)") + " decodes close to the picture";
            Check(name, done && errors[0] <= test.colorLimit && errors[1] <= test.alphaLimit, detail);
        }
    }
}

void CheckMipmapAverages()
{
    // 2 x 2 squares of black and white average to mid grey in level 1; a half-transparent level 1 of a cut-out.
    image::Image checker{8, 8, {}};
    for (uint32_t y = 0; y < 8; y++) {
        for (uint32_t x = 0; x < 8; x++)
            checker.pixels.push_back((x + y) % 2 == 0 ? Pixel(255, 255, 255, 255) : Pixel(255, 0, 0, 0));
    }
    image::CompressedImage compressed;
    bool done = image::Compress(checker, image::CompressedFormat::DXT5, image::Mipmaps::ALL, image::CompressionQuality::BEST, &compressed);
    bool grey = done;
    for (uint32_t level = 1; level < compressed.levelCount && grey; level++) {
        for (const Texel &texel : DecodeLevel(image::FindLevel(compressed, 0, level), compressed.format))
            grey = grey && std::abs(texel[0] - 128) <= 4 && std::abs(texel[1] - 128) <= 4 && texel[3] == 255;
    }
    Check("a checkerboard's smaller levels are grey", grey);
}

std::vector<uint8_t> ReadFile(const std::filesystem::path &path)
{
    std::ifstream file(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(file), {});
}

bool SameImage(const image::CompressedImage &first, const image::CompressedImage &second)
{
    return first.width == second.width && first.height == second.height && first.format == second.format
           && first.premultipliedAlpha == second.premultipliedAlpha && first.faceCount == second.faceCount && first.levelCount == second.levelCount
           && first.blocks == second.blocks;
}

void CheckRoundTrips()
{
    std::array<image::CompressedFormat, 4> formats = {image::CompressedFormat::DXT1, image::CompressedFormat::DXT1_WITH_ALPHA,
                                                      image::CompressedFormat::DXT3, image::CompressedFormat::DXT5};
    for (image::CompressedFormat format : formats) {
        for (bool premultiplied : {false, true}) {
            if (premultiplied && (format == image::CompressedFormat::DXT1 || format == image::CompressedFormat::DXT1_WITH_ALPHA))
                continue;
            image::CompressedImage written;
            bool done = image::Compress(MakePicture(32, 16, SmoothAlpha), format, image::Mipmaps::ALL, image::CompressionQuality::FAST, &written);
            written.premultipliedAlpha = premultiplied;
            std::filesystem::path path = folder / "round_trip.dds";
            image::CompressedImage read;
            done = done && image::SaveDDS(written, path.string().c_str()) && image::LoadDDS(path.string().c_str(), &read) == image::LoadResult::SUCCESS;
            std::string name = "DDS round trip of format " + std::to_string(static_cast<int>(format)) + (premultiplied ? " premultiplied" : "");
            Check(name, done && SameImage(written, read));
            std::vector<uint8_t> bytes = ReadFile(path);
            static constexpr std::array<const char *, 4> CODES = {"DXT1", "DXT1", "DXT3", "DXT5"};
            static constexpr std::array<const char *, 4> PREMULTIPLIED_CODES = {"DXT1", "DXT1", "DXT2", "DXT4"};
            const char *code = (premultiplied ? PREMULTIPLIED_CODES : CODES)[static_cast<size_t>(format)];
            Check(std::string("the file names its blocks ") + code, bytes.size() > 88 && std::string(bytes.begin() + 84, bytes.begin() + 88) == code);
        }
    }
    std::array<image::Image, 6> faces;
    for (size_t face = 0; face < faces.size(); face++)
        faces[face] = MakePicture(8, 8, face % 2 == 0 ? OpaqueAlpha : CutOutAlpha);
    image::CompressedImage cube;
    image::CompressedImage read;
    std::filesystem::path path = folder / "cube.dds";
    bool done = image::CompressCubeMap(faces, image::CompressedFormat::DXT5, image::Mipmaps::ALL, image::CompressionQuality::FAST, &cube)
                && image::SaveDDS(cube, path.string().c_str()) && image::LoadDDS(path.string().c_str(), &read) == image::LoadResult::SUCCESS;
    Check("a cube map's DDS round trip", done && SameImage(cube, read));
    Check("a missing file cannot be opened", image::LoadDDS((folder / "missing.dds").string().c_str(), &read) == image::LoadResult::CANNOT_OPEN);
}

// --- Hand-made headers

// A DDS file: header fields as given, then bytes of blocks.
struct HeaderFields {
    uint32_t flags = 0x1 | 0x2 | 0x4 | 0x1000;
    uint32_t width = 8;
    uint32_t height = 8;
    uint32_t mipmapCount = 0;
    uint32_t pixelFormatFlags = 0x4;
    const char *fourCC = "DXT1";
    uint32_t caps2 = 0;
    bool dx10 = false;
    uint32_t dxgiFormat = 71;
    uint32_t dimension = 3;
    uint32_t miscFlags = 0;
    uint32_t arraySize = 1;
    uint32_t miscFlags2 = 0;
    size_t blockBytes = 32;
};

void Put(std::vector<uint8_t> &file, size_t offset, uint32_t number)
{
    for (int byte = 0; byte < 4; byte++)
        file[offset + byte] = static_cast<uint8_t>(number >> (byte * 8));
}

std::vector<uint8_t> MakeFile(const HeaderFields &fields)
{
    std::vector<uint8_t> file(128 + (fields.dx10 ? 20 : 0) + fields.blockBytes, 0);
    std::copy_n("DDS ", 4, file.begin());
    Put(file, 4, 124);
    Put(file, 8, fields.flags);
    Put(file, 12, fields.height);
    Put(file, 16, fields.width);
    Put(file, 28, fields.mipmapCount);
    Put(file, 76, 32);
    Put(file, 80, fields.pixelFormatFlags);
    std::copy_n(fields.dx10 ? "DX10" : fields.fourCC, 4, file.begin() + 84);
    Put(file, 112, fields.caps2);
    if (fields.dx10) {
        Put(file, 128, fields.dxgiFormat);
        Put(file, 132, fields.dimension);
        Put(file, 136, fields.miscFlags);
        Put(file, 140, fields.arraySize);
        Put(file, 144, fields.miscFlags2);
    }
    for (size_t byte = 0; byte < fields.blockBytes; byte++)
        file[file.size() - fields.blockBytes + byte] = static_cast<uint8_t>(byte);
    return file;
}

image::LoadResult LoadFile(const HeaderFields &fields, image::CompressedImage *image)
{
    std::vector<uint8_t> file = MakeFile(fields);
    return image::LoadDDSFromMemory(file.data(), file.size(), image);
}

void CheckHeaders()
{
    image::CompressedImage image;
    HeaderFields plain;
    Check("a DXT1 file without a mipmap count has one level",
          LoadFile(plain, &image) == image::LoadResult::SUCCESS && image.levelCount == 1 && image.format == image::CompressedFormat::DXT1
              && image.blocks.size() == 32 && image.blocks[5] == 5);
    HeaderFields alpha;
    alpha.pixelFormatFlags = 0x4 | 0x1;
    Check("DXT1 with alpha pixels is DXT1 with alpha",
          LoadFile(alpha, &image) == image::LoadResult::SUCCESS && image.format == image::CompressedFormat::DXT1_WITH_ALPHA);
    HeaderFields premultiplied;
    premultiplied.fourCC = "DXT4";
    premultiplied.blockBytes = 64;
    Check("DXT4 is premultiplied DXT5",
          LoadFile(premultiplied, &image) == image::LoadResult::SUCCESS && image.format == image::CompressedFormat::DXT5 && image.premultipliedAlpha);
    HeaderFields mipmapped;
    mipmapped.flags |= 0x20000;
    mipmapped.mipmapCount = 4;
    mipmapped.blockBytes = 32 + 8 + 8 + 8;
    Check("a mipmapped file has its levels", LoadFile(mipmapped, &image) == image::LoadResult::SUCCESS && image.levelCount == 4);
    mipmapped.mipmapCount = 5;
    mipmapped.blockBytes = 32 + 8 * 4;
    Check("more levels than an 8 x 8 image has are unreadable", LoadFile(mipmapped, &image) == image::LoadResult::UNREADABLE);
    HeaderFields truncated;
    truncated.blockBytes = 31;
    Check("a truncated file is unreadable", LoadFile(truncated, &image) == image::LoadResult::UNREADABLE);
    HeaderFields cube;
    cube.caps2 = 0x200 | 0xFC00;
    cube.blockBytes = 6 * 32;
    Check("a cube map with all six faces", LoadFile(cube, &image) == image::LoadResult::SUCCESS && image.faceCount == 6);
    cube.caps2 = 0x200 | 0x0C00;
    Check("a cube map with some faces is unsupported", LoadFile(cube, &image) == image::LoadResult::UNSUPPORTED);
    HeaderFields volume;
    volume.flags |= 0x800000;
    Check("a volume is unsupported", LoadFile(volume, &image) == image::LoadResult::UNSUPPORTED);
    HeaderFields uncompressed;
    uncompressed.pixelFormatFlags = 0x40;
    Check("uncompressed pixels are unsupported", LoadFile(uncompressed, &image) == image::LoadResult::UNSUPPORTED);
    HeaderFields other;
    other.fourCC = "ATI2";
    Check("another four-character code is unsupported", LoadFile(other, &image) == image::LoadResult::UNSUPPORTED);
    HeaderFields bc3;
    bc3.dx10 = true;
    bc3.dxgiFormat = 78;
    bc3.miscFlags2 = 2;
    bc3.blockBytes = 64;
    Check("DX10 BC3 (sRGB) premultiplied is premultiplied DXT5",
          LoadFile(bc3, &image) == image::LoadResult::SUCCESS && image.format == image::CompressedFormat::DXT5 && image.premultipliedAlpha);
    HeaderFields bc1Cube;
    bc1Cube.dx10 = true;
    bc1Cube.miscFlags = 0x4;
    bc1Cube.blockBytes = 6 * 32;
    Check("a DX10 BC1 cube map",
          LoadFile(bc1Cube, &image) == image::LoadResult::SUCCESS && image.faceCount == 6 && image.format == image::CompressedFormat::DXT1);
    HeaderFields array;
    array.dx10 = true;
    array.arraySize = 2;
    Check("a DX10 texture array is unsupported", LoadFile(array, &image) == image::LoadResult::UNSUPPORTED);
    HeaderFields bc7;
    bc7.dx10 = true;
    bc7.dxgiFormat = 98;
    Check("DX10 BC7 is unsupported", LoadFile(bc7, &image) == image::LoadResult::UNSUPPORTED);
    std::vector<uint8_t> notDDS(200, 0);
    Check("another file is unreadable", image::LoadDDSFromMemory(notDDS.data(), notDDS.size(), &image) == image::LoadResult::UNREADABLE);
}

// --- The tool

void CheckTool(const char *compressor)
{
    image::Image picture = MakePicture(64, 32, SmoothAlpha);
    std::vector<uint8_t> rgba;
    for (uint32_t pixel : picture.pixels) {
        Texel texel = ToTexel(pixel);
        for (int channel : texel)
            rgba.push_back(static_cast<uint8_t>(channel));
    }
    std::filesystem::path png = folder / "picture.png";
    std::filesystem::path dds = folder / "picture.dds";
    bool written = stbi_write_png(png.string().c_str(), 64, 32, 4, rgba.data(), 64 * 4) != 0;
    // The program's path as the system's command interpreter takes it (backslashes on Windows).
    std::string program = std::filesystem::path(compressor).make_preferred().string();
    std::string command = program + " " + png.string() + " " + dds.string() + " >" + NULL_DEVICE;
    image::CompressedImage fromTool;
    image::CompressedImage direct;
    bool done = written && std::system(command.c_str()) == 0 && image::LoadDDS(dds.string().c_str(), &fromTool) == image::LoadResult::SUCCESS
                && image::Compress(picture, image::CompressedFormat::DXT5, image::Mipmaps::ALL, image::CompressionQuality::BEST, &direct);
    Check("texture_compressor writes Compress's best DXT5 of a picture with smooth alpha", done && SameImage(fromTool, direct));
    std::filesystem::path odd = folder / "odd.png";
    written = stbi_write_png(odd.string().c_str(), 6, 4, 4, rgba.data(), 6 * 4) != 0;
    command = program + " " + odd.string() + " " + (folder / "odd.dds").string() + " 2>" + NULL_DEVICE;
    Check("texture_compressor refuses sides that are not powers of two", written && std::system(command.c_str()) != 0);
}

}  // namespace

// With large allocations failing: a DDS file and its bytes of 128 KB of blocks, and a 256 x 256 picture to compress.
void CheckOutOfMemory()
{
    image::CompressedImage written;
    bool made = image::Compress(MakePicture(512, 512, OpaqueAlpha), image::CompressedFormat::DXT1, image::Mipmaps::NONE,
                                image::CompressionQuality::FAST, &written);
    std::filesystem::path path = folder / "large.dds";
    made = made && image::SaveDDS(written, path.string().c_str());
    std::ifstream file(path, std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    image::Image picture = MakePicture(256, 256, OpaqueAlpha);
    image::CompressedImage loaded;
    image::CompressedImage compressed;
    failingLargeAllocations = true;
    image::LoadResult fromMemory = image::LoadDDSFromMemory(bytes.data(), bytes.size(), &loaded);
    image::LoadResult fromFile = image::LoadDDS(path.string().c_str(), &loaded);
    bool compressedAnyway = image::Compress(picture, image::CompressedFormat::DXT1, image::Mipmaps::ALL, image::CompressionQuality::FAST, &compressed);
    failingLargeAllocations = false;
    Check("out of memory: a DDS file's bytes load as OUT_OF_MEMORY", made && fromMemory == image::LoadResult::OUT_OF_MEMORY);
    Check("out of memory: a DDS file loads as OUT_OF_MEMORY", made && fromFile == image::LoadResult::OUT_OF_MEMORY);
    Check("out of memory: compression fails without throwing", !compressedAnyway);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: image_host TEXTURE_COMPRESSOR\n");
        return 1;
    }
    folder = std::filesystem::temp_directory_path() / ("image_host_" + std::to_string(getpid()));
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    CheckLayout();
    CheckFormatChoice();
    CheckQuality();
    CheckMipmapAverages();
    CheckRoundTrips();
    CheckHeaders();
    CheckTool(argv[1]);
    CheckOutOfMemory();
    std::filesystem::remove_all(folder);
    std::printf("image_host: %d failure%s\n", failures, failures == 1 ? "" : "s");
    return failures;
}
