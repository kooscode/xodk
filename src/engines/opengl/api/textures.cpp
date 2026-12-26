// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Textures (GL 1.5 §3.8, ARB_multitexture, ARB_texture_compression, EXT_texture_compression_s3tc,
// EXT_paletted_texture, EXT_shared_texture_palette, EXT_texture_filter_anisotropic, ARB_texture_rectangle): texture
// objects and units, glTexImage, glTexSubImage, glCopyTexImage and glCopyTexSubImage in one to three dimensions and for
// cube map faces, compressed images, parameters and their queries, the texture environment, pixel storage, palettes,
// the texture enables and their glGet state. The images' storage is texture/images.cpp.
//
// Deviations: border texels are dropped (GL_CLAMP_TO_BORDER takes the border
// colour); 2D textures whose sides are not powers of two keep level 0 only and clamp; paletted and compressed textures
// need power-of-two sides; S3TC internal formats given uncompressed pixels are kept uncompressed.

#include "engines/opengl/api/api.h"

#include "engines/opengl/framebuffer/framebuffers.h"
#include "engines/opengl/state/display_lists.h"
#include "engines/opengl/texture/textures.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>

namespace xodk::graphics::gl {

uint32_t uploadCallSite = 0;

namespace {

using Kind = StateValue::Kind;

// The context for a command outside glBegin/glEnd, or null.
Context *ContextForCommand()
{
    Context *context = CurrentContext();
    if (context == nullptr || IsInsideBeginEnd(*context))
        return nullptr;
    return context;
}

bool IsPowerOfTwo(GLsizei value)
{
    return value > 0 && (value & (value - 1)) == 0;
}

// --- Targets

// The texture an image command's target names: the bound texture of its target (a cube map face's: the cube map), or
// the proxy of a proxy target; dimensions is the command's (1, 2 or 3).
struct ImageTarget {
    TextureObject *texture;
    TextureTarget target;
    int face;
    bool proxy;
};

std::optional<ImageTarget> FindImageTarget(Context &context, GLenum target, int dimensions)
{
    auto make = [&context](TextureTarget kind, int face, bool proxy) {
        TextureObject *texture = proxy ? context.objects.proxyTextures[static_cast<int>(kind)].get() : &BoundTexture(context, kind);
        return ImageTarget{texture, kind, face, proxy};
    };
    switch (dimensions) {
    case 1:
        if (target == GL_TEXTURE_1D || target == GL_PROXY_TEXTURE_1D)
            return make(TextureTarget::ONE_D, 0, target == GL_PROXY_TEXTURE_1D);
        return std::nullopt;
    case 3:
        if (target == GL_TEXTURE_3D || target == GL_PROXY_TEXTURE_3D)
            return make(TextureTarget::THREE_D, 0, target == GL_PROXY_TEXTURE_3D);
        return std::nullopt;
    default:
        break;
    }
    switch (target) {
    case GL_TEXTURE_2D:
    case GL_PROXY_TEXTURE_2D:
        return make(TextureTarget::TWO_D, 0, target == GL_PROXY_TEXTURE_2D);
    case GL_TEXTURE_RECTANGLE_ARB:
    case GL_PROXY_TEXTURE_RECTANGLE_ARB:
        return make(TextureTarget::RECTANGLE, 0, target == GL_PROXY_TEXTURE_RECTANGLE_ARB);
    case GL_PROXY_TEXTURE_CUBE_MAP:
        return make(TextureTarget::CUBE_MAP, 0, true);
    default:
        if (target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && target <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z)
            return make(TextureTarget::CUBE_MAP, CubeFaceOf(target), false);
        return std::nullopt;
    }
}

// The texture glTexParameter and glGetTexParameter name, or null (GL_INVALID_ENUM recorded).
TextureObject *ParameterTexture(Context &context, GLenum target)
{
    std::optional<TextureTarget> kind = FindTextureTarget(target);
    if (!kind) {
        RecordError(context, GL_INVALID_ENUM);
        return nullptr;
    }
    return &BoundTexture(context, *kind);
}

// --- Images

// The largest side a level of a target takes (without the border).
GLsizei MaximumSide(TextureTarget target)
{
    switch (target) {
    case TextureTarget::THREE_D:
        return MAX_3D_TEXTURE_SIZE;
    case TextureTarget::CUBE_MAP:
        return MAX_CUBE_MAP_TEXTURE_SIZE;
    case TextureTarget::RECTANGLE:
        return MAX_RECTANGLE_TEXTURE_SIZE;
    default:
        return MAX_TEXTURE_SIZE;
    }
}

// Checks an image's level, size and border for its target; records the error and returns false when they are not valid.
bool CheckImageSize(Context &context, const ImageTarget &target, GLint level, GLsizei width, GLsizei height, GLsizei depth, GLint border, bool compressed,
                    bool paletted)
{
    bool rectangle = target.target == TextureTarget::RECTANGLE;
    GLsizei maximum = MaximumSide(target.target);
    if (level < 0 || level >= MAX_TEXTURE_LEVELS || (rectangle && level != 0) || border < 0 || border > 1 || (rectangle && border != 0)) {
        RecordError(context, GL_INVALID_VALUE);
        return false;
    }
    GLsizei innerWidth = width - 2 * border;
    GLsizei innerHeight = target.target == TextureTarget::ONE_D ? height : height - 2 * border;
    GLsizei innerDepth = target.target == TextureTarget::THREE_D ? depth - 2 * border : depth;
    if (innerWidth < 0 || innerHeight < 0 || innerDepth < 0 || innerWidth > maximum || innerHeight > maximum || innerDepth > maximum) {
        RecordError(context, GL_INVALID_VALUE);
        return false;
    }
    bool empty = innerWidth == 0 || innerHeight == 0 || innerDepth == 0;
    bool powersOfTwo = IsPowerOfTwo(innerWidth) && IsPowerOfTwo(innerHeight) && IsPowerOfTwo(innerDepth);
    // Linear storage is 2D only and has no palette or compressed format on the NV2A.
    bool needsPowersOfTwo = target.target == TextureTarget::THREE_D || target.target == TextureTarget::CUBE_MAP || compressed || paletted;
    if (!empty && !powersOfTwo && needsPowersOfTwo && !rectangle) {
        RecordError(context, GL_INVALID_VALUE);
        return false;
    }
    if (target.target == TextureTarget::CUBE_MAP && innerWidth != innerHeight) {
        RecordError(context, GL_INVALID_VALUE);
        return false;
    }
    return true;
}

// Records an image command with its pixels copied tightly (rows and images one after the other, alignment 1) while a
// list is compiled; the command runs under that unpack state. True when the command must not run now (GL_COMPILE).
template <typename Command>
bool RecordImage(Context &context, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, const void *pixels, Command command)
{
    if (!IsRecording(context))
        return false;
    std::shared_ptr<std::vector<uint8_t>> copy;
    if (pixels != nullptr && IsValidPixelFormat(format, type) && width > 0 && height > 0 && depth > 0) {
        PixelLayout layout = LayoutOf(context.state.pixelStore.unpack, pixels, width, height, format, type);
        size_t rowBytes = static_cast<size_t>(width) * layout.pixelBytes;
        copy = std::make_shared<std::vector<uint8_t>>(rowBytes * static_cast<size_t>(height) * static_cast<size_t>(depth));
        for (GLsizei slice = 0; slice < depth; slice++) {
            for (GLsizei row = 0; row < height; row++) {
                const uint8_t *from = layout.pixels + static_cast<size_t>(slice) * layout.imageBytes + static_cast<size_t>(row) * layout.rowBytes;
                std::memcpy(copy->data() + (static_cast<size_t>(slice) * height + row) * rowBytes, from, rowBytes);
            }
        }
    }
    RecordCommand(context, [copy, command] {
        Context *current = CurrentContext();
        if (current == nullptr)
            return;
        PixelStore saved = current->state.pixelStore.unpack;
        current->state.pixelStore.unpack = PixelStore{};
        current->state.pixelStore.unpack.alignment = 1;
        command(copy ? copy->data() : nullptr);
        current->state.pixelStore.unpack = saved;
    });
    return !ExecutesCommands(context);
}

// Records a compressed image command with its bytes copied while a list is compiled.
template <typename Command>
bool RecordCompressedImage(Context &context, GLsizei bytes, const void *data, Command command)
{
    if (!IsRecording(context))
        return false;
    std::shared_ptr<std::vector<uint8_t>> copy;
    if (data != nullptr && bytes > 0) {
        const auto *from = static_cast<const uint8_t *>(data);
        copy = std::make_shared<std::vector<uint8_t>>(from, from + bytes);
    }
    RecordCommand(context, [copy, command] {
        command(copy ? copy->data() : nullptr);
    });
    return !ExecutesCommands(context);
}

// glTexImage1D, 2D and 3D.
void TexImage(int dimensions, GLenum target, GLint level, GLint internalFormat, GLsizei width, GLsizei height, GLsizei depth, GLint border, GLenum format,
              GLenum type, const void *pixels)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    std::optional<ImageTarget> image = FindImageTarget(*context, target, dimensions);
    if (!image || !IsValidPixelFormat(format, type)) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    std::optional<InternalFormat> internal = FindInternalFormat(static_cast<GLenum>(internalFormat), format, type, false);
    if (!internal) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    bool paletted = internal->storage == Storage::INDEX8;
    // NV_texture_shader: HILO and texture offset textures take their own pixel formats only.
    if ((format == GL_COLOR_INDEX) != paletted || !PixelFormatFitsBase(format, internal->base)) {
        RecordError(*context, GL_INVALID_OPERATION);
        return;
    }
    if (!CheckImageSize(*context, *image, level, width, height, depth, border, false, paletted))
        return;
    GLsizei innerWidth = width - 2 * border;
    GLsizei innerHeight = dimensions >= 2 ? height - 2 * border : 1;
    GLsizei innerDepth = dimensions == 3 ? depth - 2 * border : 1;
    // An S3TC internal format compresses 2D and cube map images whose sides are powers of two (the NV2A keeps DXT
    // swizzle-free in power-of-two levels only); the others stay uncompressed, as GL allows.
    if (std::optional<InternalFormat> compressing = FindCompressingFormat(static_cast<GLenum>(internalFormat))) {
        bool compressible = dimensions == 2 && image->target != TextureTarget::RECTANGLE && border == 0 && IsPowerOfTwo(innerWidth)
                            && IsPowerOfTwo(innerHeight);
        if (compressible)
            internal = compressing;
    }
    TextureObject &texture = *image->texture;
    ImageSpecification specification{image->face, level, static_cast<GLenum>(internalFormat), *internal, innerWidth, innerHeight, innerDepth, border};
    if (image->proxy) {
        texture.levels[0][level] = TextureLevel{true,           innerWidth,        innerHeight,         innerDepth, border,
                                                static_cast<GLenum>(internalFormat), internal->base, internal->storage, internal->compressed};
        return;
    }
    if (!DefineImage(*context, texture, specification) || pixels == nullptr || innerWidth == 0 || innerHeight == 0 || innerDepth == 0)
        return;
    PixelLayout layout = LayoutOf(context->state.pixelStore.unpack, pixels, width, height, format, type);
    // The border texels are skipped.
    layout.pixels += static_cast<size_t>(border) * layout.pixelBytes + (dimensions >= 2 ? static_cast<size_t>(border) * layout.rowBytes : 0)
                     + (dimensions == 3 ? static_cast<size_t>(border) * layout.imageBytes : 0);
    ImageRegion region{image->face, level, 0, 0, 0, innerWidth, innerHeight, innerDepth};
    WriteImage(*context, texture, region, layout, format, type);
}

// glTexSubImage1D, 2D and 3D: offsets and sizes in the level's texels (a border's texels are dropped, so a region on the
// border is cut to the inside).
void TexSubImage(int dimensions, GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height, GLsizei depth, GLenum format,
                 GLenum type, const void *pixels)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    std::optional<ImageTarget> image = FindImageTarget(*context, target, dimensions);
    if (!image || image->proxy || !IsValidPixelFormat(format, type)) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (level < 0 || level >= MAX_TEXTURE_LEVELS || width < 0 || height < 0 || depth < 0) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    TextureObject &texture = *image->texture;
    const TextureLevel &defined = texture.levels[image->face][level];
    if (!defined.defined || !PixelFormatFitsBase(format, defined.base)) {
        RecordError(*context, GL_INVALID_OPERATION);
        return;
    }
    // EXT_texture_compression_s3tc: pixels into an S3TC level are compressed, in whole blocks (offsets multiples of 4,
    // sizes multiples of 4 or reaching the level's edge).
    if (defined.compressed) {
        bool aligned = dimensions == 2 && x % 4 == 0 && y % 4 == 0 && (width % 4 == 0 || x + width == defined.width)
                       && (height % 4 == 0 || y + height == defined.height);
        if (!aligned) {
            RecordError(*context, GL_INVALID_OPERATION);
            return;
        }
    }
    GLint border = defined.border;
    bool outside = x < -border || x + width > defined.width + border || y < -border || y + height > defined.height + border || z < -border
                   || z + depth > defined.depth + border;
    if (outside) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    if (pixels == nullptr || width == 0 || height == 0 || depth == 0)
        return;
    PixelLayout layout = LayoutOf(context->state.pixelStore.unpack, pixels, width, height, format, type);
    // Cut to the inside of the level.
    GLint left = std::max(x, 0);
    GLint top = std::max(y, 0);
    GLint front = std::max(z, 0);
    GLsizei cutWidth = std::min(x + width, defined.width) - left;
    GLsizei cutHeight = std::min(y + height, defined.height) - top;
    GLsizei cutDepth = std::min(z + depth, defined.depth) - front;
    if (cutWidth <= 0 || cutHeight <= 0 || cutDepth <= 0)
        return;
    layout.pixels += static_cast<size_t>(left - x) * layout.pixelBytes + static_cast<size_t>(top - y) * layout.rowBytes
                     + static_cast<size_t>(front - z) * layout.imageBytes;
    WriteImage(*context, texture, ImageRegion{image->face, level, left, top, front, cutWidth, cutHeight, cutDepth}, layout, format, type);
}

// glCopyTexImage1D and 2D.
void CopyTexImage(int dimensions, GLenum target, GLint level, GLenum internalFormat, GLint x, GLint y, GLsizei width, GLsizei height, GLint border)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    std::optional<ImageTarget> image = FindImageTarget(*context, target, dimensions);
    if (!image || image->proxy) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    std::optional<InternalFormat> internal = FindInternalFormat(internalFormat, GL_RGBA, GL_UNSIGNED_BYTE, false);
    if (!internal || internal->storage == Storage::INDEX8) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    if (!CheckImageSize(*context, *image, level, width, height, 1, border, false, false))
        return;
    GLsizei innerWidth = width - 2 * border;
    GLsizei innerHeight = dimensions == 2 ? height - 2 * border : 1;
    ImageSpecification specification{image->face, level, internalFormat, *internal, innerWidth, innerHeight, 1, border};
    if (!DefineImage(*context, *image->texture, specification))
        return;
    CopyFramebuffer(*context, *image->texture, ImageRegion{image->face, level, 0, 0, 0, innerWidth, innerHeight, 1}, x + border, y + border);
}

// glCopyTexSubImage1D, 2D and 3D.
void CopyTexSubImage(int dimensions, GLenum target, GLint level, GLint xOffset, GLint yOffset, GLint zOffset, GLint x, GLint y, GLsizei width,
                     GLsizei height)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    std::optional<ImageTarget> image = FindImageTarget(*context, target, dimensions);
    if (!image || image->proxy) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (level < 0 || level >= MAX_TEXTURE_LEVELS) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    const TextureLevel &defined = image->texture->levels[image->face][level];
    if (!defined.defined || defined.compressed) {
        RecordError(*context, GL_INVALID_OPERATION);
        return;
    }
    if (xOffset < 0 || yOffset < 0 || zOffset < 0 || width < 0 || height < 0 || xOffset + width > defined.width || yOffset + height > defined.height
        || zOffset >= defined.depth) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    CopyFramebuffer(*context, *image->texture, ImageRegion{image->face, level, xOffset, yOffset, zOffset, width, height, 1}, x, y);
}

// The bytes a compressed level of width x height x depth takes.
size_t CompressedBytes(Storage storage, GLsizei width, GLsizei height, GLsizei depth)
{
    return static_cast<size_t>((width + 3) / 4) * static_cast<size_t>((height + 3) / 4) * static_cast<size_t>(depth) * BytesPerBlock(storage);
}

// glCompressedTexImage2D and 3D.
void CompressedTexImage(int dimensions, GLenum target, GLint level, GLenum internalFormat, GLsizei width, GLsizei height, GLsizei depth, GLint border,
                        GLsizei imageSize, const void *data)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    std::optional<ImageTarget> image = FindImageTarget(*context, target, dimensions);
    std::optional<InternalFormat> internal = FindInternalFormat(internalFormat, GL_RGBA, GL_UNSIGNED_BYTE, true);
    if (!image || !internal || image->target == TextureTarget::RECTANGLE) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (border != 0 || !CheckImageSize(*context, *image, level, width, height, depth, 0, true, false))
        return;
    if (imageSize < 0 || static_cast<size_t>(imageSize) != CompressedBytes(internal->storage, width, height, depth)) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    TextureObject &texture = *image->texture;
    if (image->proxy) {
        texture.levels[0][level] = TextureLevel{true, width, height, depth, 0, internalFormat, internal->base, internal->storage, true};
        return;
    }
    ImageSpecification specification{image->face, level, internalFormat, *internal, width, height, depth, 0};
    if (!DefineImage(*context, texture, specification) || data == nullptr)
        return;
    WriteCompressedImage(*context, texture, ImageRegion{image->face, level, 0, 0, 0, width, height, depth}, static_cast<const uint8_t *>(data),
                         static_cast<size_t>(imageSize));
}

// glCompressedTexSubImage2D and 3D: offsets multiples of 4, sizes multiples of 4 or reaching the level's edge.
void CompressedTexSubImage(int dimensions, GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height, GLsizei depth,
                           GLenum format, GLsizei imageSize, const void *data)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    std::optional<ImageTarget> image = FindImageTarget(*context, target, dimensions);
    if (!image || image->proxy) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (level < 0 || level >= MAX_TEXTURE_LEVELS) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    const TextureLevel &defined = image->texture->levels[image->face][level];
    if (!defined.defined || !defined.compressed || defined.internalFormat != format) {
        RecordError(*context, GL_INVALID_OPERATION);
        return;
    }
    bool aligned = x % 4 == 0 && y % 4 == 0 && (width % 4 == 0 || x + width == defined.width) && (height % 4 == 0 || y + height == defined.height);
    bool inside = x >= 0 && y >= 0 && z >= 0 && width >= 0 && height >= 0 && depth >= 0 && x + width <= defined.width && y + height <= defined.height
                  && z + depth <= defined.depth;
    if (!aligned || !inside) {
        RecordError(*context, aligned ? GL_INVALID_VALUE : GL_INVALID_OPERATION);
        return;
    }
    if (imageSize < 0 || static_cast<size_t>(imageSize) != CompressedBytes(defined.storage, width, height, depth)) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    WriteCompressedImage(*context, *image->texture, ImageRegion{image->face, level, x, y, z, width, height, depth}, static_cast<const uint8_t *>(data),
                         static_cast<size_t>(imageSize));
}

// --- Parameters

bool IsMinificationFilter(GLenum value)
{
    return value == GL_NEAREST || value == GL_LINEAR || value == GL_NEAREST_MIPMAP_NEAREST || value == GL_LINEAR_MIPMAP_NEAREST
           || value == GL_NEAREST_MIPMAP_LINEAR || value == GL_LINEAR_MIPMAP_LINEAR;
}

bool IsWrapMode(GLenum value)
{
    return value == GL_REPEAT || value == GL_CLAMP || value == GL_CLAMP_TO_EDGE || value == GL_CLAMP_TO_BORDER || value == GL_MIRRORED_REPEAT;
}

bool IsCompareFunction(GLenum value)
{
    return value >= GL_NEVER && value <= GL_ALWAYS;
}

// Sets a texture parameter from values (one, or four for the border colour); records the error of a bad name or value.
void SetTextureParameter(GLenum target, GLenum name, const GLfloat *values)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    TextureObject *texture = ParameterTexture(*context, target);
    if (texture == nullptr)
        return;
    bool rectangle = target == GL_TEXTURE_RECTANGLE_ARB;
    float value = values[0];
    auto asEnum = static_cast<GLenum>(value);
    GLenum error = GL_NO_ERROR;
    switch (name) {
    case GL_TEXTURE_MIN_FILTER:
        if (!IsMinificationFilter(asEnum) || (rectangle && asEnum != GL_NEAREST && asEnum != GL_LINEAR))
            error = GL_INVALID_ENUM;
        else
            texture->minFilter = asEnum;
        break;
    case GL_TEXTURE_MAG_FILTER:
        if (asEnum != GL_NEAREST && asEnum != GL_LINEAR)
            error = GL_INVALID_ENUM;
        else
            texture->magFilter = asEnum;
        break;
    case GL_TEXTURE_WRAP_S:
    case GL_TEXTURE_WRAP_T:
    case GL_TEXTURE_WRAP_R:
        if (!IsWrapMode(asEnum) || (rectangle && (asEnum == GL_REPEAT || asEnum == GL_MIRRORED_REPEAT))) {
            error = GL_INVALID_ENUM;
        } else {
            GLenum &wrap = name == GL_TEXTURE_WRAP_S ? texture->wrapS : name == GL_TEXTURE_WRAP_T ? texture->wrapT : texture->wrapR;
            wrap = asEnum;
        }
        break;
    case GL_TEXTURE_BORDER_COLOR:
        for (int channel = 0; channel < 4; channel++)
            texture->borderColor[channel] = std::clamp(values[channel], 0.0f, 1.0f);
        break;
    case GL_TEXTURE_PRIORITY:
        texture->priority = std::clamp(value, 0.0f, 1.0f);
        break;
    case GL_TEXTURE_MIN_LOD:
        texture->minLod = value;
        break;
    case GL_TEXTURE_MAX_LOD:
        texture->maxLod = value;
        break;
    case GL_TEXTURE_BASE_LEVEL:
    case GL_TEXTURE_MAX_LEVEL:
        if (value < 0.0f || (rectangle && name == GL_TEXTURE_BASE_LEVEL && value != 0.0f))
            error = GL_INVALID_VALUE;
        else if (name == GL_TEXTURE_BASE_LEVEL)
            texture->baseLevel = static_cast<GLint>(value);
        else
            texture->maxLevel = static_cast<GLint>(value);
        break;
    case GL_GENERATE_MIPMAP:
        texture->generateMipmap = value != 0.0f;
        break;
    case GL_TEXTURE_MAX_ANISOTROPY_EXT:
        if (value < 1.0f)
            error = GL_INVALID_VALUE;
        else
            texture->maxAnisotropy = std::min(value, MAX_TEXTURE_ANISOTROPY);
        break;
    case GL_TEXTURE_LOD_BIAS:
        texture->lodBias = value;
        break;
    case GL_DEPTH_TEXTURE_MODE:
        if (asEnum != GL_LUMINANCE && asEnum != GL_INTENSITY && asEnum != GL_ALPHA)
            error = GL_INVALID_ENUM;
        else
            texture->depthTextureMode = asEnum;
        break;
    case GL_TEXTURE_COMPARE_MODE:
        if (asEnum != GL_NONE && asEnum != GL_COMPARE_R_TO_TEXTURE)
            error = GL_INVALID_ENUM;
        else
            texture->compareMode = asEnum;
        break;
    case GL_TEXTURE_COMPARE_FUNC:
        if (!IsCompareFunction(asEnum))
            error = GL_INVALID_ENUM;
        else
            texture->compareFunction = asEnum;
        break;
    default:
        error = GL_INVALID_ENUM;
        break;
    }
    if (error != GL_NO_ERROR) {
        RecordError(*context, error);
        return;
    }
    TextureParametersChanged(*texture);
    MarkTexturesDirty(*context);
}

// A texture parameter's values, or false for a name that is not one.
bool TextureParameter(const TextureObject &texture, GLenum name, GLfloat *values, int *count)
{
    *count = 1;
    switch (name) {
    case GL_TEXTURE_MIN_FILTER:
        values[0] = static_cast<GLfloat>(texture.minFilter);
        return true;
    case GL_TEXTURE_MAG_FILTER:
        values[0] = static_cast<GLfloat>(texture.magFilter);
        return true;
    case GL_TEXTURE_WRAP_S:
        values[0] = static_cast<GLfloat>(texture.wrapS);
        return true;
    case GL_TEXTURE_WRAP_T:
        values[0] = static_cast<GLfloat>(texture.wrapT);
        return true;
    case GL_TEXTURE_WRAP_R:
        values[0] = static_cast<GLfloat>(texture.wrapR);
        return true;
    case GL_TEXTURE_BORDER_COLOR:
        std::copy(std::begin(texture.borderColor), std::end(texture.borderColor), values);
        *count = 4;
        return true;
    case GL_TEXTURE_PRIORITY:
        values[0] = texture.priority;
        return true;
    case GL_TEXTURE_RESIDENT:
        values[0] = 1.0f;
        return true;
    case GL_TEXTURE_MIN_LOD:
        values[0] = texture.minLod;
        return true;
    case GL_TEXTURE_MAX_LOD:
        values[0] = texture.maxLod;
        return true;
    case GL_TEXTURE_BASE_LEVEL:
        values[0] = static_cast<GLfloat>(texture.baseLevel);
        return true;
    case GL_TEXTURE_MAX_LEVEL:
        values[0] = static_cast<GLfloat>(texture.maxLevel);
        return true;
    case GL_GENERATE_MIPMAP:
        values[0] = texture.generateMipmap ? 1.0f : 0.0f;
        return true;
    case GL_TEXTURE_MAX_ANISOTROPY_EXT:
        values[0] = texture.maxAnisotropy;
        return true;
    case GL_TEXTURE_LOD_BIAS:
        values[0] = texture.lodBias;
        return true;
    case GL_DEPTH_TEXTURE_MODE:
        values[0] = static_cast<GLfloat>(texture.depthTextureMode);
        return true;
    case GL_TEXTURE_COMPARE_MODE:
        values[0] = static_cast<GLfloat>(texture.compareMode);
        return true;
    case GL_TEXTURE_COMPARE_FUNC:
        values[0] = static_cast<GLfloat>(texture.compareFunction);
        return true;
    default:
        return false;
    }
}

// A level's parameter (glGetTexLevelParameter), or false for a name that is not one.
bool LevelParameter(const TextureLevel &level, GLenum name, GLfloat *value)
{
    ChannelSizes sizes = level.defined ? ChannelSizesOf(level.storage, level.base) : ChannelSizes{0, 0, 0, 0, 0, 0};
    switch (name) {
    case GL_TEXTURE_WIDTH:
        *value = level.defined ? static_cast<GLfloat>(level.width + 2 * level.border) : 0.0f;
        return true;
    case GL_TEXTURE_HEIGHT:
        *value = level.defined ? static_cast<GLfloat>(level.height + (level.height > 1 ? 2 * level.border : 0)) : 0.0f;
        return true;
    case GL_TEXTURE_DEPTH:
        *value = level.defined ? static_cast<GLfloat>(level.depth) : 0.0f;
        return true;
    case GL_TEXTURE_INTERNAL_FORMAT:
        *value = static_cast<GLfloat>(level.internalFormat);
        return true;
    case GL_TEXTURE_BORDER:
        *value = static_cast<GLfloat>(level.border);
        return true;
    case GL_TEXTURE_RED_SIZE:
        *value = static_cast<GLfloat>(sizes.red);
        return true;
    case GL_TEXTURE_GREEN_SIZE:
        *value = static_cast<GLfloat>(sizes.green);
        return true;
    case GL_TEXTURE_BLUE_SIZE:
        *value = static_cast<GLfloat>(sizes.blue);
        return true;
    case GL_TEXTURE_ALPHA_SIZE:
        *value = static_cast<GLfloat>(sizes.alpha);
        return true;
    case GL_TEXTURE_LUMINANCE_SIZE:
        *value = static_cast<GLfloat>(sizes.luminance);
        return true;
    case GL_TEXTURE_INTENSITY_SIZE:
        *value = static_cast<GLfloat>(sizes.intensity);
        return true;
    case GL_TEXTURE_DEPTH_SIZE:
        *value = 0.0f;
        return true;
    case GL_TEXTURE_COMPRESSED:
        *value = level.defined && level.compressed ? 1.0f : 0.0f;
        return true;
    case GL_TEXTURE_COMPRESSED_IMAGE_SIZE:
        if (!level.defined || !level.compressed)
            return false;
        *value = static_cast<GLfloat>(CompressedBytes(level.storage, level.width, level.height, level.depth));
        return true;
    default:
        return false;
    }
}

// --- The texture environment

bool IsCombineSource(GLenum value)
{
    return value == GL_TEXTURE || value == GL_CONSTANT || value == GL_PRIMARY_COLOR || value == GL_PREVIOUS
           || (value >= GL_TEXTURE0 && value < GL_TEXTURE0 + TEXTURE_UNITS);
}

bool IsCombineFunction(GLenum value, bool rgb)
{
    if (value == GL_REPLACE || value == GL_MODULATE || value == GL_ADD || value == GL_ADD_SIGNED || value == GL_INTERPOLATE || value == GL_SUBTRACT)
        return true;
    return rgb && (value == GL_DOT3_RGB || value == GL_DOT3_RGBA || value == GL_DOT3_RGB_EXT || value == GL_DOT3_RGBA_EXT);
}

// The argument a GL_SOURCEn_* or GL_OPERANDn_* name sets: its function (RGB or alpha), its index, and whether it is the
// source; empty for another name.
struct ArgumentName {
    bool rgb;
    int index;
    bool source;
};

std::optional<ArgumentName> FindArgumentName(GLenum name)
{
    if (name >= GL_SOURCE0_RGB && name <= GL_SOURCE2_RGB)
        return ArgumentName{true, static_cast<int>(name - GL_SOURCE0_RGB), true};
    if (name >= GL_SOURCE0_ALPHA && name <= GL_SOURCE2_ALPHA)
        return ArgumentName{false, static_cast<int>(name - GL_SOURCE0_ALPHA), true};
    if (name >= GL_OPERAND0_RGB && name <= GL_OPERAND2_RGB)
        return ArgumentName{true, static_cast<int>(name - GL_OPERAND0_RGB), false};
    if (name >= GL_OPERAND0_ALPHA && name <= GL_OPERAND2_ALPHA)
        return ArgumentName{false, static_cast<int>(name - GL_OPERAND0_ALPHA), false};
    return std::nullopt;
}

void SetEnvironment(GLenum target, GLenum name, const GLfloat *values)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    TextureEnvironment &environment = context->state.texture.units[context->state.transform.activeTextureUnit].environment;
    TextureEnvironment before = environment;
    float value = values[0];
    auto asEnum = static_cast<GLenum>(value);
    GLenum error = GL_NO_ERROR;
    if (target == GL_TEXTURE_FILTER_CONTROL) {
        if (name == GL_TEXTURE_LOD_BIAS)
            environment.lodBias = value;
        else
            error = GL_INVALID_ENUM;
    } else if (target == GL_TEXTURE_SHADER_NV) {
        // NV_texture_shader's (texture_shader.cpp).
        error = SetTextureShaderEnvironment(*context, name, values);
    } else if (target == GL_POINT_SPRITE_ARB) {
        // The point state's (points_lines_polygons.cpp).
        if (name == GL_COORD_REPLACE_ARB)
            static_cast<void>(SetPointSpriteCoordinateReplace(*context, context->state.transform.activeTextureUnit, value != 0.0f ? GL_TRUE : GL_FALSE));
        else
            error = GL_INVALID_ENUM;
    } else if (target != GL_TEXTURE_ENV) {
        error = GL_INVALID_ENUM;
    } else if (std::optional<ArgumentName> argument = FindArgumentName(name)) {
        CombineArgument &slot = (argument->rgb ? environment.rgb : environment.alpha).arguments[argument->index];
        bool validOperand = asEnum == GL_SRC_ALPHA || asEnum == GL_ONE_MINUS_SRC_ALPHA
                            || (argument->rgb && (asEnum == GL_SRC_COLOR || asEnum == GL_ONE_MINUS_SRC_COLOR));
        if (argument->source ? !IsCombineSource(asEnum) : !validOperand)
            error = GL_INVALID_ENUM;
        else if (argument->source)
            slot.source = asEnum;
        else
            slot.operand = asEnum;
    } else {
        switch (name) {
        case GL_TEXTURE_ENV_MODE:
            // NV_texture_shader adds GL_NONE.
            if (asEnum != GL_MODULATE && asEnum != GL_DECAL && asEnum != GL_BLEND && asEnum != GL_REPLACE && asEnum != GL_ADD && asEnum != GL_COMBINE
                && asEnum != GL_NONE)
                error = GL_INVALID_ENUM;
            else
                environment.mode = asEnum;
            break;
        case GL_TEXTURE_ENV_COLOR:
            for (int channel = 0; channel < 4; channel++)
                environment.color[channel] = std::clamp(values[channel], 0.0f, 1.0f);
            break;
        case GL_COMBINE_RGB:
        case GL_COMBINE_ALPHA:
            if (!IsCombineFunction(asEnum, name == GL_COMBINE_RGB))
                error = GL_INVALID_ENUM;
            else
                (name == GL_COMBINE_RGB ? environment.rgb : environment.alpha).function = asEnum;
            break;
        case GL_RGB_SCALE:
        case GL_ALPHA_SCALE:
            if (value != 1.0f && value != 2.0f && value != 4.0f)
                error = GL_INVALID_VALUE;
            else
                (name == GL_RGB_SCALE ? environment.rgb : environment.alpha).scale = value;
            break;
        default:
            error = GL_INVALID_ENUM;
            break;
        }
    }
    if (error != GL_NO_ERROR) {
        RecordError(*context, error);
        return;
    }
    // GL_TEXTURE_ENV's values are the combiners' alone (texture/environment.cpp); a value the unit has changes nothing.
    if (target == GL_TEXTURE_ENV) {
        if (environment != before) {
            context->MarkDirty(Dirty::COMBINERS);
            context->state.texture.units[context->state.transform.activeTextureUnit].environmentHash = EnvironmentHash(environment);
        }
        return;
    }
    MarkTexturesDirty(*context);
}

// An environment value (glGetTexEnv) of the active unit, or false for a name that is not one.
bool EnvironmentValue(const Context &context, GLenum target, GLenum name, GLfloat *values)
{
    int unit = context.state.transform.activeTextureUnit;
    const TextureEnvironment &environment = context.state.texture.units[unit].environment;
    if (target == GL_TEXTURE_FILTER_CONTROL && name == GL_TEXTURE_LOD_BIAS) {
        values[0] = environment.lodBias;
        return true;
    }
    if (target == GL_POINT_SPRITE_ARB && name == GL_COORD_REPLACE_ARB) {
        values[0] = context.state.fixedFunction.points.coordinateReplace[unit] ? 1.0f : 0.0f;
        return true;
    }
    if (target == GL_TEXTURE_SHADER_NV)
        return TextureShaderEnvironmentValue(context, name, values);
    if (target != GL_TEXTURE_ENV)
        return false;
    if (std::optional<ArgumentName> argument = FindArgumentName(name)) {
        const CombineArgument &slot = (argument->rgb ? environment.rgb : environment.alpha).arguments[argument->index];
        values[0] = static_cast<GLfloat>(argument->source ? slot.source : slot.operand);
        return true;
    }
    switch (name) {
    case GL_TEXTURE_ENV_MODE:
        values[0] = static_cast<GLfloat>(environment.mode);
        return true;
    case GL_TEXTURE_ENV_COLOR:
        std::copy(std::begin(environment.color), std::end(environment.color), values);
        return true;
    case GL_COMBINE_RGB:
        values[0] = static_cast<GLfloat>(environment.rgb.function);
        return true;
    case GL_COMBINE_ALPHA:
        values[0] = static_cast<GLfloat>(environment.alpha.function);
        return true;
    case GL_RGB_SCALE:
        values[0] = environment.rgb.scale;
        return true;
    case GL_ALPHA_SCALE:
        values[0] = environment.alpha.scale;
        return true;
    default:
        return false;
    }
}

// --- Palettes

// The palette (and its use) a glColorTable target names, or null for another target (proxies: no palette).
struct PaletteTarget {
    Palette *palette;
    GpuUse *use;
    bool proxy;
};

std::optional<PaletteTarget> FindPaletteTarget(Context &context, GLenum target)
{
    if (target == GL_SHARED_TEXTURE_PALETTE_EXT)
        return PaletteTarget{&context.objects.sharedPalette, &context.objects.sharedPaletteUse, false};
    if (target == GL_PROXY_TEXTURE_1D || target == GL_PROXY_TEXTURE_2D || target == GL_PROXY_TEXTURE_3D || target == GL_PROXY_TEXTURE_CUBE_MAP)
        return PaletteTarget{nullptr, nullptr, true};
    std::optional<TextureTarget> kind = FindTextureTarget(target);
    if (!kind || *kind == TextureTarget::RECTANGLE)
        return std::nullopt;
    TextureObject &texture = BoundTexture(context, *kind);
    return PaletteTarget{&texture.palette, &texture.paletteUse, false};
}

void ColorTable(GLenum target, GLenum internalFormat, GLsizei width, GLenum format, GLenum type, const void *table)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    std::optional<PaletteTarget> palette = FindPaletteTarget(*context, target);
    std::optional<InternalFormat> internal = FindInternalFormat(internalFormat, format, type, false);
    if (!palette || !IsValidPixelFormat(format, type) || format == GL_COLOR_INDEX) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (!internal || internal->storage == Storage::INDEX8) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (!IsPowerOfTwo(width) || width > PALETTE_ENTRIES) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    if (palette->proxy || table == nullptr)
        return;
    palette->palette->internalFormat = internalFormat;
    PixelLayout layout = LayoutOf(context->state.pixelStore.unpack, table, width, 1, format, type);
    static_cast<void>(WritePalette(*context, *palette->palette, *palette->use, width, 0, width, layout, format, type));
}

void ColorSubTable(GLenum target, GLsizei start, GLsizei count, GLenum format, GLenum type, const void *data)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    std::optional<PaletteTarget> palette = FindPaletteTarget(*context, target);
    if (!palette || palette->proxy || !IsValidPixelFormat(format, type) || format == GL_COLOR_INDEX) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (start < 0 || count < 0 || start + count > palette->palette->size) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    if (data == nullptr || count == 0)
        return;
    PixelLayout layout = LayoutOf(context->state.pixelStore.unpack, data, count, 1, format, type);
    static_cast<void>(WritePalette(*context, *palette->palette, *palette->use, palette->palette->size, start, count, layout, format, type));
}

// --- Texture objects

void BindTextureObject(GLenum target, GLuint name)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    std::optional<TextureTarget> kind = FindTextureTarget(target);
    if (!kind) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    ObjectTables &objects = context->objects;
    TextureObject *texture = objects.defaultTextures[static_cast<int>(*kind)].get();
    if (name != 0) {
        TextureObject *&recent = objects.recentTextures[name % ObjectTables::RECENT_TEXTURES];
        if (recent == nullptr || recent->name != name) {
            std::unique_ptr<TextureObject> &slot = objects.textures[name];
            if (!slot) {
                slot = std::make_unique<TextureObject>();
                slot->name = name;
                slot->target = target;
            }
            recent = slot.get();
        }
        if (recent->target != target) {
            RecordError(*context, GL_INVALID_OPERATION);
            return;
        }
        texture = recent;
    }
    int unit = context->state.transform.activeTextureUnit;
    TextureObject *&bound = context->state.texture.units[unit].bound[static_cast<int>(*kind)];
    if (bound == texture)
        return;
    bound = texture;
    // Only the unit's stage goes again (emit/emit_textures.h ResolveTextureBindings).
    context->MarkDirty(Dirty::TEXTURE_BINDINGS);
    context->reboundStages = static_cast<uint8_t>(context->reboundStages | (1u << unit));
}

// Keeps the code that uploaded a texture's base image with it (uploadCallSite), for the profiler's resources.
void NoteUpload(Context *context, GLenum target, GLint level)
{
    if (context == nullptr || level != 0 || uploadCallSite == 0)
        return;
    if (std::optional<TextureTarget> found = FindTextureTarget(target))
        BoundTexture(*context, *found).uploadSite = uploadCallSite;
}

}  // namespace

// --- Capabilities and state queries (api.h, state_value.h)

bool SetTextureCapability(Context &context, GLenum capability, bool enabled)
{
    if (capability == GL_SHARED_TEXTURE_PALETTE_EXT) {
        context.state.texture.sharedPalette = enabled;
        MarkTexturesDirty(context);
        return true;
    }
    std::optional<TextureTarget> target = FindTextureTarget(capability);
    if (!target)
        return false;
    uint8_t &targets = context.state.texture.units[context.state.transform.activeTextureUnit].enabledTargets;
    auto bit = static_cast<uint8_t>(1u << static_cast<int>(*target));
    auto changed = enabled ? static_cast<uint8_t>(targets | bit) : static_cast<uint8_t>(targets & ~bit);
    if (changed == targets)
        return true;
    targets = changed;
    // Only the unit's stage goes again, as for glBindTexture (emit/emit_textures.h ResolveTextureBindings): titles turn
    // units on and off around each batch.
    context.MarkDirty(Dirty::TEXTURE_BINDINGS);
    context.reboundStages = static_cast<uint8_t>(context.reboundStages | (1u << context.state.transform.activeTextureUnit));
    return true;
}

bool IsTextureCapabilityEnabled(const Context &context, GLenum capability, bool *enabled)
{
    if (capability == GL_SHARED_TEXTURE_PALETTE_EXT) {
        *enabled = context.state.texture.sharedPalette;
        return true;
    }
    std::optional<TextureTarget> target = FindTextureTarget(capability);
    if (!target)
        return false;
    *enabled = (context.state.texture.units[context.state.transform.activeTextureUnit].enabledTargets & (1u << static_cast<int>(*target))) != 0;
    return true;
}

bool QueryTextureState(Context &context, GLenum name, StateValue &value)
{
    int unit = context.state.transform.activeTextureUnit;
    const TextureUnit &state = context.state.texture.units[unit];
    const PixelStore &unpack = context.state.pixelStore.unpack;
    const PixelStore &pack = context.state.pixelStore.pack;
    if (std::optional<TextureTarget> target = FindTextureTarget(name == GL_TEXTURE_BINDING_1D              ? GL_TEXTURE_1D
                                                                : name == GL_TEXTURE_BINDING_2D            ? GL_TEXTURE_2D
                                                                : name == GL_TEXTURE_BINDING_3D            ? GL_TEXTURE_3D
                                                                : name == GL_TEXTURE_BINDING_RECTANGLE_ARB ? GL_TEXTURE_RECTANGLE_ARB
                                                                : name == GL_TEXTURE_BINDING_CUBE_MAP      ? GL_TEXTURE_CUBE_MAP
                                                                                                           : 0)) {
        value.Set(Kind::INTEGER, {static_cast<double>(state.bound[static_cast<int>(*target)]->name)});
        return true;
    }
    switch (name) {
    case GL_ACTIVE_TEXTURE:
        value.Set(Kind::INTEGER, {static_cast<double>(GL_TEXTURE0 + unit)});
        return true;
    case GL_CLIENT_ACTIVE_TEXTURE:
        value.Set(Kind::INTEGER, {static_cast<double>(GL_TEXTURE0 + context.state.arrays.clientActiveUnit)});
        return true;
    case GL_MAX_3D_TEXTURE_SIZE:
        value.Set(Kind::INTEGER, {MAX_3D_TEXTURE_SIZE});
        return true;
    case GL_MAX_CUBE_MAP_TEXTURE_SIZE:
        value.Set(Kind::INTEGER, {MAX_CUBE_MAP_TEXTURE_SIZE});
        return true;
    case GL_MAX_RECTANGLE_TEXTURE_SIZE_ARB:
        value.Set(Kind::INTEGER, {MAX_RECTANGLE_TEXTURE_SIZE});
        return true;
    case GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT:
        value.Set(Kind::FLOAT, {MAX_TEXTURE_ANISOTROPY});
        return true;
    case GL_MAX_TEXTURE_LOD_BIAS:
        value.Set(Kind::FLOAT, {MAX_TEXTURE_LOD_BIAS});
        return true;
    case GL_NUM_COMPRESSED_TEXTURE_FORMATS:
        value.Set(Kind::INTEGER, {4});
        return true;
    case GL_COMPRESSED_TEXTURE_FORMATS:
        value.Set(Kind::INTEGER, {GL_COMPRESSED_RGB_S3TC_DXT1_EXT, GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, GL_COMPRESSED_RGBA_S3TC_DXT3_EXT,
                                  GL_COMPRESSED_RGBA_S3TC_DXT5_EXT});
        return true;
    case GL_CURRENT_TEXTURE_COORDS: {
        const GLfloat *coordinates = context.state.current.textureCoordinates[unit];
        value.Set(Kind::FLOAT, {coordinates[0], coordinates[1], coordinates[2], coordinates[3]});
        return true;
    }
    case GL_UNPACK_ROW_LENGTH:
        value.Set(Kind::INTEGER, {static_cast<double>(unpack.rowLength)});
        return true;
    case GL_UNPACK_IMAGE_HEIGHT:
        value.Set(Kind::INTEGER, {static_cast<double>(unpack.imageHeight)});
        return true;
    case GL_UNPACK_SKIP_ROWS:
        value.Set(Kind::INTEGER, {static_cast<double>(unpack.skipRows)});
        return true;
    case GL_UNPACK_SKIP_PIXELS:
        value.Set(Kind::INTEGER, {static_cast<double>(unpack.skipPixels)});
        return true;
    case GL_UNPACK_SKIP_IMAGES:
        value.Set(Kind::INTEGER, {static_cast<double>(unpack.skipImages)});
        return true;
    case GL_UNPACK_ALIGNMENT:
        value.Set(Kind::INTEGER, {static_cast<double>(unpack.alignment)});
        return true;
    case GL_UNPACK_SWAP_BYTES:
        value.Set(Kind::BOOLEAN, {unpack.swapBytes ? 1.0 : 0.0});
        return true;
    case GL_UNPACK_LSB_FIRST:
        value.Set(Kind::BOOLEAN, {unpack.lsbFirst ? 1.0 : 0.0});
        return true;
    case GL_PACK_ROW_LENGTH:
        value.Set(Kind::INTEGER, {static_cast<double>(pack.rowLength)});
        return true;
    case GL_PACK_IMAGE_HEIGHT:
        value.Set(Kind::INTEGER, {static_cast<double>(pack.imageHeight)});
        return true;
    case GL_PACK_SKIP_ROWS:
        value.Set(Kind::INTEGER, {static_cast<double>(pack.skipRows)});
        return true;
    case GL_PACK_SKIP_PIXELS:
        value.Set(Kind::INTEGER, {static_cast<double>(pack.skipPixels)});
        return true;
    case GL_PACK_SKIP_IMAGES:
        value.Set(Kind::INTEGER, {static_cast<double>(pack.skipImages)});
        return true;
    case GL_PACK_ALIGNMENT:
        value.Set(Kind::INTEGER, {static_cast<double>(pack.alignment)});
        return true;
    case GL_PACK_SWAP_BYTES:
        value.Set(Kind::BOOLEAN, {pack.swapBytes ? 1.0 : 0.0});
        return true;
    case GL_PACK_LSB_FIRST:
        value.Set(Kind::BOOLEAN, {pack.lsbFirst ? 1.0 : 0.0});
        return true;
    default:
        return false;
    }
}

// --- Texture objects

extern "C" void APIENTRY glGenTextures(GLsizei count, GLuint *names)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (count < 0) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        ObjectTables &objects = context->objects;
        for (GLsizei index = 0; index < count; index++) {
            while (objects.nextTextureName == 0 || objects.textures.contains(objects.nextTextureName))
                objects.nextTextureName++;
            names[index] = objects.nextTextureName++;
            objects.textures[names[index]] = nullptr;
        }
    });
}

extern "C" void APIENTRY glDeleteTextures(GLsizei count, const GLuint *names)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (count < 0) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    ObjectTables &objects = context->objects;
    for (GLsizei index = 0; index < count; index++) {
        auto found = objects.textures.find(names[index]);
        if (names[index] == 0 || found == objects.textures.end())
            continue;
        if (TextureObject *texture = found->second.get()) {
            // Bound textures revert to the defaults (GL 1.5 §3.8.12).
            for (TextureUnit &unit : context->state.texture.units) {
                for (int target = 0; target < TEXTURE_TARGETS; target++) {
                    if (unit.bound[target] == texture)
                        unit.bound[target] = objects.defaultTextures[target].get();
                }
            }
            for (TextureObject *&stage : objects.stageTextures) {
                if (stage == texture)
                    stage = nullptr;
            }
            TextureObject *&recent = objects.recentTextures[texture->name % ObjectTables::RECENT_TEXTURES];
            if (recent == texture)
                recent = nullptr;
            // Framebuffer objects drawing into it lose the attachment.
            DetachTexture(*context, *texture);
            FreeTexture(*context, *texture);
        }
        objects.textures.erase(found);
    }
    MarkTexturesDirty(*context);
}

extern "C" void APIENTRY glBindTexture(GLenum target, GLuint name)
{
    GuardAllocations([&] {
        if (RecordInList([=] { glBindTexture(target, name); }))
            return;
        BindTextureObject(target, name);
    });
}

extern "C" GLboolean APIENTRY glIsTexture(GLuint name)
{
    Context *context = ContextForCommand();
    if (context == nullptr || name == 0)
        return GL_FALSE;
    auto found = context->objects.textures.find(name);
    return found != context->objects.textures.end() && found->second ? GL_TRUE : GL_FALSE;
}

// Every texture is in GPU memory (there is only one memory).
extern "C" GLboolean APIENTRY glAreTexturesResident(GLsizei count, const GLuint *names, GLboolean *residences)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return GL_FALSE;
    if (count < 0) {
        RecordError(*context, GL_INVALID_VALUE);
        return GL_FALSE;
    }
    for (GLsizei index = 0; index < count; index++) {
        if (names[index] == 0 || glIsTexture(names[index]) == GL_FALSE) {
            RecordError(*context, GL_INVALID_VALUE);
            return GL_FALSE;
        }
    }
    static_cast<void>(residences);
    return GL_TRUE;
}

extern "C" void APIENTRY glPrioritizeTextures(GLsizei count, const GLuint *names, const GLclampf *priorities)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (count < 0) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    for (GLsizei index = 0; index < count; index++) {
        auto found = context->objects.textures.find(names[index]);
        if (found != context->objects.textures.end() && found->second)
            found->second->priority = std::clamp(priorities[index], 0.0f, 1.0f);
    }
}

extern "C" void APIENTRY glActiveTexture(GLenum texture)
{
    if (RecordInList([=] { glActiveTexture(texture); }))
        return;
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (texture < GL_TEXTURE0 || texture >= GL_TEXTURE0 + TEXTURE_UNITS) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    context->state.transform.activeTextureUnit = static_cast<int>(texture - GL_TEXTURE0);
}

extern "C" void APIENTRY glActiveTextureARB(GLenum texture)
{
    glActiveTexture(texture);
}

// --- Images

extern "C" void APIENTRY glTexImage1D(GLenum target, GLint level, GLint internalFormat, GLsizei width, GLint border, GLenum format, GLenum type,
                                      const void *pixels)
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && target != GL_PROXY_TEXTURE_1D
            && RecordImage(*context, width, 1, 1, format, type, pixels, [=](const void *data) {
                   glTexImage1D(target, level, internalFormat, width, border, format, type, data);
               }))
            return;
        TexImage(1, target, level, internalFormat, width, 1, 1, border, format, type, pixels);
    });
}

extern "C" void APIENTRY glTexImage2D(GLenum target, GLint level, GLint internalFormat, GLsizei width, GLsizei height, GLint border, GLenum format,
                                      GLenum type, const void *pixels)
{
    UploadCallSite callSite(__builtin_return_address(0));
    GuardAllocations([&] {
        Context *context = CurrentContext();
        bool proxy = target == GL_PROXY_TEXTURE_2D || target == GL_PROXY_TEXTURE_CUBE_MAP || target == GL_PROXY_TEXTURE_RECTANGLE_ARB;
        if (context != nullptr && !proxy && RecordImage(*context, width, height, 1, format, type, pixels, [=](const void *data) {
                glTexImage2D(target, level, internalFormat, width, height, border, format, type, data);
            }))
            return;
        TexImage(2, target, level, internalFormat, width, height, 1, border, format, type, pixels);
        NoteUpload(context, target, level);
    });
}

extern "C" void APIENTRY glTexImage3D(GLenum target, GLint level, GLint internalFormat, GLsizei width, GLsizei height, GLsizei depth, GLint border,
                                      GLenum format, GLenum type, const void *pixels)
{
    UploadCallSite callSite(__builtin_return_address(0));
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && target != GL_PROXY_TEXTURE_3D && RecordImage(*context, width, height, depth, format, type, pixels, [=](const void *data) {
                glTexImage3D(target, level, internalFormat, width, height, depth, border, format, type, data);
            }))
            return;
        TexImage(3, target, level, internalFormat, width, height, depth, border, format, type, pixels);
        NoteUpload(context, target, level);
    });
}

extern "C" void APIENTRY glTexImage3DEXT(GLenum target, GLint level, GLenum internalFormat, GLsizei width, GLsizei height, GLsizei depth, GLint border,
                                         GLenum format, GLenum type, const void *pixels)
{
    glTexImage3D(target, level, static_cast<GLint>(internalFormat), width, height, depth, border, format, type, pixels);
}

extern "C" void APIENTRY glTexSubImage1D(GLenum target, GLint level, GLint x, GLsizei width, GLenum format, GLenum type, const void *pixels)
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && RecordImage(*context, width, 1, 1, format, type, pixels, [=](const void *data) {
                glTexSubImage1D(target, level, x, width, format, type, data);
            }))
            return;
        TexSubImage(1, target, level, x, 0, 0, width, 1, 1, format, type, pixels);
    });
}

extern "C" void APIENTRY glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type,
                                         const void *pixels)
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && RecordImage(*context, width, height, 1, format, type, pixels, [=](const void *data) {
                glTexSubImage2D(target, level, x, y, width, height, format, type, data);
            }))
            return;
        TexSubImage(2, target, level, x, y, 0, width, height, 1, format, type, pixels);
    });
}

extern "C" void APIENTRY glTexSubImage3D(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height, GLsizei depth,
                                         GLenum format, GLenum type, const void *pixels)
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && RecordImage(*context, width, height, depth, format, type, pixels, [=](const void *data) {
                glTexSubImage3D(target, level, x, y, z, width, height, depth, format, type, data);
            }))
            return;
        TexSubImage(3, target, level, x, y, z, width, height, depth, format, type, pixels);
    });
}

extern "C" void APIENTRY glTexSubImage3DEXT(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height, GLsizei depth,
                                            GLenum format, GLenum type, const void *pixels)
{
    glTexSubImage3D(target, level, x, y, z, width, height, depth, format, type, pixels);
}

extern "C" void APIENTRY glCopyTexImage1D(GLenum target, GLint level, GLenum internalFormat, GLint x, GLint y, GLsizei width, GLint border)
{
    GuardAllocations([&] {
        if (RecordInList([=] { glCopyTexImage1D(target, level, internalFormat, x, y, width, border); }))
            return;
        CopyTexImage(1, target, level, internalFormat, x, y, width, 1, border);
    });
}

extern "C" void APIENTRY glCopyTexImage2D(GLenum target, GLint level, GLenum internalFormat, GLint x, GLint y, GLsizei width, GLsizei height,
                                          GLint border)
{
    GuardAllocations([&] {
        if (RecordInList([=] { glCopyTexImage2D(target, level, internalFormat, x, y, width, height, border); }))
            return;
        CopyTexImage(2, target, level, internalFormat, x, y, width, height, border);
    });
}

extern "C" void APIENTRY glCopyTexSubImage1D(GLenum target, GLint level, GLint xOffset, GLint x, GLint y, GLsizei width)
{
    GuardAllocations([&] {
        if (RecordInList([=] { glCopyTexSubImage1D(target, level, xOffset, x, y, width); }))
            return;
        CopyTexSubImage(1, target, level, xOffset, 0, 0, x, y, width, 1);
    });
}

extern "C" void APIENTRY glCopyTexSubImage2D(GLenum target, GLint level, GLint xOffset, GLint yOffset, GLint x, GLint y, GLsizei width, GLsizei height)
{
    GuardAllocations([&] {
        if (RecordInList([=] { glCopyTexSubImage2D(target, level, xOffset, yOffset, x, y, width, height); }))
            return;
        CopyTexSubImage(2, target, level, xOffset, yOffset, 0, x, y, width, height);
    });
}

extern "C" void APIENTRY glCopyTexSubImage3D(GLenum target, GLint level, GLint xOffset, GLint yOffset, GLint zOffset, GLint x, GLint y, GLsizei width,
                                             GLsizei height)
{
    GuardAllocations([&] {
        if (RecordInList([=] { glCopyTexSubImage3D(target, level, xOffset, yOffset, zOffset, x, y, width, height); }))
            return;
        CopyTexSubImage(3, target, level, xOffset, yOffset, zOffset, x, y, width, height);
    });
}

// --- Compressed images

// 1D compressed textures: S3TC has none.
extern "C" void APIENTRY glCompressedTexImage1D(GLenum target, GLint level, GLenum internalFormat, GLsizei width, GLint border, GLsizei imageSize,
                                                const void *data)
{
    GuardAllocations([&] {
        static_cast<void>(target);
        static_cast<void>(level);
        static_cast<void>(internalFormat);
        static_cast<void>(width);
        static_cast<void>(border);
        static_cast<void>(imageSize);
        static_cast<void>(data);
        if (Context *context = ContextForCommand())
            RecordError(*context, GL_INVALID_ENUM);
    });
}

extern "C" void APIENTRY glCompressedTexImage2D(GLenum target, GLint level, GLenum internalFormat, GLsizei width, GLsizei height, GLint border,
                                                GLsizei imageSize, const void *data)
{
    UploadCallSite callSite(__builtin_return_address(0));
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && target != GL_PROXY_TEXTURE_2D && target != GL_PROXY_TEXTURE_CUBE_MAP
            && RecordCompressedImage(*context, imageSize, data, [=](const void *bytes) {
                   glCompressedTexImage2D(target, level, internalFormat, width, height, border, imageSize, bytes);
               }))
            return;
        CompressedTexImage(2, target, level, internalFormat, width, height, 1, border, imageSize, data);
        NoteUpload(context, target, level);
    });
}

extern "C" void APIENTRY glCompressedTexImage3D(GLenum target, GLint level, GLenum internalFormat, GLsizei width, GLsizei height, GLsizei depth,
                                                GLint border, GLsizei imageSize, const void *data)
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && target != GL_PROXY_TEXTURE_3D && RecordCompressedImage(*context, imageSize, data, [=](const void *bytes) {
                glCompressedTexImage3D(target, level, internalFormat, width, height, depth, border, imageSize, bytes);
            }))
            return;
        CompressedTexImage(3, target, level, internalFormat, width, height, depth, border, imageSize, data);
    });
}

extern "C" void APIENTRY glCompressedTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format,
                                                   GLsizei imageSize, const void *data)
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && RecordCompressedImage(*context, imageSize, data, [=](const void *bytes) {
                glCompressedTexSubImage2D(target, level, x, y, width, height, format, imageSize, bytes);
            }))
            return;
        CompressedTexSubImage(2, target, level, x, y, 0, width, height, 1, format, imageSize, data);
    });
}

extern "C" void APIENTRY glCompressedTexSubImage3D(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height, GLsizei depth,
                                                   GLenum format, GLsizei imageSize, const void *data)
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && RecordCompressedImage(*context, imageSize, data, [=](const void *bytes) {
                glCompressedTexSubImage3D(target, level, x, y, z, width, height, depth, format, imageSize, bytes);
            }))
            return;
        CompressedTexSubImage(3, target, level, x, y, z, width, height, depth, format, imageSize, data);
    });
}

extern "C" void APIENTRY glCompressedTexImage2DARB(GLenum target, GLint level, GLenum internalFormat, GLsizei width, GLsizei height, GLint border,
                                                   GLsizei imageSize, const void *data)
{
    glCompressedTexImage2D(target, level, internalFormat, width, height, border, imageSize, data);
}

extern "C" void APIENTRY glCompressedTexImage3DARB(GLenum target, GLint level, GLenum internalFormat, GLsizei width, GLsizei height, GLsizei depth,
                                                   GLint border, GLsizei imageSize, const void *data)
{
    glCompressedTexImage3D(target, level, internalFormat, width, height, depth, border, imageSize, data);
}

extern "C" void APIENTRY glCompressedTexSubImage2DARB(GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format,
                                                      GLsizei imageSize, const void *data)
{
    glCompressedTexSubImage2D(target, level, x, y, width, height, format, imageSize, data);
}

extern "C" void APIENTRY glCompressedTexSubImage3DARB(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height,
                                                      GLsizei depth, GLenum format, GLsizei imageSize, const void *data)
{
    glCompressedTexSubImage3D(target, level, x, y, z, width, height, depth, format, imageSize, data);
}

extern "C" void APIENTRY glGetCompressedTexImage(GLenum target, GLint level, void *image)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        std::optional<ImageTarget> found = FindImageTarget(*context, target, target == GL_TEXTURE_3D ? 3 : 2);
        if (!found || found->proxy) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        if (level < 0 || level >= MAX_TEXTURE_LEVELS) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        if (!found->texture->levels[found->face][level].compressed) {
            RecordError(*context, GL_INVALID_OPERATION);
            return;
        }
        std::vector<uint8_t> blocks = ReadCompressedImage(*context, *found->texture, found->face, level);
        if (image != nullptr)
            std::memcpy(image, blocks.data(), blocks.size());
    });
}

extern "C" void APIENTRY glGetCompressedTexImageARB(GLenum target, GLint level, void *image)
{
    glGetCompressedTexImage(target, level, image);
}

extern "C" void APIENTRY glGetTexImage(GLenum target, GLint level, GLenum format, GLenum type, void *pixels)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        std::optional<ImageTarget> found = FindImageTarget(*context, target, target == GL_TEXTURE_1D ? 1 : target == GL_TEXTURE_3D ? 3 : 2);
        if (!found || found->proxy) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        if (level < 0 || level >= MAX_TEXTURE_LEVELS) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        const TextureLevel &image = found->texture->levels[found->face][level];
        if (!image.defined || pixels == nullptr)
            return;
        std::vector<uint8_t> rgba = ReadImage(*context, *found->texture, found->face, level);
        PixelLayout layout = LayoutOf(context->state.pixelStore.pack, pixels, image.width, image.height, format, type);
        auto *destination = const_cast<uint8_t *>(layout.pixels);
        for (GLsizei slice = 0; slice < image.depth; slice++) {
            for (GLsizei row = 0; row < image.height; row++) {
                const uint8_t *from = rgba.data() + (static_cast<size_t>(slice) * image.height + row) * static_cast<size_t>(image.width) * 4;
                uint8_t *to = destination + static_cast<size_t>(slice) * layout.imageBytes + static_cast<size_t>(row) * layout.rowBytes;
                if (!PackRow(from, static_cast<uint32_t>(image.width), format, type, to)) {
                    RecordError(*context, GL_INVALID_ENUM);
                    return;
                }
            }
        }
    });
}

// --- Parameters

extern "C" void APIENTRY glTexParameterf(GLenum target, GLenum name, GLfloat value)
{
    if (RecordInList([=] { glTexParameterf(target, name, value); }))
        return;
    if (name == GL_TEXTURE_BORDER_COLOR) {
        if (Context *context = CurrentContext())
            RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    const GLfloat values[4] = {value, 0.0f, 0.0f, 0.0f};
    SetTextureParameter(target, name, values);
}

extern "C" void APIENTRY glTexParameteri(GLenum target, GLenum name, GLint value)
{
    glTexParameterf(target, name, static_cast<GLfloat>(value));
}

extern "C" void APIENTRY glTexParameterfv(GLenum target, GLenum name, const GLfloat *values)
{
    std::array<GLfloat, 4> copy = {values[0], 0.0f, 0.0f, 0.0f};
    if (name == GL_TEXTURE_BORDER_COLOR)
        copy = {values[0], values[1], values[2], values[3]};
    if (RecordInList([=] { glTexParameterfv(target, name, copy.data()); }))
        return;
    SetTextureParameter(target, name, copy.data());
}

extern "C" void APIENTRY glTexParameteriv(GLenum target, GLenum name, const GLint *values)
{
    // Integer colours map 0 to the largest integer onto 0 to 1 (GL 1.5 §6.1.2).
    std::array<GLfloat, 4> copy = {static_cast<GLfloat>(values[0]), 0.0f, 0.0f, 0.0f};
    if (name == GL_TEXTURE_BORDER_COLOR) {
        for (int channel = 0; channel < 4; channel++)
            copy[static_cast<size_t>(channel)] = static_cast<GLfloat>(values[channel] / 2147483647.0);
    }
    glTexParameterfv(target, name, copy.data());
}

extern "C" void APIENTRY glGetTexParameterfv(GLenum target, GLenum name, GLfloat *values)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    TextureObject *texture = ParameterTexture(*context, target);
    int count = 0;
    if (texture != nullptr && !TextureParameter(*texture, name, values, &count))
        RecordError(*context, GL_INVALID_ENUM);
}

extern "C" void APIENTRY glGetTexParameteriv(GLenum target, GLenum name, GLint *values)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    TextureObject *texture = ParameterTexture(*context, target);
    GLfloat floats[4];
    int count = 0;
    if (texture == nullptr)
        return;
    if (!TextureParameter(*texture, name, floats, &count)) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    for (int index = 0; index < count; index++) {
        bool color = name == GL_TEXTURE_BORDER_COLOR;
        values[index] = color ? static_cast<GLint>(std::lround(floats[index] * 2147483647.0)) : static_cast<GLint>(std::lround(floats[index]));
    }
}

extern "C" void APIENTRY glGetTexLevelParameterfv(GLenum target, GLint level, GLenum name, GLfloat *value)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    std::optional<ImageTarget> found = FindImageTarget(*context, target, target == GL_TEXTURE_1D || target == GL_PROXY_TEXTURE_1D   ? 1
                                                                         : target == GL_TEXTURE_3D || target == GL_PROXY_TEXTURE_3D ? 3
                                                                                                                                    : 2);
    if (!found) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (level < 0 || level >= MAX_TEXTURE_LEVELS) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    if (!LevelParameter(found->texture->levels[found->face][level], name, value))
        RecordError(*context, name == GL_TEXTURE_COMPRESSED_IMAGE_SIZE ? GL_INVALID_OPERATION : GL_INVALID_ENUM);
}

extern "C" void APIENTRY glGetTexLevelParameteriv(GLenum target, GLint level, GLenum name, GLint *value)
{
    GLfloat number = 0.0f;
    glGetTexLevelParameterfv(target, level, name, &number);
    *value = static_cast<GLint>(number);
}

// --- The texture environment

extern "C" void APIENTRY glTexEnvf(GLenum target, GLenum name, GLfloat value)
{
    if (RecordInList([=] { glTexEnvf(target, name, value); }))
        return;
    const GLfloat values[4] = {value, 0.0f, 0.0f, 0.0f};
    if (TextureEnvironmentValueCount(name) > 1) {
        if (Context *context = CurrentContext())
            RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    SetEnvironment(target, name, values);
}

extern "C" void APIENTRY glTexEnvi(GLenum target, GLenum name, GLint value)
{
    glTexEnvf(target, name, static_cast<GLfloat>(value));
}

extern "C" void APIENTRY glTexEnvfv(GLenum target, GLenum name, const GLfloat *values)
{
    std::array<GLfloat, 4> copy = {values[0], 0.0f, 0.0f, 0.0f};
    for (int index = 1; index < TextureEnvironmentValueCount(name); index++)
        copy[static_cast<size_t>(index)] = values[index];
    if (RecordInList([=] { glTexEnvfv(target, name, copy.data()); }))
        return;
    SetEnvironment(target, name, copy.data());
}

extern "C" void APIENTRY glTexEnviv(GLenum target, GLenum name, const GLint *values)
{
    std::array<GLfloat, 4> copy = {static_cast<GLfloat>(values[0]), 0.0f, 0.0f, 0.0f};
    if (name == GL_TEXTURE_ENV_COLOR) {
        for (int channel = 0; channel < 4; channel++)
            copy[static_cast<size_t>(channel)] = static_cast<GLfloat>(values[channel] / 2147483647.0);
    } else {
        for (int index = 1; index < TextureEnvironmentValueCount(name); index++)
            copy[static_cast<size_t>(index)] = static_cast<GLfloat>(values[index]);
    }
    glTexEnvfv(target, name, copy.data());
}

extern "C" void APIENTRY glGetTexEnvfv(GLenum target, GLenum name, GLfloat *values)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (!EnvironmentValue(*context, target, name, values))
        RecordError(*context, GL_INVALID_ENUM);
}

extern "C" void APIENTRY glGetTexEnviv(GLenum target, GLenum name, GLint *values)
{
    GLfloat floats[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    glGetTexEnvfv(target, name, floats);
    int count = TextureEnvironmentValueCount(name);
    for (int index = 0; index < count; index++) {
        bool color = name == GL_TEXTURE_ENV_COLOR;
        values[index] = color ? static_cast<GLint>(std::lround(floats[index] * 2147483647.0)) : static_cast<GLint>(std::lround(floats[index]));
    }
}

// --- Pixel storage (not compiled into display lists)

extern "C" void APIENTRY glPixelStorei(GLenum name, GLint value)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    bool unpack = (name >= GL_UNPACK_SWAP_BYTES && name <= GL_UNPACK_ALIGNMENT) || name == GL_UNPACK_SKIP_IMAGES || name == GL_UNPACK_IMAGE_HEIGHT;
    PixelStore &store = unpack ? context->state.pixelStore.unpack : context->state.pixelStore.pack;
    bool alignment = name == GL_UNPACK_ALIGNMENT || name == GL_PACK_ALIGNMENT;
    if ((alignment && value != 1 && value != 2 && value != 4 && value != 8) || (!alignment && value < 0)) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    switch (name) {
    case GL_UNPACK_SWAP_BYTES:
    case GL_PACK_SWAP_BYTES:
        store.swapBytes = value != 0;
        break;
    case GL_UNPACK_LSB_FIRST:
    case GL_PACK_LSB_FIRST:
        store.lsbFirst = value != 0;
        break;
    case GL_UNPACK_ROW_LENGTH:
    case GL_PACK_ROW_LENGTH:
        store.rowLength = value;
        break;
    case GL_UNPACK_SKIP_ROWS:
    case GL_PACK_SKIP_ROWS:
        store.skipRows = value;
        break;
    case GL_UNPACK_SKIP_PIXELS:
    case GL_PACK_SKIP_PIXELS:
        store.skipPixels = value;
        break;
    case GL_UNPACK_ALIGNMENT:
    case GL_PACK_ALIGNMENT:
        store.alignment = value;
        break;
    case GL_UNPACK_SKIP_IMAGES:
    case GL_PACK_SKIP_IMAGES:
        store.skipImages = value;
        break;
    case GL_UNPACK_IMAGE_HEIGHT:
    case GL_PACK_IMAGE_HEIGHT:
        store.imageHeight = value;
        break;
    default:
        RecordError(*context, GL_INVALID_ENUM);
        break;
    }
}

extern "C" void APIENTRY glPixelStoref(GLenum name, GLfloat value)
{
    glPixelStorei(name, static_cast<GLint>(std::lround(value)));
}

// --- Palettes (EXT_paletted_texture, EXT_shared_texture_palette)

extern "C" void APIENTRY glColorTableEXT(GLenum target, GLenum internalFormat, GLsizei width, GLenum format, GLenum type, const void *table)
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && RecordImage(*context, width, 1, 1, format, type, table, [=](const void *data) {
                glColorTableEXT(target, internalFormat, width, format, type, data);
            }))
            return;
        ColorTable(target, internalFormat, width, format, type, table);
    });
}

extern "C" void APIENTRY glColorTable(GLenum target, GLenum internalFormat, GLsizei width, GLenum format, GLenum type, const void *table)
{
    glColorTableEXT(target, internalFormat, width, format, type, table);
}

extern "C" void APIENTRY glColorSubTableEXT(GLenum target, GLsizei start, GLsizei count, GLenum format, GLenum type, const void *data)
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && RecordImage(*context, count, 1, 1, format, type, data, [=](const void *copy) {
                glColorSubTableEXT(target, start, count, format, type, copy);
            }))
            return;
        ColorSubTable(target, start, count, format, type, data);
    });
}

extern "C" void APIENTRY glColorSubTable(GLenum target, GLsizei start, GLsizei count, GLenum format, GLenum type, const void *data)
{
    glColorSubTableEXT(target, start, count, format, type, data);
}

extern "C" void APIENTRY glGetColorTableEXT(GLenum target, GLenum format, GLenum type, void *table)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        std::optional<PaletteTarget> palette = FindPaletteTarget(*context, target);
        if (!palette || palette->proxy) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        const Palette &colors = *palette->palette;
        if (colors.memory == nullptr || table == nullptr)
            return;
        std::vector<uint8_t> rgba(static_cast<size_t>(colors.size) * 4);
        for (size_t entry = 0; entry < static_cast<size_t>(colors.size); entry++) {
            const uint8_t *from = colors.memory + entry * 4;
            rgba[entry * 4] = from[2];
            rgba[entry * 4 + 1] = from[1];
            rgba[entry * 4 + 2] = from[0];
            rgba[entry * 4 + 3] = from[3];
        }
        PixelLayout layout = LayoutOf(context->state.pixelStore.pack, table, colors.size, 1, format, type);
        if (!PackRow(rgba.data(), static_cast<uint32_t>(colors.size), format, type, const_cast<uint8_t *>(layout.pixels)))
            RecordError(*context, GL_INVALID_ENUM);
    });
}

extern "C" void APIENTRY glGetColorTable(GLenum target, GLenum format, GLenum type, void *table)
{
    glGetColorTableEXT(target, format, type, table);
}

extern "C" void APIENTRY glGetColorTableParameterfvEXT(GLenum target, GLenum name, GLfloat *values)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    std::optional<PaletteTarget> palette = FindPaletteTarget(*context, target);
    if (!palette) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    const Palette empty;
    const Palette &colors = palette->proxy ? empty : *palette->palette;
    std::optional<InternalFormat> internal = FindInternalFormat(colors.internalFormat, GL_RGBA, GL_UNSIGNED_BYTE, false);
    ChannelSizes sizes = ChannelSizesOf(Storage::BGRA8, internal ? internal->base : BaseFormat::RGBA);
    switch (name) {
    case GL_COLOR_TABLE_FORMAT:
        values[0] = static_cast<GLfloat>(colors.internalFormat);
        break;
    case GL_COLOR_TABLE_WIDTH:
        values[0] = static_cast<GLfloat>(colors.size);
        break;
    case GL_COLOR_TABLE_RED_SIZE:
        values[0] = static_cast<GLfloat>(sizes.red);
        break;
    case GL_COLOR_TABLE_GREEN_SIZE:
        values[0] = static_cast<GLfloat>(sizes.green);
        break;
    case GL_COLOR_TABLE_BLUE_SIZE:
        values[0] = static_cast<GLfloat>(sizes.blue);
        break;
    case GL_COLOR_TABLE_ALPHA_SIZE:
        values[0] = static_cast<GLfloat>(sizes.alpha);
        break;
    case GL_COLOR_TABLE_LUMINANCE_SIZE:
        values[0] = static_cast<GLfloat>(sizes.luminance);
        break;
    case GL_COLOR_TABLE_INTENSITY_SIZE:
        values[0] = static_cast<GLfloat>(sizes.intensity);
        break;
    default:
        RecordError(*context, GL_INVALID_ENUM);
        break;
    }
}

extern "C" void APIENTRY glGetColorTableParameterivEXT(GLenum target, GLenum name, GLint *values)
{
    GLfloat value = 0.0f;
    glGetColorTableParameterfvEXT(target, name, &value);
    values[0] = static_cast<GLint>(value);
}

}  // namespace xodk::graphics::gl
