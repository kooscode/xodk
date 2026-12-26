// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Texture images (texture/textures.h): their storage in GPU memory, texels
// written from client memory (swizzled with gpu::SwizzleSubBox, a copy where the pixels have the storage's layout
// already, converted through RGBA bytes otherwise), compressed blocks (given, or compressed from pixels with
// texture/compression.cpp), copies from the colour buffer, mipmap generation (a box filter on the CPU), reading back,
// and palettes.
//
// Memory the GPU may still read is not written over: a texture with one level whose whole image is replaced gets new
// memory (the old is freed once the GPU is done with it); otherwise the write waits for the GPU.

#include "engines/opengl/texture/textures.h"

#include "engines/opengl/framebuffer/framebuffers.h"
#include "engines/opengl/state/resources.h"
#include <algorithm>
#include <cstring>
#include <xodk/graphics/swizzle.hpp>

namespace xodk::graphics::gl {

namespace {

// Linear rows are 64 bytes apart at least; cube map faces start 128 bytes apart, as every texture does (the NV2A
// requires both).
constexpr uint32_t PITCH_ALIGNMENT = 64;
constexpr size_t FACE_ALIGNMENT = 128;
constexpr size_t TEXTURE_ALIGNMENT = 128;

// --- Sizes

bool IsPowerOfTwo(uint32_t value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

uint32_t Log2(uint32_t value)
{
    return 31u - static_cast<uint32_t>(__builtin_clz(value));
}

uint32_t LevelSide(uint32_t side, uint32_t level)
{
    return std::max(side >> level, 1u);
}

// A level's size in a storage.
struct LevelSize {
    uint32_t width;
    uint32_t height;
    uint32_t depth;
};

LevelSize SizeOfLevel(const TextureStorage &storage, uint32_t level)
{
    return LevelSize{LevelSide(storage.width, level), LevelSide(storage.height, level), LevelSide(storage.depth, level)};
}

size_t LevelBytes(const TextureStorage &storage, uint32_t level)
{
    LevelSize size = SizeOfLevel(storage, level);
    if (IsCompressed(storage.format))
        return size_t{(size.width + 3) / 4} * ((size.height + 3) / 4) * size.depth * BytesPerBlock(storage.format);
    if (!storage.swizzled)
        return size_t{storage.pitch} * size.height;
    return size_t{size.width} * size.height * size.depth * BytesPerTexel(storage.format);
}

// Sets the level offsets, face stride and size of a storage whose format, size and level count are set.
void LayOut(TextureStorage &storage)
{
    size_t offset = 0;
    for (uint32_t level = 0; level < storage.levelCount; level++) {
        storage.levelOffsets[level] = offset;
        offset += LevelBytes(storage, level);
    }
    storage.faceBytes = storage.faces > 1 ? (offset + FACE_ALIGNMENT - 1) & ~(FACE_ALIGNMENT - 1) : offset;
    storage.bytes = storage.faceBytes * storage.faces;
}

uint8_t *LevelMemory(const TextureStorage &storage, int face, uint32_t level)
{
    return storage.memory + storage.faceBytes * static_cast<size_t>(face) + storage.levelOffsets[level];
}

bool IsMipmapFilter(GLenum filter)
{
    return filter != GL_NEAREST && filter != GL_LINEAR;
}

// Whether a texture of target, level-0 size and storage is kept linearly: rectangle textures, 1D and 2D ones whose sides
// are not powers of two, and 1D and 2D depth textures (the NV2A's linear depth formats are the ones its shadow compare is
// known to sample: nxdk_pgraph_tests' shadow comparator tests use them; xemu has no swizzled ones).
bool IsStoredLinearly(GLenum target, uint32_t width, uint32_t height, Storage storage)
{
    if (target == GL_TEXTURE_RECTANGLE_ARB)
        return true;
    if (target != GL_TEXTURE_2D && target != GL_TEXTURE_1D)
        return false;
    return !IsPowerOfTwo(width) || !IsPowerOfTwo(height) || IsDepthStorage(storage);
}

// --- Storage

// Replaces the texture's storage with replacement; the old memory is freed once the GPU is done with it.
void ReplaceStorage(Context &context, TextureObject &texture, const TextureStorage &replacement)
{
    if (texture.storage.borrowed)
        ForgetBackBufferTexture(context, texture);
    else
        FreeAfterUse(context, texture.use, texture.storage.memory);
    texture.use = GpuUse{};
    texture.storage = replacement;
    TextureImagesChanged();
    // A framebuffer object drawing into the texture draws into the new memory.
    TextureStorageChanged(context, texture);
}

// New storage like the texture's (same layout), for an image that replaces all of it while the GPU may still read it.
bool RenewStorage(Context &context, TextureObject &texture)
{
    TextureStorage replacement = texture.storage;
    replacement.memory = static_cast<uint8_t *>(gpu::AllocateMemory(replacement.bytes, TEXTURE_ALIGNMENT));
    if (replacement.memory == nullptr)
        return false;
    ReplaceStorage(context, texture, replacement);
    return true;
}

// Before texels of region are written: waits for the GPU while it may read the texture, unless the write replaces a
// one-level texture's whole image (which then gets new memory).
void PrepareForWrite(Context &context, TextureObject &texture, const ImageRegion &region)
{
    if (!IsInUse(context, texture.use))
        return;
    const TextureStorage &storage = texture.storage;
    LevelSize size = SizeOfLevel(storage, 0);
    bool whole = storage.levelCount == 1 && storage.faces == 1 && region.x == 0 && region.y == 0 && region.z == 0
                 && static_cast<uint32_t>(region.width) == size.width && static_cast<uint32_t>(region.height) == size.height
                 && static_cast<uint32_t>(region.depth) == size.depth;
    if (whole && RenewStorage(context, texture))
        return;
    WaitUntilUnused(context, texture.use);
}

// --- Writing texels

// A box of texels in the storage's layout in CPU memory: rows rowBytes apart, slices sliceBytes apart.
struct TexelView {
    const uint8_t *texels;
    size_t rowBytes;
    size_t sliceBytes;
};

// Writes a box of texels into region.
void StoreTexels(TextureObject &texture, const ImageRegion &region, const TexelView &view)
{
    TextureStorage &storage = texture.storage;
    uint8_t *level = LevelMemory(storage, region.face, static_cast<uint32_t>(region.level));
    uint32_t texelBytes = BytesPerTexel(storage.format);
    if (!storage.swizzled) {
        for (GLsizei row = 0; row < region.height; row++) {
            uint8_t *to = level + static_cast<size_t>(region.y + row) * storage.pitch + static_cast<size_t>(region.x) * texelBytes;
            std::memcpy(to, view.texels + static_cast<size_t>(row) * view.rowBytes, static_cast<size_t>(region.width) * texelBytes);
        }
        return;
    }
    LevelSize size = SizeOfLevel(storage, static_cast<uint32_t>(region.level));
    gpu::SwizzledBox box{static_cast<unsigned>(region.x),     static_cast<unsigned>(region.y),      static_cast<unsigned>(region.z),
                         static_cast<unsigned>(region.width), static_cast<unsigned>(region.height), static_cast<unsigned>(region.depth)};
    gpu::SwizzleSubBox(view.texels, static_cast<unsigned>(view.rowBytes), static_cast<unsigned>(view.sliceBytes), box, level, size.width, size.height,
                       size.depth, texelBytes);
}

// Reads a whole level of a face into texels (tight rows and slices).
std::vector<uint8_t> LoadLevel(const TextureObject &texture, int face, uint32_t level)
{
    const TextureStorage &storage = texture.storage;
    LevelSize size = SizeOfLevel(storage, level);
    uint32_t texelBytes = BytesPerTexel(storage.format);
    std::vector<uint8_t> texels(size_t{size.width} * size.height * size.depth * texelBytes);
    const uint8_t *memory = LevelMemory(storage, face, level);
    if (!storage.swizzled) {
        for (uint32_t row = 0; row < size.height; row++)
            std::memcpy(texels.data() + size_t{row} * size.width * texelBytes, memory + size_t{row} * storage.pitch, size_t{size.width} * texelBytes);
    } else {
        gpu::UnswizzleBox(memory, size.width, size.height, size.depth, texels.data(), size.width * texelBytes, size.width * size.height * texelBytes,
                          texelBytes);
    }
    return texels;
}

// The level below one of width x height x depth texels (tight) with a box filter; palette indices take the first texel
// of each box instead of an average.
std::vector<uint8_t> Downsample(const std::vector<uint8_t> &texels, LevelSize size, Storage storage, BaseFormat base)
{
    if (IsShaderStorage(storage))
        return DownsampleShaderTexels(texels, size.width, size.height, size.depth, storage);
    LevelSize next{std::max(size.width / 2, 1u), std::max(size.height / 2, 1u), std::max(size.depth / 2, 1u)};
    size_t count = size_t{size.width} * size.height * size.depth;
    std::vector<uint8_t> rgba(count * 4);
    DecodeTexels(texels.data(), static_cast<uint32_t>(count), storage, rgba.data());
    uint32_t stepX = size.width > 1 ? 2 : 1;
    uint32_t stepY = size.height > 1 ? 2 : 1;
    uint32_t stepZ = size.depth > 1 ? 2 : 1;
    bool average = storage != Storage::INDEX8;
    size_t nextCount = size_t{next.width} * next.height * next.depth;
    std::vector<uint8_t> nextRgba(nextCount * 4);
    for (uint32_t z = 0; z < next.depth; z++) {
        for (uint32_t y = 0; y < next.height; y++) {
            for (uint32_t x = 0; x < next.width; x++) {
                uint32_t sums[4] = {0, 0, 0, 0};
                uint32_t samples = average ? stepX * stepY * stepZ : 1;
                for (uint32_t sample = 0; sample < samples; sample++) {
                    uint32_t sx = x * stepX + sample % stepX;
                    uint32_t sy = y * stepY + (sample / stepX) % stepY;
                    uint32_t sz = z * stepZ + sample / (stepX * stepY);
                    const uint8_t *from = rgba.data() + ((size_t{sz} * size.height + sy) * size.width + sx) * 4;
                    for (int channel = 0; channel < 4; channel++)
                        sums[channel] += from[channel];
                }
                uint8_t *to = nextRgba.data() + ((size_t{z} * next.height + y) * next.width + x) * 4;
                for (int channel = 0; channel < 4; channel++)
                    to[channel] = static_cast<uint8_t>((sums[channel] + samples / 2) / samples);
            }
        }
    }
    std::vector<uint8_t> nextTexels(nextCount * BytesPerTexel(storage));
    EncodeTexels(nextRgba.data(), static_cast<uint32_t>(nextCount), storage, base, nextTexels.data());
    return nextTexels;
}

// Fills the levels below the base level of a face from the base level's texels.
void GenerateLevels(Context &context, TextureObject &texture, int face, std::vector<uint8_t> texels)
{
    TextureStorage &storage = texture.storage;
    if (!storage.swizzled || IsCompressed(storage.format))
        return;
    auto base = static_cast<uint32_t>(std::clamp(texture.baseLevel, 0, static_cast<int>(storage.levelCount) - 1));
    const TextureLevel &baseImage = texture.levels[face][base];
    for (uint32_t level = base; level + 1 < storage.levelCount; level++) {
        LevelSize size = SizeOfLevel(storage, level);
        if (size.width == 1 && size.height == 1 && size.depth == 1)
            break;
        texels = Downsample(texels, size, storage.format, baseImage.base);
        LevelSize next = SizeOfLevel(storage, level + 1);
        ImageRegion region{face, static_cast<GLint>(level + 1), 0, 0, 0, static_cast<GLsizei>(next.width), static_cast<GLsizei>(next.height),
                           static_cast<GLsizei>(next.depth)};
        uint32_t texelBytes = BytesPerTexel(storage.format);
        StoreTexels(texture, region, TexelView{texels.data(), size_t{next.width} * texelBytes, size_t{next.width} * next.height * texelBytes});
        TextureLevel &image = texture.levels[face][level + 1];
        image = baseImage;
        image.width = static_cast<GLsizei>(next.width);
        image.height = static_cast<GLsizei>(next.height);
        image.depth = static_cast<GLsizei>(next.depth);
        image.border = 0;
    }
    MarkTexturesDirty(context);
}

// --- Compressed texels

// Writes rows of blocks (bytes of them, the region's rows of blocks one after the other) into region of a compressed
// level.
void StoreBlocks(TextureObject &texture, const ImageRegion &region, const uint8_t *blocks, size_t bytes)
{
    TextureStorage &storage = texture.storage;
    LevelSize size = SizeOfLevel(storage, static_cast<uint32_t>(region.level));
    uint32_t blockBytes = BytesPerBlock(storage.format);
    uint32_t levelBlocksWide = (size.width + 3) / 4;
    uint32_t levelBlocksHigh = (size.height + 3) / 4;
    auto blocksWide = static_cast<uint32_t>((region.width + 3) / 4);
    auto blocksHigh = static_cast<uint32_t>((region.height + 3) / 4);
    auto firstColumn = static_cast<uint32_t>(region.x / 4);
    auto firstRow = static_cast<uint32_t>(region.y / 4);
    uint8_t *level = LevelMemory(storage, region.face, static_cast<uint32_t>(region.level));
    size_t rowBytes = size_t{blocksWide} * blockBytes;
    size_t offset = 0;
    for (GLsizei slice = 0; slice < region.depth; slice++) {
        for (uint32_t row = 0; row < blocksHigh && offset + rowBytes <= bytes; row++) {
            size_t block = (static_cast<size_t>(region.z + slice) * levelBlocksHigh + firstRow + row) * levelBlocksWide + firstColumn;
            std::memcpy(level + block * blockBytes, blocks + offset, rowBytes);
            offset += rowBytes;
        }
    }
}

// width x height RGBA bytes (tight rows) as rows of blocks of a compressed storage; the blocks at the right and bottom
// edges of a side that is not a multiple of 4 repeat its last column and row.
std::vector<uint8_t> CompressTexels(const std::vector<uint8_t> &rgba, uint32_t width, uint32_t height, Storage storage, BaseFormat base)
{
    uint32_t blocksWide = (width + 3) / 4;
    uint32_t blocksHigh = (height + 3) / 4;
    uint32_t blockBytes = BytesPerBlock(storage);
    std::vector<uint8_t> blocks(size_t{blocksWide} * blocksHigh * blockBytes);
    uint8_t texels[16 * 4];
    for (uint32_t blockRow = 0; blockRow < blocksHigh; blockRow++) {
        for (uint32_t blockColumn = 0; blockColumn < blocksWide; blockColumn++) {
            for (uint32_t texel = 0; texel < 16; texel++) {
                uint32_t x = std::min(blockColumn * 4 + texel % 4, width - 1);
                uint32_t y = std::min(blockRow * 4 + texel / 4, height - 1);
                std::memcpy(texels + texel * 4, rgba.data() + (size_t{y} * width + x) * 4, 4);
            }
            CompressBlock(texels, storage, base, blocks.data() + (size_t{blockRow} * blocksWide + blockColumn) * blockBytes);
        }
    }
    return blocks;
}

// Writes pixels into region of a compressed storage, compressing them (glTexImage2D with an S3TC internal format); a
// write of the whole base level generates the levels below it from its pixels when the texture asks for it.
void WriteCompressingImage(Context &context, TextureObject &texture, const ImageRegion &region, const PixelLayout &layout, GLenum format, GLenum type)
{
    PrepareForWrite(context, texture, region);
    TextureStorage &storage = texture.storage;
    const TextureLevel baseImage = texture.levels[region.face][region.level];
    auto width = static_cast<uint32_t>(region.width);
    auto height = static_cast<uint32_t>(region.height);
    bool swapBytes = context.state.pixelStore.unpack.swapBytes && layout.pixelBytes > 1;
    std::vector<uint8_t> rgba(size_t{width} * height * 4);
    for (uint32_t row = 0; row < height; row++)
        UnpackRow(layout.pixels + row * layout.rowBytes, format, type, swapBytes, width, rgba.data() + size_t{row} * width * 4);
    std::vector<uint8_t> blocks = CompressTexels(rgba, width, height, storage.format, baseImage.base);
    StoreBlocks(texture, region, blocks.data(), blocks.size());
    MarkTexturesDirty(context);
    if (!texture.generateMipmap || region.level != texture.baseLevel || storage.levelCount < 2)
        return;
    LevelSize size = SizeOfLevel(storage, static_cast<uint32_t>(region.level));
    if (region.x != 0 || region.y != 0 || width != size.width || height != size.height)
        return;
    for (auto level = static_cast<uint32_t>(region.level); level + 1 < storage.levelCount; level++) {
        LevelSize current = SizeOfLevel(storage, level);
        if (current.width == 1 && current.height == 1)
            break;
        rgba = Downsample(rgba, LevelSize{current.width, current.height, 1}, Storage::RGBA8, BaseFormat::RGBA);
        LevelSize next = SizeOfLevel(storage, level + 1);
        blocks = CompressTexels(rgba, next.width, next.height, storage.format, baseImage.base);
        ImageRegion nextRegion{region.face, static_cast<GLint>(level + 1), 0, 0, 0, static_cast<GLsizei>(next.width), static_cast<GLsizei>(next.height), 1};
        StoreBlocks(texture, nextRegion, blocks.data(), blocks.size());
        TextureLevel &image = texture.levels[region.face][level + 1];
        image = baseImage;
        image.width = static_cast<GLsizei>(next.width);
        image.height = static_cast<GLsizei>(next.height);
        image.depth = 1;
        image.border = 0;
    }
}

// --- Storage for drawing into

// A storage with every level down to 1 x 1 in place of one with fewer (glGenerateMipmapEXT), the levels it had copied
// over; false (GL_OUT_OF_MEMORY recorded) when there is no memory.
bool GrowToFullChain(Context &context, TextureObject &texture)
{
    const TextureStorage &current = texture.storage;
    uint32_t chain = Log2(std::max({current.width, current.height, current.depth})) + 1;
    if (current.levelCount >= chain)
        return true;
    TextureStorage grown = current;
    grown.levelCount = chain;
    LayOut(grown);
    grown.memory = static_cast<uint8_t *>(gpu::AllocateMemory(grown.bytes, TEXTURE_ALIGNMENT));
    if (grown.memory == nullptr) {
        RecordError(context, GL_OUT_OF_MEMORY);
        return false;
    }
    for (uint32_t face = 0; face < grown.faces; face++) {
        for (uint32_t level = 0; level < current.levelCount; level++)
            std::memcpy(LevelMemory(grown, static_cast<int>(face), level), LevelMemory(current, static_cast<int>(face), level), LevelBytes(current, level));
    }
    ReplaceStorage(context, texture, grown);
    return true;
}

}  // namespace

uint8_t *ImageMemory(const TextureStorage &storage, int face, uint32_t level)
{
    return LevelMemory(storage, face, level);
}

void MakeStorageRenderable(Context &context, TextureObject &texture)
{
    TextureStorage &storage = texture.storage;
    if (storage.memory == nullptr || storage.format != Storage::RGBA8)
        return;
    WaitUntilUnused(context, texture.use);
    // Red and blue change places in every texel of every level (a read of write-combined memory, once).
    size_t texels = storage.bytes / 4;
    for (size_t texel = 0; texel < texels; texel++)
        std::swap(storage.memory[texel * 4], storage.memory[texel * 4 + 2]);
    storage.format = Storage::BGRA8;
    for (auto &face : texture.levels) {
        for (TextureLevel &level : face) {
            if (level.storage == Storage::RGBA8)
                level.storage = Storage::BGRA8;
        }
    }
    MarkTexturesDirty(context);
}

void FitCubeMapLevels(Context &context, TextureObject &texture)
{
    const TextureStorage &current = texture.storage;
    if (current.faces == 1 || current.memory == nullptr || !current.swizzled || !IsMipmapFilter(texture.minFilter))
        return;
    auto wanted = static_cast<uint32_t>(std::clamp(texture.maxLevel, 0, static_cast<int>(current.levelCount) - 1)) + 1;
    if (wanted >= current.levelCount)
        return;
    for (const auto &face : texture.levels) {
        for (uint32_t level = wanted; level < current.levelCount; level++) {
            if (face[level].defined)
                return;
        }
    }
    TextureStorage fitted = current;
    fitted.levelCount = wanted;
    LayOut(fitted);
    fitted.memory = static_cast<uint8_t *>(gpu::AllocateMemory(fitted.bytes, TEXTURE_ALIGNMENT));
    if (fitted.memory == nullptr)
        return;
    // A framebuffer object may draw into a face: the GPU finishes first (a read of write-combined memory, once).
    if (texture.drawnInto)
        WaitUntilUnused(context, texture.use);
    for (uint32_t face = 0; face < fitted.faces; face++) {
        for (uint32_t level = 0; level < wanted; level++)
            std::memcpy(LevelMemory(fitted, static_cast<int>(face), level), LevelMemory(current, static_cast<int>(face), level), LevelBytes(current, level));
    }
    ReplaceStorage(context, texture, fitted);
}

// --- Completeness

uint32_t textureLevelGeneration = 1;

namespace {

bool CheckCompleteness(const TextureObject &texture)
{
    int faces = texture.target == GL_TEXTURE_CUBE_MAP ? CUBE_FACES : 1;
    int base = std::clamp(texture.baseLevel, 0, MAX_TEXTURE_LEVELS - 1);
    const TextureLevel &baseImage = texture.levels[0][base];
    if (!baseImage.defined || baseImage.width == 0 || baseImage.height == 0 || baseImage.depth == 0 || texture.storage.memory == nullptr)
        return false;
    if (!texture.storage.swizzled)
        return base == 0;
    for (int face = 1; face < faces; face++) {
        const TextureLevel &image = texture.levels[face][base];
        if (!image.defined || image.width != baseImage.width || image.height != baseImage.height || image.internalFormat != baseImage.internalFormat)
            return false;
    }
    if (faces > 1 && baseImage.width != baseImage.height)
        return false;
    if (!IsMipmapFilter(texture.minFilter))
        return true;
    uint32_t largest = static_cast<uint32_t>(std::max({baseImage.width, baseImage.height, baseImage.depth}));
    int last = std::min(base + static_cast<int>(Log2(largest)), std::min(texture.maxLevel, MAX_TEXTURE_LEVELS - 1));
    for (int face = 0; face < faces; face++) {
        for (int level = base + 1; level <= last; level++) {
            const TextureLevel &image = texture.levels[face][level];
            auto shift = static_cast<uint32_t>(level - base);
            bool matches = image.defined && image.internalFormat == baseImage.internalFormat
                           && static_cast<uint32_t>(image.width) == LevelSide(static_cast<uint32_t>(baseImage.width), shift)
                           && static_cast<uint32_t>(image.height) == LevelSide(static_cast<uint32_t>(baseImage.height), shift)
                           && static_cast<uint32_t>(image.depth) == LevelSide(static_cast<uint32_t>(baseImage.depth), shift);
            if (!matches || static_cast<uint32_t>(level) >= texture.storage.levelCount)
                return false;
        }
    }
    return true;
}

}  // namespace

bool IsComplete(const TextureObject &texture)
{
    TextureObject::CompletenessMemo &memo = texture.completeness;
    if (memo.generation == textureLevelGeneration && memo.memory == texture.storage.memory && memo.levelCount == texture.storage.levelCount
        && memo.baseLevel == texture.baseLevel && memo.maxLevel == texture.maxLevel && memo.minFilter == texture.minFilter
        && memo.target == texture.target)
        return memo.complete;
    memo = TextureObject::CompletenessMemo{textureLevelGeneration, texture.storage.memory, texture.storage.levelCount, texture.baseLevel,
                                           texture.maxLevel,         texture.minFilter,      texture.target,             CheckCompleteness(texture)};
    return memo.complete;
}

BaseFormat BaseFormatOf(const TextureObject &texture)
{
    BaseFormat base = texture.levels[0][std::clamp(texture.baseLevel, 0, MAX_TEXTURE_LEVELS - 1)].base;
    if (base != BaseFormat::DEPTH)
        return base;
    // ARB_depth_texture: the environment sees a depth texture as GL_DEPTH_TEXTURE_MODE says.
    switch (texture.depthTextureMode) {
    case GL_INTENSITY:
        return BaseFormat::INTENSITY;
    case GL_ALPHA:
        return BaseFormat::ALPHA;
    default:
        return BaseFormat::LUMINANCE;
    }
}

void MarkTexturesDirty(Context &context)
{
    context.MarkDirty(Dirty::TEXTURE_UNITS);
    InvalidateCombinerSetups(context);
    context.MarkDirty(Dirty::TEXTURE_MATRICES);
}

// --- Defining images

bool DefineImage(Context &context, TextureObject &texture, const ImageSpecification &image)
{
    TextureLevel &level = texture.levels[image.face][image.level];
    TextureImagesChanged();
    // A texture drawn into keeps the texel layout the GPU writes (framebuffer/framebuffers.h).
    Storage storageFormat = texture.drawnInto && image.format.storage == Storage::RGBA8 ? Storage::BGRA8 : image.format.storage;
    level = TextureLevel{true, image.width, image.height, image.depth, image.border, image.internalFormat, image.format.base, storageFormat,
                         image.format.compressed};
    MarkTexturesDirty(context);
    // A framebuffer object drawing into the texture may be complete now, or no longer.
    TextureStorageChanged(context, texture);
    if (image.width == 0 || image.height == 0 || image.depth == 0)
        return true;
    auto shift = static_cast<uint32_t>(image.level);
    TextureStorage &current = texture.storage;
    // Level 0's size: the current storage's when the image is that storage's level at this size, since a side that has
    // reached 1 says nothing of level 0's (the 1 x 1 level of a 512 x 256 texture is not the one of 512 x 512); else the
    // image's sides doubled for each level.
    bool fitsCurrent = current.memory != nullptr && current.swizzled && current.format == storageFormat
                       && LevelSide(current.width, shift) == static_cast<uint32_t>(image.width)
                       && LevelSide(current.height, shift) == static_cast<uint32_t>(image.height)
                       && LevelSide(current.depth, shift) == static_cast<uint32_t>(image.depth);
    auto width = fitsCurrent ? current.width : static_cast<uint32_t>(image.width) << shift;
    auto height = fitsCurrent ? current.height : static_cast<uint32_t>(image.height) << shift;
    auto depth = fitsCurrent ? current.depth : static_cast<uint32_t>(image.depth) << shift;
    if (texture.target != GL_TEXTURE_3D)
        depth = 1;
    if (texture.target == GL_TEXTURE_1D)
        height = 1;
    bool linear = IsStoredLinearly(texture.target, width, height, storageFormat);
    // Linear textures keep level 0 only: their other levels are recorded and never sampled.
    if (linear && image.level != 0)
        return true;
    // A texture that was the window's back buffer takes storage of its own.
    bool sameLayout = current.memory != nullptr && !current.borrowed && current.format == storageFormat && current.width == width && current.height == height
                      && current.depth == depth && current.swizzled == !linear;
    if (sameLayout && shift < current.levelCount)
        return true;

    TextureStorage storage;
    storage.format = storageFormat;
    storage.swizzled = !linear;
    storage.width = width;
    storage.height = height;
    storage.depth = depth;
    storage.faces = texture.target == GL_TEXTURE_CUBE_MAP ? CUBE_FACES : 1;
    bool mipmaps = image.level > 0 || texture.generateMipmap || IsMipmapFilter(texture.minFilter);
    storage.levelCount = linear || !mipmaps ? 1 : Log2(std::max({width, height, depth})) + 1;
    if (linear)
        storage.pitch = (width * BytesPerTexel(storage.format) + PITCH_ALIGNMENT - 1) & ~(PITCH_ALIGNMENT - 1);
    LayOut(storage);
    storage.memory = static_cast<uint8_t *>(gpu::AllocateMemory(storage.bytes, TEXTURE_ALIGNMENT));
    if (storage.memory == nullptr) {
        level.defined = false;
        RecordError(context, GL_OUT_OF_MEMORY);
        return false;
    }
    if (sameLayout) {
        // More levels than the storage had: the old levels move over (a read of write-combined memory, once).
        for (uint32_t face = 0; face < storage.faces; face++) {
            for (uint32_t copied = 0; copied < current.levelCount; copied++)
                std::memcpy(LevelMemory(storage, static_cast<int>(face), copied), LevelMemory(current, static_cast<int>(face), copied),
                            LevelBytes(storage, copied));
        }
    } else {
        // The other images were in the old storage's layout: they are gone (the texture is incomplete until they come
        // again).
        for (auto &face : texture.levels) {
            for (TextureLevel &other : face) {
                if (&other != &level)
                    other.defined = false;
            }
        }
    }
    ReplaceStorage(context, texture, storage);
    return true;
}

// --- Writing images

void WriteImage(Context &context, TextureObject &texture, const ImageRegion &region, const PixelLayout &layout, GLenum format, GLenum type)
{
    TextureStorage &storage = texture.storage;
    if (storage.memory == nullptr || static_cast<uint32_t>(region.level) >= storage.levelCount || region.width <= 0 || region.height <= 0
        || region.depth <= 0)
        return;
    // The window's back buffer is the GPU's to write.
    if (storage.borrowed) {
        RecordError(context, GL_INVALID_OPERATION);
        return;
    }
    if (IsCompressed(storage.format)) {
        WriteCompressingImage(context, texture, region, layout, format, type);
        return;
    }
    PrepareForWrite(context, texture, region);
    const TextureLevel &image = texture.levels[region.face][region.level];
    uint32_t texelBytes = BytesPerTexel(storage.format);
    auto width = static_cast<uint32_t>(region.width);
    auto height = static_cast<uint32_t>(region.height);
    auto depth = static_cast<uint32_t>(region.depth);
    std::vector<uint8_t> converted;
    TexelView view{layout.pixels, layout.rowBytes, layout.imageBytes};
    bool swapBytes = context.state.pixelStore.unpack.swapBytes && layout.pixelBytes > 1;
    if (!IsStorageLayout(format, type, storage.format) || swapBytes) {
        converted.resize(size_t{width} * height * depth * texelBytes);
        std::vector<uint8_t> rgba(size_t{width} * 4);
        for (uint32_t slice = 0; slice < depth; slice++) {
            for (uint32_t row = 0; row < height; row++) {
                const uint8_t *from = layout.pixels + slice * layout.imageBytes + row * layout.rowBytes;
                uint8_t *to = converted.data() + ((size_t{slice} * height + row) * width) * texelBytes;
                // NV_texture_shader's formats keep signed values and HILO's 16 bits (shader_formats.cpp), depth
                // textures their 16 or 24 bits (depth_formats.cpp).
                if (IsShaderStorage(storage.format)) {
                    ConvertShaderRow(from, format, type, swapBytes, width, storage.format, image.base, to);
                    continue;
                }
                if (IsDepthStorage(storage.format)) {
                    ConvertDepthRow(from, format, type, swapBytes, width, storage.format, to);
                    continue;
                }
                UnpackRow(from, format, type, swapBytes, width, rgba.data());
                EncodeTexels(rgba.data(), width, storage.format, image.base, to);
            }
        }
        view = TexelView{converted.data(), size_t{width} * texelBytes, size_t{width} * height * texelBytes};
    }
    StoreTexels(texture, region, view);
    MarkTexturesDirty(context);
    if (!texture.generateMipmap || region.level != texture.baseLevel || storage.levelCount < 2)
        return;
    LevelSize size = SizeOfLevel(storage, static_cast<uint32_t>(region.level));
    bool whole = region.x == 0 && region.y == 0 && region.z == 0 && width == size.width && height == size.height && depth == size.depth;
    if (!whole) {
        GenerateLevels(context, texture, region.face, LoadLevel(texture, region.face, static_cast<uint32_t>(region.level)));
        return;
    }
    // The texels just written, tight.
    std::vector<uint8_t> texels(size_t{width} * height * depth * texelBytes);
    for (uint32_t slice = 0; slice < depth; slice++) {
        for (uint32_t row = 0; row < height; row++)
            std::memcpy(texels.data() + ((size_t{slice} * height + row) * width) * texelBytes, view.texels + slice * view.sliceBytes + row * view.rowBytes,
                        size_t{width} * texelBytes);
    }
    GenerateLevels(context, texture, region.face, std::move(texels));
}

void WriteCompressedImage(Context &context, TextureObject &texture, const ImageRegion &region, const uint8_t *blocks, size_t bytes)
{
    TextureStorage &storage = texture.storage;
    if (storage.memory == nullptr || static_cast<uint32_t>(region.level) >= storage.levelCount || !IsCompressed(storage.format) || blocks == nullptr)
        return;
    PrepareForWrite(context, texture, region);
    StoreBlocks(texture, region, blocks, bytes);
    MarkTexturesDirty(context);
}

void CopyFramebuffer(Context &context, TextureObject &texture, const ImageRegion &region, GLint x, GLint y)
{
    if (region.width <= 0 || region.height <= 0)
        return;
    if (texture.storage.borrowed) {
        RecordError(context, GL_INVALID_OPERATION);
        return;
    }
    std::vector<uint8_t> rgba;
    if (!ReadFramebuffer(context, x, y, region.width, region.height, rgba))
        return;
    auto width = static_cast<size_t>(region.width);
    PixelLayout layout{rgba.data(), width * 4, width * 4 * static_cast<size_t>(region.height), 4};
    // The texels are converted as RGBA bytes, whatever the unpack state says.
    PixelStore unpack = context.state.pixelStore.unpack;
    context.state.pixelStore.unpack = PixelStore{};
    WriteImage(context, texture, region, layout, GL_RGBA, GL_UNSIGNED_BYTE);
    context.state.pixelStore.unpack = unpack;
}

void GenerateMipmaps(Context &context, TextureObject &texture, bool allLevels)
{
    if (texture.storage.memory == nullptr || !texture.storage.swizzled || IsCompressed(texture.storage.format))
        return;
    WaitUntilUnused(context, texture.use);
    if (allLevels && !GrowToFullChain(context, texture))
        return;
    TextureStorage &storage = texture.storage;
    auto base = static_cast<uint32_t>(std::clamp(texture.baseLevel, 0, static_cast<int>(storage.levelCount) - 1));
    for (uint32_t face = 0; face < storage.faces; face++) {
        if (texture.levels[face][base].defined)
            GenerateLevels(context, texture, static_cast<int>(face), LoadLevel(texture, static_cast<int>(face), base));
    }
}

// --- Reading images

std::vector<uint8_t> ReadImage(Context &context, TextureObject &texture, int face, GLint level)
{
    const TextureStorage &storage = texture.storage;
    const TextureLevel &image = texture.levels[face][level];
    auto count = static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * static_cast<size_t>(image.depth);
    std::vector<uint8_t> rgba(count * 4, 0);
    if (storage.memory == nullptr || static_cast<uint32_t>(level) >= storage.levelCount || IsCompressed(storage.format))
        return rgba;
    // A framebuffer object may draw into it: the GPU finishes first.
    WaitUntilUnused(context, texture.use);
    std::vector<uint8_t> texels = LoadLevel(texture, face, static_cast<uint32_t>(level));
    DecodeTexels(texels.data(), static_cast<uint32_t>(std::min(count, texels.size() / BytesPerTexel(storage.format))), storage.format, rgba.data());
    if (storage.format == Storage::INDEX8) {
        const Palette &palette = PaletteOf(context, texture);
        for (size_t pixel = 0; pixel < count && palette.memory != nullptr; pixel++) {
            const uint8_t *entry = palette.memory + size_t{rgba[pixel * 4]} * 4;
            uint8_t *to = rgba.data() + pixel * 4;
            to[0] = entry[2];
            to[1] = entry[1];
            to[2] = entry[0];
            to[3] = entry[3];
        }
    }
    return rgba;
}

std::vector<uint8_t> ReadCompressedImage(Context &context, TextureObject &texture, int face, GLint level)
{
    const TextureStorage &storage = texture.storage;
    if (storage.memory == nullptr || static_cast<uint32_t>(level) >= storage.levelCount || !IsCompressed(storage.format))
        return {};
    WaitUntilUnused(context, texture.use);
    const uint8_t *memory = LevelMemory(storage, face, static_cast<uint32_t>(level));
    return std::vector<uint8_t>(memory, memory + LevelBytes(storage, static_cast<uint32_t>(level)));
}

void FreeTexture(Context &context, TextureObject &texture)
{
    if (texture.storage.borrowed)
        ForgetBackBufferTexture(context, texture);
    else
        FreeAfterUse(context, texture.use, texture.storage.memory);
    FreeAfterUse(context, texture.paletteUse, texture.palette.memory);
    texture.storage = TextureStorage{};
    texture.palette = Palette{};
    TextureImagesChanged();
}

// --- Palettes

bool WritePalette(Context &context, Palette &palette, GpuUse &use, GLsizei size, GLint first, GLsizei count, const PixelLayout &layout, GLenum format,
                  GLenum type)
{
    constexpr size_t PALETTE_BYTES = PALETTE_ENTRIES * 4;
    if (palette.memory == nullptr || IsInUse(context, use)) {
        auto *memory = static_cast<uint8_t *>(gpu::AllocateMemory(PALETTE_BYTES, TEXTURE_ALIGNMENT));
        if (memory == nullptr) {
            RecordError(context, GL_OUT_OF_MEMORY);
            return false;
        }
        if (palette.memory != nullptr)
            std::memcpy(memory, palette.memory, PALETTE_BYTES);
        else
            std::memset(memory, 0, PALETTE_BYTES);
        FreeAfterUse(context, use, palette.memory);
        use = GpuUse{};
        palette.memory = memory;
    }
    palette.size = size;
    GLsizei written = std::clamp<GLsizei>(count, 0, PALETTE_ENTRIES - std::clamp<GLint>(first, 0, PALETTE_ENTRIES));
    std::vector<uint8_t> rgba(static_cast<size_t>(written) * 4);
    UnpackRow(layout.pixels, format, type, context.state.pixelStore.unpack.swapBytes, static_cast<uint32_t>(written), rgba.data());
    std::optional<InternalFormat> internal = FindInternalFormat(palette.internalFormat, format, type, false);
    BaseFormat base = internal ? internal->base : BaseFormat::RGBA;
    EncodeTexels(rgba.data(), static_cast<uint32_t>(written), Storage::BGRA8, base, palette.memory + static_cast<size_t>(first) * 4);
    MarkTexturesDirty(context);
    return true;
}

const Palette &PaletteOf(const Context &context, const TextureObject &texture)
{
    if (context.state.texture.sharedPalette && context.objects.sharedPalette.memory != nullptr)
        return context.objects.sharedPalette;
    return texture.palette;
}

}  // namespace xodk::graphics::gl
