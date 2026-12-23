// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The window's back buffer as a texture (<xodk/graphics/gl.hpp>, UseBackBufferAsTexture): a rectangle texture whose
// level 0 is the buffer the frame is drawn into, with no copy. The scene is drawn straight into the window and a later
// pass into another target (a bloom's bright pass, a blur) samples it, where the title would otherwise draw the scene
// into a render target of the window's size and copy that to the window. The texture follows the window's buffers from
// swap to swap. The back buffer's rows run down from the top of the screen, so the texture's row 0 is the screen's top
// line: the other way up from a texture a framebuffer object drew into.

#include "engines/opengl/texture/textures.h"

#include "engines/opengl/emit/emitter.h"
#include "engines/opengl/framebuffer/framebuffers.h"
#include "engines/opengl/state/resources.h"
#include <algorithm>
#include <xodk/graphics/gl.hpp>

namespace xodk::graphics::gl {

namespace {

Storage StorageOfWindowFormat(uint32_t colorFormat)
{
    switch (colorFormat) {
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5:
        return Storage::R5G6B5;
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5:
        return Storage::A1R5G5B5;
    default:
        return Storage::BGRA8;
    }
}

// The texture's storage and level 0 as the back buffer being drawn.
void PointAtBackBuffer(TextureObject &texture)
{
    gpu::RenderTarget window = gpu::GetBackBufferTarget();
    TextureStorage storage;
    storage.memory = static_cast<uint8_t *>(window.color);
    storage.borrowed = true;
    storage.format = StorageOfWindowFormat(window.colorFormat);
    storage.swizzled = false;
    storage.width = window.width;
    storage.height = window.height;
    storage.depth = 1;
    storage.levelCount = 1;
    storage.faces = 1;
    storage.pitch = window.colorPitch;
    storage.faceBytes = size_t{window.colorPitch} * window.height;
    storage.bytes = storage.faceBytes;
    texture.storage = storage;
    // The window's alpha bits are not the picture's: the texture reads as RGB.
    texture.levels[0][0] = TextureLevel{true, static_cast<GLsizei>(window.width), static_cast<GLsizei>(window.height), 1, 0, GL_RGB8, BaseFormat::RGB,
                                        storage.format, false};
}

}  // namespace

void FollowBackBuffer(Context &context)
{
    std::vector<TextureObject *> &textures = context.objects.backBufferTextures;
    if (textures.empty())
        return;
    for (TextureObject *texture : textures)
        PointAtBackBuffer(*texture);
    TextureImagesChanged();
    // A stage that samples one of them takes the new buffer's address.
    context.MarkDirty(Dirty::TEXTURE_UNITS);
}

void ForgetBackBufferTexture(Context &context, const TextureObject &texture)
{
    std::erase(context.objects.backBufferTextures, &texture);
}

bool UseBackBufferAsTexture()
{
    Context *context = CurrentContext();
    if (context == nullptr)
        return false;
    // A multisampled window's frame is in its sample buffers until the swap reduces it into the back buffer.
    if (context->framebuffers->multisample.mode != gpu::Antialiasing::NONE)
        return false;
    TextureObject &texture = BoundTexture(*context, TextureTarget::RECTANGLE);
    // Texture 0 is not a texture of the title's.
    if (texture.name == 0)
        return false;
    std::vector<TextureObject *> &textures = context->objects.backBufferTextures;
    if (!texture.storage.borrowed) {
        FreeAfterUse(*context, texture.use, texture.storage.memory);
        texture.use = GpuUse{};
        for (auto &face : texture.levels) {
            for (TextureLevel &level : face)
                level = TextureLevel{};
        }
        textures.push_back(&texture);
    }
    PointAtBackBuffer(texture);
    TextureImagesChanged();
    TextureStorageChanged(*context, texture);
    MarkTexturesDirty(*context);
    return true;
}

}  // namespace xodk::graphics::gl
