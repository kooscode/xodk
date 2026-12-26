// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Compressed images as textures (<xodk/graphics/gl.hpp>, UploadCompressedImage): each level of each face through
// glCompressedTexImage2D, so a display list being compiled records them as it records the title's own calls.

#include "engines/opengl/texture/textures.h"

#include <xodk/graphics/gl.hpp>

namespace xodk::graphics::gl {

namespace {

constexpr uint32_t CUBE_MAP_FACES = 6;

GLenum InternalFormatOf(image::CompressedFormat format)
{
    switch (format) {
    case image::CompressedFormat::DXT1:
        return GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
    case image::CompressedFormat::DXT1_WITH_ALPHA:
        return GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
    case image::CompressedFormat::DXT3:
        return GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
    case image::CompressedFormat::DXT5:
        return GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
    }
    return GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
}

}  // namespace

// The context's error flag is cleared while the levels go in, so that a level GL refuses shows; an error the title had
// not read yet is put back (GL keeps the first error until glGetError reads it).
bool UploadCompressedImage(const image::CompressedImageView &image)
{
    UploadCallSite callSite(__builtin_return_address(0));
    Context *context = CurrentContext();
    if (context == nullptr || (image.faceCount != 1 && image.faceCount != CUBE_MAP_FACES))
        return false;
    bool cubeMap = image.faceCount == CUBE_MAP_FACES;
    GLenum target = cubeMap ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
    GLenum earlierError = context->error;
    context->error = GL_NO_ERROR;
    bool uploaded = image::FindLevel(image, image.faceCount - 1, image.levelCount - 1).blocks != nullptr;
    for (uint32_t face = 0; uploaded && face < image.faceCount; face++) {
        GLenum faceTarget = cubeMap ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face : GL_TEXTURE_2D;
        for (uint32_t level = 0; level < image.levelCount; level++) {
            image::CompressedLevel found = image::FindLevel(image, face, level);
            glCompressedTexImage2D(faceTarget, static_cast<GLint>(level), InternalFormatOf(image.format), static_cast<GLsizei>(found.width),
                                   static_cast<GLsizei>(found.height), 0, static_cast<GLsizei>(found.bytes), found.blocks);
        }
    }
    if (uploaded)
        glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(image.levelCount - 1));
    uploaded = uploaded && context->error == GL_NO_ERROR;
    if (earlierError != GL_NO_ERROR)
        context->error = earlierError;
    return uploaded;
}

bool UploadCompressedImage(const image::CompressedImage &image)
{
    UploadCallSite callSite(__builtin_return_address(0));
    return UploadCompressedImage(image::ViewOf(image));
}

}  // namespace xodk::graphics::gl
