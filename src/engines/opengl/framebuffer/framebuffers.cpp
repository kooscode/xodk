// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Framebuffer objects and the surface (framebuffer/framebuffers.h; EXT_framebuffer_object §4.4): the images attachment
// points hold, completeness with the NV2A's limits, the surface description the emitter draws with, the render target
// gpu::SetRenderTarget takes, renderbuffers' storage, and reading the surface back.
//
// A framebuffer object's surface is GL's image the right way up: its first line is GL's bottom row, a texture's row 0,
// so a texture drawn into samples as GL says. The window's first line is its top row.

#include "engines/opengl/framebuffer/framebuffers.h"

#include "engines/opengl/emit/fixed_function.h"
#include "engines/opengl/state/resources.h"
#include <algorithm>
#include <cstring>
#include <xodk/debug/output.hpp>
#include <xodk/graphics/swizzle.hpp>

namespace xodk::graphics::gl {

namespace {

constexpr uint32_t PITCH_ALIGNMENT = 64;
constexpr uint32_t SURFACE_ALIGNMENT = 64;
constexpr size_t RENDERBUFFER_ALIGNMENT = 128;
// How long a read of the surface waits for the GPU to finish drawing it.
constexpr uint32_t READ_TIMEOUT_MILLISECONDS = 2000;

bool IsPowerOfTwo(uint32_t value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

uint32_t DepthBytes(uint32_t depthFormat)
{
    return depthFormat == NV097_SET_SURFACE_FORMAT_ZETA_Z16 ? 2 : 4;
}

// --- The images attachments hold

// An attachment's image as the GPU draws into it.
struct AttachedImage {
    uint8_t *memory = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    bool swizzled = false;
    uint32_t pitch = 0;
    // A colour buffer (colorFormat, with alpha or not), or a depth-stencil buffer (depthFormat) with depth, stencil or both.
    bool color = false;
    uint32_t colorFormat = 0;
    bool alpha = false;
    bool depth = false;
    bool stencil = false;
    uint32_t depthFormat = 0;
};

// The image of a texture attachment; empty when the level is not there to draw into (GL's attachment completeness).
std::optional<AttachedImage> TextureImage(const Attachment &attachment)
{
    const TextureObject &texture = *attachment.texture;
    const TextureStorage &storage = texture.storage;
    if (attachment.threeDimensional || attachment.level < 0 || attachment.level >= MAX_TEXTURE_LEVELS)
        return std::nullopt;
    const TextureLevel &level = texture.levels[attachment.face][attachment.level];
    if (!level.defined || level.width == 0 || level.height == 0 || storage.memory == nullptr)
        return std::nullopt;
    auto levelIndex = static_cast<uint32_t>(attachment.level);
    if (levelIndex >= storage.levelCount || IsCompressed(storage.format))
        return std::nullopt;
    AttachedImage image;
    image.memory = ImageMemory(storage, attachment.face, levelIndex);
    image.width = std::max(storage.width >> levelIndex, 1u);
    image.height = std::max(storage.height >> levelIndex, 1u);
    image.swizzled = storage.swizzled;
    image.pitch = storage.swizzled ? std::max(image.width * BytesPerTexel(storage.format), PITCH_ALIGNMENT) : storage.pitch;
    switch (storage.format) {
    case Storage::BGRA8:
    case Storage::RGBA8:
        image.color = level.base == BaseFormat::RGB || level.base == BaseFormat::RGBA;
        image.colorFormat = NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8;
        image.alpha = level.base == BaseFormat::RGBA;
        break;
    case Storage::R5G6B5:
        image.color = level.base == BaseFormat::RGB || level.base == BaseFormat::RGBA;
        image.colorFormat = NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5;
        break;
    case Storage::DEPTH16:
        image.depth = true;
        image.depthFormat = NV097_SET_SURFACE_FORMAT_ZETA_Z16;
        break;
    case Storage::DEPTH24_STENCIL8:
        image.depth = true;
        image.stencil = level.internalFormat == GL_DEPTH_STENCIL_EXT || level.internalFormat == GL_DEPTH24_STENCIL8_EXT;
        image.depthFormat = NV097_SET_SURFACE_FORMAT_ZETA_Z24S8;
        break;
    default:
        break;
    }
    return image;
}

std::optional<AttachedImage> RenderbufferImage(const RenderbufferObject &renderbuffer)
{
    if (renderbuffer.memory == nullptr || renderbuffer.width == 0 || renderbuffer.height == 0)
        return std::nullopt;
    AttachedImage image;
    image.memory = renderbuffer.memory;
    image.width = static_cast<uint32_t>(renderbuffer.width);
    image.height = static_cast<uint32_t>(renderbuffer.height);
    image.swizzled = renderbuffer.swizzled;
    image.pitch = renderbuffer.pitch;
    image.color = renderbuffer.color;
    image.colorFormat = renderbuffer.colorFormat;
    image.alpha = renderbuffer.color && renderbuffer.colorFormat == NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8 && renderbuffer.internalFormat != GL_RGB
                  && renderbuffer.internalFormat != GL_RGB8;
    image.depth = renderbuffer.depth;
    image.stencil = renderbuffer.stencil;
    image.depthFormat = renderbuffer.depthFormat;
    return image;
}

std::optional<AttachedImage> ImageOf(const Attachment &attachment)
{
    if (attachment.type == GL_TEXTURE && attachment.texture != nullptr)
        return TextureImage(attachment);
    if (attachment.type == GL_RENDERBUFFER_EXT && attachment.renderbuffer != nullptr)
        return RenderbufferImage(*attachment.renderbuffer);
    return std::nullopt;
}

const Attachment &AttachmentAt(const FramebufferObject &framebuffer, AttachmentPoint point)
{
    return framebuffer.attachments[static_cast<int>(point)];
}

// Whether two attachments hold the same image.
bool SameImage(const Attachment &first, const Attachment &second)
{
    return first.type == second.type && first.texture == second.texture && first.renderbuffer == second.renderbuffer && first.level == second.level
           && first.face == second.face;
}

// The depth-stencil image of a complete framebuffer: its depth attachment's, or its stencil attachment's.
std::optional<AttachedImage> DepthStencilImage(const FramebufferObject &framebuffer)
{
    const Attachment &depth = AttachmentAt(framebuffer, AttachmentPoint::DEPTH);
    if (depth.type != GL_NONE)
        return ImageOf(depth);
    return ImageOf(AttachmentAt(framebuffer, AttachmentPoint::STENCIL));
}

// --- The render target

// A complete framebuffer object's render target. Without a colour attachment the depth-stencil buffer stands in for the
// colour buffer, as a colour format of its pixel size, never written (the surface has no colour).
gpu::RenderTarget FramebufferTarget(const FramebufferObject &framebuffer)
{
    gpu::RenderTarget target;
    std::optional<AttachedImage> color = ImageOf(AttachmentAt(framebuffer, AttachmentPoint::COLOR));
    std::optional<AttachedImage> depthStencil = DepthStencilImage(framebuffer);
    if (depthStencil) {
        target.depthStencil = depthStencil->memory;
        target.depthFormat = depthStencil->depthFormat;
        target.depthPitch = depthStencil->pitch;
    }
    const AttachedImage &main = color ? *color : *depthStencil;
    target.width = main.width;
    target.height = main.height;
    target.swizzled = main.swizzled;
    if (color) {
        target.color = color->memory;
        target.colorFormat = color->colorFormat;
        target.colorPitch = color->pitch;
    } else {
        target.color = depthStencil->memory;
        target.colorFormat = DepthBytes(depthStencil->depthFormat) == 2 ? NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5 : NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8;
        target.colorPitch = depthStencil->pitch;
    }
    return target;
}

// The window's multisampled buffers as a render target.
gpu::RenderTarget MultisampleTarget(const Context &context)
{
    const MultisampleBuffers &multisample = context.framebuffers->multisample;
    gpu::RenderTarget target;
    target.color = multisample.color;
    target.depthStencil = multisample.depthStencil;
    target.colorFormat = gpu::GetColorFormat();
    target.depthFormat = multisample.depthFormat;
    target.width = gpu::GetFramebufferWidth();
    target.height = gpu::GetFramebufferHeight();
    target.colorPitch = multisample.colorPitch;
    target.depthPitch = multisample.depthPitch;
    target.antialiasing = multisample.mode;
    return target;
}

// --- The surface description

void SetColorBits(Surface &surface, uint32_t colorFormat, bool alpha)
{
    bool fiveSixFive = colorFormat == NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5;
    bool fiveFiveFive = colorFormat == NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5;
    surface.redBits = fiveSixFive || fiveFiveFive ? 5 : 8;
    surface.greenBits = fiveSixFive ? 6 : fiveFiveFive ? 5 : 8;
    surface.blueBits = fiveSixFive || fiveFiveFive ? 5 : 8;
    surface.alphaBits = alpha && colorFormat == NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8 ? 8 : 0;
}

void SetDepthBits(Surface &surface, bool depth, bool stencil, uint32_t depthFormat)
{
    bool depth16 = depthFormat == NV097_SET_SURFACE_FORMAT_ZETA_Z16;
    surface.hasDepth = depth;
    surface.hasStencil = stencil && !depth16;
    surface.depthBits = depth ? (depth16 ? 16 : 24) : 0;
    surface.stencilBits = surface.hasStencil ? 8 : 0;
    surface.depthMaximum = static_cast<float>(depth16 ? 0xFFFF : 0xFFFFFF);
}

// The window's framebuffer: the back buffer with the GPU's depth-stencil buffer, or the multisampled buffers (the back
// buffer alone while the swap reduces them).
Surface WindowSurface(const Context &context)
{
    const FramebufferState &framebuffers = *context.framebuffers;
    const ContextAttributes &attributes = context.attributes;
    Surface surface;
    surface.width = gpu::GetFramebufferWidth();
    surface.height = gpu::GetFramebufferHeight();
    surface.colorFormat = gpu::GetColorFormat();
    surface.hasColor = framebuffers.windowDrawBuffer != GL_NONE || framebuffers.resolving;
    surface.bottomUp = true;
    surface.redBits = attributes.redBits;
    surface.greenBits = attributes.greenBits;
    surface.blueBits = attributes.blueBits;
    surface.alphaBits = attributes.alphaBits;
    bool multisampled = framebuffers.multisample.mode != gpu::Antialiasing::NONE;
    if (framebuffers.resolving) {
        SetDepthBits(surface, false, false, NV097_SET_SURFACE_FORMAT_ZETA_Z24S8);
        return surface;
    }
    if (multisampled) {
        bool depthStencil = framebuffers.multisample.depthStencil != nullptr;
        SetDepthBits(surface, depthStencil, depthStencil, framebuffers.multisample.depthFormat);
        surface.samples = attributes.samples;
        surface.depthMemory = framebuffers.multisample.depthStencil;
        surface.depthSource = depthStencil ? 2 : 0;
        return surface;
    }
    SetDepthBits(surface, attributes.depthBits > 0, attributes.stencilBits > 0, gpu::GetDepthFormat());
    surface.depthMemory = gpu::GetBackBufferTarget().depthStencil;
    surface.depthSource = surface.hasDepth && surface.depthMemory != nullptr ? 1 : 0;
    return surface;
}

// A complete framebuffer object's surface.
Surface FramebufferSurface(const FramebufferObject &framebuffer)
{
    Surface surface;
    std::optional<AttachedImage> color = ImageOf(AttachmentAt(framebuffer, AttachmentPoint::COLOR));
    std::optional<AttachedImage> depthStencil = DepthStencilImage(framebuffer);
    const AttachedImage &main = color ? *color : *depthStencil;
    surface.width = main.width;
    surface.height = main.height;
    surface.bottomUp = false;
    surface.swizzled = main.swizzled;
    surface.colorStandIn = !color.has_value();
    surface.hasColor = color.has_value() && framebuffer.drawBuffer != GL_NONE;
    if (color) {
        surface.colorFormat = color->colorFormat;
        SetColorBits(surface, color->colorFormat, color->alpha);
    } else {
        surface.colorFormat = NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8;
        surface.redBits = surface.greenBits = surface.blueBits = surface.alphaBits = 0;
    }
    const Attachment &depthAttachment = AttachmentAt(framebuffer, AttachmentPoint::DEPTH);
    const Attachment &stencilAttachment = AttachmentAt(framebuffer, AttachmentPoint::STENCIL);
    surface.framebufferName = framebuffer.name;
    surface.colorMemory = color ? color->memory : nullptr;
    if (depthStencil) {
        SetDepthBits(surface, depthAttachment.type != GL_NONE, stencilAttachment.type != GL_NONE, depthStencil->depthFormat);
        const Attachment &source = depthAttachment.type != GL_NONE ? depthAttachment : stencilAttachment;
        surface.depthMemory = depthStencil->memory;
        surface.depthSource = source.type == GL_TEXTURE ? 4 : source.type == GL_RENDERBUFFER_EXT ? 3 : 0;
    } else {
        SetDepthBits(surface, false, false, NV097_SET_SURFACE_FORMAT_ZETA_Z24S8);
    }
    return surface;
}

// --- Renderbuffer formats

struct RenderbufferFormat {
    bool color;
    bool depth;
    bool stencil;
    uint32_t colorFormat;
    uint32_t depthFormat;
};

std::optional<RenderbufferFormat> RenderbufferFormatOf(GLenum internalFormat)
{
    constexpr uint32_t A8R8G8B8 = NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8;
    constexpr uint32_t R5G6B5 = NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5;
    constexpr uint32_t Z24S8 = NV097_SET_SURFACE_FORMAT_ZETA_Z24S8;
    constexpr uint32_t Z16 = NV097_SET_SURFACE_FORMAT_ZETA_Z16;
    switch (internalFormat) {
    case GL_RGB:
    case GL_RGBA:
    case GL_RGB8:
    case GL_RGBA8:
    case GL_RGB10:
    case GL_RGB10_A2:
    case GL_RGB12:
    case GL_RGBA12:
    case GL_RGB16:
    case GL_RGBA16:
    case GL_RGBA2:
    case GL_RGBA4:
    case GL_RGB5_A1:
        return RenderbufferFormat{true, false, false, A8R8G8B8, Z24S8};
    case GL_R3_G3_B2:
    case GL_RGB4:
    case GL_RGB5:
    case GL_RGB565:
        return RenderbufferFormat{true, false, false, R5G6B5, Z24S8};
    case GL_DEPTH_COMPONENT16:
        return RenderbufferFormat{false, true, false, A8R8G8B8, Z16};
    case GL_DEPTH_COMPONENT:
    case GL_DEPTH_COMPONENT24:
    case GL_DEPTH_COMPONENT32:
        return RenderbufferFormat{false, true, false, A8R8G8B8, Z24S8};
    case GL_STENCIL_INDEX:
    case GL_STENCIL_INDEX1_EXT:
    case GL_STENCIL_INDEX4_EXT:
    case GL_STENCIL_INDEX8_EXT:
    case GL_STENCIL_INDEX16_EXT:
        return RenderbufferFormat{false, false, true, A8R8G8B8, Z24S8};
    case GL_DEPTH_STENCIL_EXT:
    case GL_DEPTH24_STENCIL8_EXT:
        return RenderbufferFormat{false, true, true, A8R8G8B8, Z24S8};
    default:
        return std::nullopt;
    }
}

// --- Reading

// A pixel of a colour surface format as RGBA bytes.
void DecodeSurfacePixel(const uint8_t *pixel, uint32_t colorFormat, int alphaBits, uint32_t (&sums)[4])
{
    switch (colorFormat) {
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5:
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5: {
        uint32_t value = pixel[0] | (static_cast<uint32_t>(pixel[1]) << 8);
        bool sixBitGreen = colorFormat == NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5;
        uint32_t red = sixBitGreen ? value >> 11 : (value >> 10) & 0x1F;
        uint32_t green = sixBitGreen ? (value >> 5) & 0x3F : (value >> 5) & 0x1F;
        sums[0] += (red * 255 + 15) / 31;
        sums[1] += sixBitGreen ? (green * 255 + 31) / 63 : (green * 255 + 15) / 31;
        sums[2] += ((value & 0x1F) * 255 + 15) / 31;
        sums[3] += 255;
        break;
    }
    default:
        sums[0] += pixel[2];
        sums[1] += pixel[1];
        sums[2] += pixel[0];
        sums[3] += alphaBits > 0 ? pixel[3] : 255;
        break;
    }
}

// The bound framebuffer object's surface is set again when attachment holds texture.
bool HoldsTexture(const FramebufferObject *framebuffer, const TextureObject &texture)
{
    if (framebuffer == nullptr)
        return false;
    for (const Attachment &attachment : framebuffer->attachments) {
        if (attachment.type == GL_TEXTURE && attachment.texture == &texture)
            return true;
    }
    return false;
}

}  // namespace

// --- Completeness

GLenum FramebufferStatus(const FramebufferObject &framebuffer)
{
    std::optional<AttachedImage> images[ATTACHMENT_POINTS];
    bool any = false;
    for (int point = 0; point < ATTACHMENT_POINTS; point++) {
        const Attachment &attachment = framebuffer.attachments[point];
        if (attachment.type == GL_NONE)
            continue;
        any = true;
        images[point] = ImageOf(attachment);
        if (!images[point])
            return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT_EXT;
        auto at = static_cast<AttachmentPoint>(point);
        bool renderable = at == AttachmentPoint::COLOR ? images[point]->color : at == AttachmentPoint::DEPTH ? images[point]->depth : images[point]->stencil;
        if (!renderable)
            return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT_EXT;
    }
    if (!any)
        return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT_EXT;
    const AttachedImage *first = nullptr;
    for (const std::optional<AttachedImage> &image : images) {
        if (!image)
            continue;
        if (first == nullptr)
            first = &*image;
        else if (image->width != first->width || image->height != first->height)
            return GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS_EXT;
    }
    const bool hasColor = images[static_cast<int>(AttachmentPoint::COLOR)].has_value();
    if (framebuffer.drawBuffer != GL_NONE && !hasColor)
        return GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER_EXT;
    if (framebuffer.readBuffer != GL_NONE && !hasColor)
        return GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER_EXT;
    // The NV2A's limits: one depth-stencil buffer, both buffers swizzled or both linear, swizzled pixels of one size,
    // 64-byte aligned buffers.
    const Attachment &depth = AttachmentAt(framebuffer, AttachmentPoint::DEPTH);
    const Attachment &stencil = AttachmentAt(framebuffer, AttachmentPoint::STENCIL);
    if (depth.type != GL_NONE && stencil.type != GL_NONE && !SameImage(depth, stencil))
        return GL_FRAMEBUFFER_UNSUPPORTED_EXT;
    const std::optional<AttachedImage> &color = images[static_cast<int>(AttachmentPoint::COLOR)];
    std::optional<AttachedImage> depthStencil = DepthStencilImage(framebuffer);
    if (color && depthStencil) {
        if (color->swizzled != depthStencil->swizzled)
            return GL_FRAMEBUFFER_UNSUPPORTED_EXT;
        if (color->swizzled && gpu::ColorBytesPerPixel(color->colorFormat) != DepthBytes(depthStencil->depthFormat))
            return GL_FRAMEBUFFER_UNSUPPORTED_EXT;
    }
    for (const std::optional<AttachedImage> &image : images) {
        if (image && (gpu::PhysicalAddressOf(image->memory) % SURFACE_ALIGNMENT) != 0)
            return GL_FRAMEBUFFER_UNSUPPORTED_EXT;
    }
    return GL_FRAMEBUFFER_COMPLETE_EXT;
}

// --- The surface

void SurfaceChanged(Context &context)
{
    context.profileTargets.dirty = true;
    FramebufferState &framebuffers = *context.framebuffers;
    FramebufferObject *bound = framebuffers.bound;
    if (bound == nullptr) {
        context.surface = WindowSurface(context);
    } else {
        // A colour texture drawn into keeps texels the GPU writes (A8R8G8B8, not A8B8G8R8).
        const Attachment &color = AttachmentAt(*bound, AttachmentPoint::COLOR);
        if (color.type == GL_TEXTURE && color.texture != nullptr)
            MakeStorageRenderable(context, *color.texture);
        framebuffers.boundStatus = FramebufferStatus(*bound);
        if (framebuffers.boundStatus == GL_FRAMEBUFFER_COMPLETE_EXT)
            context.surface = FramebufferSurface(*bound);
    }
    for (Dirty group : {Dirty::SURFACE, Dirty::VIEWPORT, Dirty::TRANSFORM, Dirty::SCISSOR, Dirty::RASTER, Dirty::STIPPLE, Dirty::TEXTURE_UNITS,
                        Dirty::PROGRAM_CONSTANTS, Dirty::COLOR_MASK, Dirty::DEPTH, Dirty::STENCIL, Dirty::BLEND})
        context.MarkDirty(group);
}

void TargetSurface(Context &context)
{
    FramebufferState &framebuffers = *context.framebuffers;
    // The drawing so far finishes first: a texture drawn into may be sampled next (the texture stages are bound again,
    // which drops what the texture cache holds of it), as SDL's renderer does.
    gpu::PushBuffer push = gpu::Reserve(2);
    push.WaitForIdle();
    gpu::EndPush(push);
    if (framebuffers.bound != nullptr) {
        if (FramebufferStatus(*framebuffers.bound) != GL_FRAMEBUFFER_COMPLETE_EXT)
            return;
        if (!gpu::SetRenderTarget(FramebufferTarget(*framebuffers.bound)))
            debug::output::Print("OpenGL: the GPU cannot draw into framebuffer object %u\n", framebuffers.bound->name);
        return;
    }
    if (framebuffers.multisample.mode != gpu::Antialiasing::NONE && !framebuffers.resolving) {
        if (!gpu::SetRenderTarget(MultisampleTarget(context)))
            debug::output::Print("OpenGL: the GPU cannot draw into the multisampled buffers\n");
        return;
    }
    gpu::TargetBackBuffer();
}

bool DrawIntoTexture(GLuint name, const std::function<void(uint32_t width, uint32_t height)> &draw)
{
    Context *context = CurrentContext();
    if (context == nullptr)
        return false;
    auto found = context->objects.textures.find(name);
    if (found == context->objects.textures.end() || found->second == nullptr)
        return false;
    TextureObject &texture = *found->second;
    if (texture.target != GL_TEXTURE_2D && texture.target != GL_TEXTURE_RECTANGLE_ARB)
        return false;
    MakeStorageRenderable(*context, texture);
    Attachment attachment;
    attachment.type = GL_TEXTURE;
    attachment.name = name;
    attachment.texture = &texture;
    std::optional<AttachedImage> image = TextureImage(attachment);
    if (!image || !image->color)
        return false;
    gpu::RenderTarget target;
    target.color = image->memory;
    target.colorFormat = image->colorFormat;
    target.colorPitch = image->pitch;
    target.width = image->width;
    target.height = image->height;
    target.swizzled = image->swizzled;
    // As TargetSurface: the drawing so far (which may sample the texture) finishes first.
    gpu::PushBuffer push = gpu::Reserve(2);
    push.WaitForIdle();
    gpu::EndPush(push);
    if (!gpu::SetRenderTarget(target)) {
        context->MarkDirty(Dirty::SURFACE);
        return false;
    }
    draw(image->width, image->height);
    MarkUsed(*context, texture.use);
    // The next draw sets the GL's own surface again, and binds the texture stages again so their cache drops the
    // texture's old texels.
    context->MarkDirty(Dirty::SURFACE);
    context->MarkDirty(Dirty::TEXTURE_UNITS);
    return true;
}

bool IsSurfaceComplete(Context &context)
{
    const FramebufferState &framebuffers = *context.framebuffers;
    if (framebuffers.bound == nullptr || framebuffers.boundStatus == GL_FRAMEBUFFER_COMPLETE_EXT)
        return true;
    RecordError(context, GL_INVALID_FRAMEBUFFER_OPERATION_EXT);
    return false;
}

void MarkAttachmentsUsed(Context &context)
{
    FramebufferObject *bound = context.framebuffers->bound;
    if (bound == nullptr)
        return;
    for (Attachment &attachment : bound->attachments) {
        if (attachment.type == GL_TEXTURE && attachment.texture != nullptr)
            MarkUsed(context, attachment.texture->use);
        else if (attachment.type == GL_RENDERBUFFER_EXT && attachment.renderbuffer != nullptr)
            MarkUsed(context, attachment.renderbuffer->use);
    }
}

StencilContent *TargetStencilContent(Context &context)
{
    FramebufferState &framebuffers = *context.framebuffers;
    if (framebuffers.bound == nullptr)
        return &framebuffers.windowStencil;
    const Attachment &stencil = AttachmentAt(*framebuffers.bound, AttachmentPoint::STENCIL);
    if (stencil.type == GL_RENDERBUFFER_EXT && stencil.renderbuffer != nullptr)
        return &stencil.renderbuffer->stencilContent;
    return nullptr;
}

void NoteStencilWrites(Context &context)
{
    if (!DrawWritesStencil(context))
        return;
    StencilContent *content = TargetStencilContent(context);
    if (content != nullptr)
        content->uniform = false;
}

void TextureStorageChanged(Context &context, const TextureObject &texture)
{
    if (context.framebuffers != nullptr && HoldsTexture(context.framebuffers->bound, texture))
        SurfaceChanged(context);
}

void DetachTexture(Context &context, const TextureObject &texture)
{
    bool bound = HoldsTexture(context.framebuffers->bound, texture);
    for (auto &entry : context.framebuffers->framebuffers) {
        for (Attachment &attachment : entry.second->attachments) {
            if (attachment.type == GL_TEXTURE && attachment.texture == &texture)
                attachment = Attachment{};
        }
    }
    if (bound)
        SurfaceChanged(context);
}

void DetachRenderbuffer(Context &context, const RenderbufferObject &renderbuffer)
{
    FramebufferState &framebuffers = *context.framebuffers;
    bool changed = false;
    for (auto &entry : framebuffers.framebuffers) {
        for (Attachment &attachment : entry.second->attachments) {
            if (attachment.type != GL_RENDERBUFFER_EXT || attachment.renderbuffer != &renderbuffer)
                continue;
            attachment = Attachment{};
            changed = changed || entry.second.get() == framebuffers.bound;
        }
    }
    if (framebuffers.boundRenderbuffer == &renderbuffer)
        framebuffers.boundRenderbuffer = nullptr;
    if (changed)
        SurfaceChanged(context);
}

bool DefineRenderbuffer(Context &context, RenderbufferObject &renderbuffer, GLenum internalFormat, GLsizei width, GLsizei height)
{
    std::optional<RenderbufferFormat> format = RenderbufferFormatOf(internalFormat);
    if (!format) {
        RecordError(context, GL_INVALID_ENUM);
        return false;
    }
    FreeAfterUse(context, renderbuffer.use, renderbuffer.memory);
    renderbuffer.use = GpuUse{};
    renderbuffer.memory = nullptr;
    renderbuffer.stencilContent = StencilContent{};
    renderbuffer.internalFormat = internalFormat;
    renderbuffer.width = width;
    renderbuffer.height = height;
    renderbuffer.color = format->color;
    renderbuffer.depth = format->depth;
    renderbuffer.stencil = format->stencil;
    renderbuffer.colorFormat = format->colorFormat;
    renderbuffer.depthFormat = format->depthFormat;
    auto side = [](GLsizei value) {
        return static_cast<uint32_t>(value);
    };
    uint32_t bytesPerPixel = format->color ? gpu::ColorBytesPerPixel(format->colorFormat) : DepthBytes(format->depthFormat);
    // Powers of two are swizzled, as the textures they are attached with.
    renderbuffer.swizzled = IsPowerOfTwo(side(width)) && IsPowerOfTwo(side(height));
    uint32_t lineBytes = side(width) * bytesPerPixel;
    renderbuffer.pitch = renderbuffer.swizzled ? std::max(lineBytes, PITCH_ALIGNMENT) : (lineBytes + PITCH_ALIGNMENT - 1) & ~(PITCH_ALIGNMENT - 1);
    renderbuffer.bytes = renderbuffer.swizzled ? size_t{lineBytes} * side(height) : size_t{renderbuffer.pitch} * side(height);
    if (width > 0 && height > 0) {
        if (!renderbuffer.swizzled) {
            // In one of the GPU's spare tiles when one is free: a depth buffer's for culling and depth compression, a
            // colour buffer's for the GPU's tiled layout (gpu.hpp).
            gpu::SurfaceMemory surface = format->depth ? gpu::AllocateDepthBuffer(format->depthFormat, side(width), side(height))
                                                       : gpu::AllocateColorBuffer(format->colorFormat, side(width), side(height));
            renderbuffer.memory = static_cast<uint8_t *>(surface.memory);
            renderbuffer.pitch = surface.pitch;
            renderbuffer.bytes = size_t{surface.pitch} * side(height);
        } else {
            renderbuffer.memory = static_cast<uint8_t *>(gpu::AllocateMemory(std::max(renderbuffer.bytes, size_t{PITCH_ALIGNMENT}), RENDERBUFFER_ALIGNMENT));
        }
        if (renderbuffer.memory == nullptr) {
            renderbuffer.width = renderbuffer.height = 0;
            RecordError(context, GL_OUT_OF_MEMORY);
            return false;
        }
    }
    // A framebuffer object with the renderbuffer attached draws into the new memory.
    FramebufferObject *bound = context.framebuffers->bound;
    if (bound != nullptr) {
        for (const Attachment &attachment : bound->attachments) {
            if (attachment.type == GL_RENDERBUFFER_EXT && attachment.renderbuffer == &renderbuffer) {
                SurfaceChanged(context);
                break;
            }
        }
    }
    return true;
}

void FreeFramebuffers(Context &context)
{
    if (context.framebuffers == nullptr)
        return;
    FramebufferState &framebuffers = *context.framebuffers;
    for (auto &entry : framebuffers.renderbuffers) {
        if (entry.second)
            FreeAfterUse(context, entry.second->use, entry.second->memory);
    }
    framebuffers.renderbuffers.clear();
    framebuffers.framebuffers.clear();
    framebuffers.bound = nullptr;
    framebuffers.boundRenderbuffer = nullptr;
    MultisampleBuffers &multisample = framebuffers.multisample;
    ForgetUse(context, multisample.resolveTexture.use);
    gpu::FreeMemory(multisample.color);
    gpu::FreeMemory(multisample.depthStencil);
    multisample.color = nullptr;
    multisample.depthStencil = nullptr;
    multisample.resolveTexture.storage = TextureStorage{};
    FreeTexture(context, framebuffers.drawPixelsTexture);
}

// --- Reading

bool ReadSurface(Context &context, ReadableSurface &surface)
{
    FramebufferState &framebuffers = *context.framebuffers;
    FramebufferObject *bound = framebuffers.bound;
    if (bound != nullptr && FramebufferStatus(*bound) != GL_FRAMEBUFFER_COMPLETE_EXT) {
        RecordError(context, GL_INVALID_FRAMEBUFFER_OPERATION_EXT);
        return false;
    }
    GLenum readBuffer = bound != nullptr ? bound->readBuffer : framebuffers.windowReadBuffer;
    std::optional<AttachedImage> color;
    if (bound != nullptr)
        color = ImageOf(AttachmentAt(*bound, AttachmentPoint::COLOR));
    if (readBuffer == GL_NONE || (bound != nullptr && !color)) {
        RecordError(context, GL_INVALID_OPERATION);
        return false;
    }
    // Everything drawn so far is in the buffer before it is read.
    if (!gpu::WaitForFence(gpu::InsertFence(), READ_TIMEOUT_MILLISECONDS))
        debug::output::Print("OpenGL: the GPU did not finish drawing within %u ms of a read of the colour buffer\n", READ_TIMEOUT_MILLISECONDS);
    surface.samplesAcross = 1;
    surface.samplesDown = 1;
    if (bound != nullptr) {
        surface.width = color->width;
        surface.height = color->height;
        surface.colorFormat = color->colorFormat;
        surface.bottomUp = false;
        surface.alphaBits = color->alpha ? 8 : 0;
        uint32_t bytesPerPixel = gpu::ColorBytesPerPixel(color->colorFormat);
        if (color->swizzled) {
            surface.unswizzled.resize(size_t{color->width} * color->height * bytesPerPixel);
            gpu::UnswizzleRectangle(color->memory, color->width, color->height, surface.unswizzled.data(), color->width * bytesPerPixel, bytesPerPixel);
            surface.memory = surface.unswizzled.data();
            surface.pitch = color->width * bytesPerPixel;
        } else {
            // A tiled renderbuffer is read through the GPU's linear view of it (gpu.hpp).
            surface.memory = static_cast<const uint8_t *>(gpu::LinearViewOf(color->memory));
            surface.pitch = color->pitch;
        }
        return true;
    }
    surface.width = gpu::GetFramebufferWidth();
    surface.height = gpu::GetFramebufferHeight();
    surface.colorFormat = gpu::GetColorFormat();
    surface.bottomUp = true;
    surface.alphaBits = context.attributes.alphaBits;
    const MultisampleBuffers &multisample = framebuffers.multisample;
    if (multisample.mode != gpu::Antialiasing::NONE) {
        surface.memory = static_cast<const uint8_t *>(gpu::LinearViewOf(multisample.color));
        surface.pitch = multisample.colorPitch;
        surface.samplesAcross = gpu::SamplesAcross(multisample.mode);
        surface.samplesDown = gpu::SamplesDown(multisample.mode);
        return true;
    }
    surface.memory = reinterpret_cast<const uint8_t *>(gpu::GetBackBuffer());
    surface.pitch = gpu::GetFramebufferPitch();
    return true;
}

bool ReadFramebuffer(Context &context, GLint x, GLint y, GLsizei width, GLsizei height, std::vector<uint8_t> &rgba)
{
    auto columns = static_cast<size_t>(std::max(width, 0));
    rgba.assign(columns * static_cast<size_t>(std::max(height, 0)) * 4, 0);
    if (rgba.empty())
        return true;
    ReadableSurface surface;
    if (!ReadSurface(context, surface))
        return false;
    uint32_t bytesPerPixel = gpu::ColorBytesPerPixel(surface.colorFormat);
    uint32_t samples = surface.samplesAcross * surface.samplesDown;
    for (GLsizei row = 0; row < height; row++) {
        // GL's rows count up from the bottom: the window's last line, a framebuffer object's first.
        int64_t windowRow = int64_t{y} + row;
        if (windowRow < 0 || windowRow >= surface.height)
            continue;
        auto line = static_cast<size_t>(surface.bottomUp ? surface.height - 1 - windowRow : windowRow);
        for (GLsizei column = 0; column < width; column++) {
            int64_t windowColumn = int64_t{x} + column;
            if (windowColumn < 0 || windowColumn >= surface.width)
                continue;
            uint32_t sums[4] = {0, 0, 0, 0};
            for (uint32_t down = 0; down < surface.samplesDown; down++) {
                const uint8_t *samplesLine = surface.memory + (line * surface.samplesDown + down) * surface.pitch;
                for (uint32_t across = 0; across < surface.samplesAcross; across++) {
                    size_t sample = static_cast<size_t>(windowColumn) * surface.samplesAcross + across;
                    DecodeSurfacePixel(samplesLine + sample * bytesPerPixel, surface.colorFormat, surface.alphaBits, sums);
                }
            }
            uint8_t *to = rgba.data() + (static_cast<size_t>(row) * columns + static_cast<size_t>(column)) * 4;
            for (int channel = 0; channel < 4; channel++)
                to[channel] = static_cast<uint8_t>((sums[channel] + samples / 2) / samples);
        }
    }
    return true;
}

}  // namespace xodk::graphics::gl
