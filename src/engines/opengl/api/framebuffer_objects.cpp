// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// EXT_framebuffer_object's entry points (and EXT_packed_depth_stencil's formats), glDrawBuffer and glReadBuffer (GL 1.5
// §4.2.1, §4.3.2), ARB_multisample's glSampleCoverage: argument checks and the framebuffer state
// (framebuffer/framebuffers.h). One colour attachment (GL_MAX_COLOR_ATTACHMENTS_EXT 1: the NV2A has one colour buffer).
// The framebuffer object commands are not compiled into display lists (EXT_framebuffer_object §5); glDrawBuffer,
// glReadBuffer and glSampleCoverage are.

#include "engines/opengl/api/api.h"

#include "engines/opengl/framebuffer/framebuffers.h"
#include "engines/opengl/state/display_lists.h"
#include "engines/opengl/state/resources.h"
#include <algorithm>

namespace xodk::graphics::gl {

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

// The attachment point of an attachment name, or empty (GL_INVALID_ENUM).
std::optional<AttachmentPoint> FindAttachmentPoint(GLenum attachment)
{
    switch (attachment) {
    case GL_COLOR_ATTACHMENT0_EXT:
        return AttachmentPoint::COLOR;
    case GL_DEPTH_ATTACHMENT_EXT:
        return AttachmentPoint::DEPTH;
    case GL_STENCIL_ATTACHMENT_EXT:
        return AttachmentPoint::STENCIL;
    default:
        return std::nullopt;
    }
}

// The bound framebuffer object's attachment for a command on target and attachment, or null with the error recorded.
Attachment *AttachmentForCommand(Context &context, GLenum target, GLenum attachment)
{
    std::optional<AttachmentPoint> point = FindAttachmentPoint(attachment);
    if (target != GL_FRAMEBUFFER_EXT || !point) {
        RecordError(context, GL_INVALID_ENUM);
        return nullptr;
    }
    FramebufferObject *bound = context.framebuffers->bound;
    if (bound == nullptr) {
        RecordError(context, GL_INVALID_OPERATION);
        return nullptr;
    }
    return &bound->attachments[static_cast<int>(*point)];
}

// Sets an attachment of the bound framebuffer object; the surface follows.
void Attach(Context &context, Attachment &attachment, const Attachment &value)
{
    attachment = value;
    if (value.type == GL_TEXTURE && value.texture != nullptr && &attachment == &context.framebuffers->bound->attachments[0]) {
        // A colour texture keeps the texels the GPU draws (texture/images.cpp).
        value.texture->drawnInto = true;
        MakeStorageRenderable(context, *value.texture);
    }
    SurfaceChanged(context);
}

// Whether textureTarget (GL_TEXTURE_2D, a cube map face, ...) names images of a texture of target and dimensions.
bool TextureTargetFits(GLenum textureTarget, GLenum target, int dimensions)
{
    switch (dimensions) {
    case 1:
        return textureTarget == GL_TEXTURE_1D && target == GL_TEXTURE_1D;
    case 3:
        return textureTarget == GL_TEXTURE_3D && target == GL_TEXTURE_3D;
    default:
        if (textureTarget >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && textureTarget <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z)
            return target == GL_TEXTURE_CUBE_MAP;
        return (textureTarget == GL_TEXTURE_2D || textureTarget == GL_TEXTURE_RECTANGLE_ARB) && textureTarget == target;
    }
}

// glFramebufferTexture1D, 2D and 3D.
void FramebufferTexture(int dimensions, GLenum target, GLenum attachmentName, GLenum textureTarget, GLuint name, GLint level, GLint zOffset)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    Attachment *attachment = AttachmentForCommand(*context, target, attachmentName);
    if (attachment == nullptr)
        return;
    if (name == 0) {
        Attach(*context, *attachment, Attachment{});
        return;
    }
    auto found = context->objects.textures.find(name);
    TextureObject *texture = found != context->objects.textures.end() ? found->second.get() : nullptr;
    if (texture == nullptr || !TextureTargetFits(textureTarget, texture->target, dimensions)) {
        RecordError(*context, GL_INVALID_OPERATION);
        return;
    }
    if (level < 0 || level >= MAX_TEXTURE_LEVELS || (textureTarget == GL_TEXTURE_RECTANGLE_ARB && level != 0)) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    Attachment value;
    value.type = GL_TEXTURE;
    value.name = name;
    value.texture = texture;
    value.level = level;
    value.face = CubeFaceOf(textureTarget);
    value.zOffset = zOffset;
    value.threeDimensional = dimensions == 3;
    Attach(*context, *attachment, value);
}

// The renderbuffer of a command on target (GL_RENDERBUFFER_EXT), or null with the error recorded.
RenderbufferObject *BoundRenderbufferFor(Context &context, GLenum target)
{
    if (target != GL_RENDERBUFFER_EXT) {
        RecordError(context, GL_INVALID_ENUM);
        return nullptr;
    }
    RenderbufferObject *bound = context.framebuffers->boundRenderbuffer;
    if (bound == nullptr)
        RecordError(context, GL_INVALID_OPERATION);
    return bound;
}

// An attachment's value for glGetFramebufferAttachmentParameterivEXT, or false (GL_INVALID_ENUM).
bool AttachmentParameter(const Attachment &attachment, GLenum name, GLint *value)
{
    switch (name) {
    case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE_EXT:
        *value = static_cast<GLint>(attachment.type);
        return true;
    case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME_EXT:
        *value = static_cast<GLint>(attachment.name);
        return true;
    default:
        break;
    }
    if (attachment.type != GL_TEXTURE)
        return false;
    switch (name) {
    case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL_EXT:
        *value = attachment.level;
        return true;
    case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_CUBE_MAP_FACE_EXT:
        *value = attachment.texture != nullptr && attachment.texture->target == GL_TEXTURE_CUBE_MAP
                     ? static_cast<GLint>(GL_TEXTURE_CUBE_MAP_POSITIVE_X) + attachment.face
                     : 0;
        return true;
    case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_3D_ZOFFSET_EXT:
        *value = attachment.zOffset;
        return true;
    default:
        return false;
    }
}

// A renderbuffer's value for glGetRenderbufferParameterivEXT, or false (GL_INVALID_ENUM).
bool RenderbufferParameter(const RenderbufferObject &renderbuffer, GLenum name, GLint *value)
{
    bool color16 = renderbuffer.color && renderbuffer.colorFormat == NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5;
    bool alpha = renderbuffer.color && !color16 && renderbuffer.internalFormat != GL_RGB && renderbuffer.internalFormat != GL_RGB8;
    switch (name) {
    case GL_RENDERBUFFER_WIDTH_EXT:
        *value = renderbuffer.width;
        return true;
    case GL_RENDERBUFFER_HEIGHT_EXT:
        *value = renderbuffer.height;
        return true;
    case GL_RENDERBUFFER_INTERNAL_FORMAT_EXT:
        *value = static_cast<GLint>(renderbuffer.internalFormat);
        return true;
    case GL_RENDERBUFFER_RED_SIZE_EXT:
    case GL_RENDERBUFFER_BLUE_SIZE_EXT:
        *value = renderbuffer.color ? (color16 ? 5 : 8) : 0;
        return true;
    case GL_RENDERBUFFER_GREEN_SIZE_EXT:
        *value = renderbuffer.color ? (color16 ? 6 : 8) : 0;
        return true;
    case GL_RENDERBUFFER_ALPHA_SIZE_EXT:
        *value = alpha ? 8 : 0;
        return true;
    case GL_RENDERBUFFER_DEPTH_SIZE_EXT:
        *value = renderbuffer.depth ? (renderbuffer.depthFormat == NV097_SET_SURFACE_FORMAT_ZETA_Z16 ? 16 : 24) : 0;
        return true;
    case GL_RENDERBUFFER_STENCIL_SIZE_EXT:
        *value = renderbuffer.stencil ? 8 : 0;
        return true;
    default:
        return false;
    }
}

bool IsWindowBuffer(GLenum buffer)
{
    // The front buffer is shown and never drawn: GL_FRONT is taken as the back buffer.
    return buffer == GL_NONE || buffer == GL_BACK || buffer == GL_BACK_LEFT || buffer == GL_FRONT || buffer == GL_FRONT_LEFT || buffer == GL_LEFT
           || buffer == GL_FRONT_AND_BACK;
}

// glDrawBuffer and glReadBuffer: the window's buffers, or the framebuffer object's (its colour attachment or none).
void SetBuffer(GLenum buffer, bool draw)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    FramebufferState &framebuffers = *context->framebuffers;
    FramebufferObject *bound = framebuffers.bound;
    bool valid = bound != nullptr ? buffer == GL_NONE || buffer == GL_COLOR_ATTACHMENT0_EXT : IsWindowBuffer(buffer);
    if (!valid) {
        RecordError(*context, bound != nullptr || (buffer >= GL_COLOR_ATTACHMENT0_EXT && buffer <= GL_COLOR_ATTACHMENT15_EXT) ? GL_INVALID_OPERATION
                                                                                                                              : GL_INVALID_ENUM);
        return;
    }
    GLenum &target = bound != nullptr ? (draw ? bound->drawBuffer : bound->readBuffer) : (draw ? framebuffers.windowDrawBuffer : framebuffers.windowReadBuffer);
    target = buffer;
    SurfaceChanged(*context);
}

}  // namespace

bool QueryFramebufferObjectState(Context &context, GLenum name, StateValue &value)
{
    const FramebufferState &framebuffers = *context.framebuffers;
    const FramebufferObject *bound = framebuffers.bound;
    switch (name) {
    case GL_FRAMEBUFFER_BINDING_EXT:
        value.Set(Kind::INTEGER, {bound != nullptr ? static_cast<double>(bound->name) : 0.0});
        return true;
    case GL_RENDERBUFFER_BINDING_EXT:
        value.Set(Kind::INTEGER, {framebuffers.boundRenderbuffer != nullptr ? static_cast<double>(framebuffers.boundRenderbuffer->name) : 0.0});
        return true;
    case GL_MAX_COLOR_ATTACHMENTS_EXT:
        value.Set(Kind::INTEGER, {MAX_COLOR_ATTACHMENTS});
        return true;
    case GL_MAX_RENDERBUFFER_SIZE_EXT:
        value.Set(Kind::INTEGER, {MAX_RENDERBUFFER_SIZE});
        return true;
    case GL_DRAW_BUFFER:
        value.Set(Kind::INTEGER, {static_cast<double>(bound != nullptr ? bound->drawBuffer : framebuffers.windowDrawBuffer)});
        return true;
    case GL_READ_BUFFER:
        value.Set(Kind::INTEGER, {static_cast<double>(bound != nullptr ? bound->readBuffer : framebuffers.windowReadBuffer)});
        return true;
    default:
        return false;
    }
}

// --- Renderbuffers

extern "C" GLboolean APIENTRY glIsRenderbufferEXT(GLuint name)
{
    Context *context = ContextForCommand();
    if (context == nullptr || name == 0)
        return GL_FALSE;
    auto found = context->framebuffers->renderbuffers.find(name);
    return found != context->framebuffers->renderbuffers.end() && found->second ? GL_TRUE : GL_FALSE;
}

extern "C" void APIENTRY glGenRenderbuffersEXT(GLsizei count, GLuint *names)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (count < 0) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        FramebufferState &framebuffers = *context->framebuffers;
        for (GLsizei index = 0; index < count; index++) {
            while (framebuffers.nextRenderbufferName == 0 || framebuffers.renderbuffers.contains(framebuffers.nextRenderbufferName))
                framebuffers.nextRenderbufferName++;
            names[index] = framebuffers.nextRenderbufferName++;
            framebuffers.renderbuffers[names[index]] = nullptr;
        }
    });
}

extern "C" void APIENTRY glBindRenderbufferEXT(GLenum target, GLuint name)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (target != GL_RENDERBUFFER_EXT) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        FramebufferState &framebuffers = *context->framebuffers;
        if (name == 0) {
            framebuffers.boundRenderbuffer = nullptr;
            return;
        }
        // A name not in use yet makes an object (EXT_framebuffer_object §4.4.2.1).
        std::unique_ptr<RenderbufferObject> &object = framebuffers.renderbuffers[name];
        if (!object) {
            object = std::make_unique<RenderbufferObject>();
            object->name = name;
        }
        framebuffers.boundRenderbuffer = object.get();
    });
}

extern "C" void APIENTRY glDeleteRenderbuffersEXT(GLsizei count, const GLuint *names)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (count < 0) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    FramebufferState &framebuffers = *context->framebuffers;
    for (GLsizei index = 0; index < count; index++) {
        auto found = framebuffers.renderbuffers.find(names[index]);
        if (names[index] == 0 || found == framebuffers.renderbuffers.end())
            continue;
        if (RenderbufferObject *renderbuffer = found->second.get()) {
            DetachRenderbuffer(*context, *renderbuffer);
            FreeWhenUnused(*context, renderbuffer->use, renderbuffer->memory);
        }
        framebuffers.renderbuffers.erase(found);
    }
}

extern "C" void APIENTRY glRenderbufferStorageEXT(GLenum target, GLenum internalFormat, GLsizei width, GLsizei height)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        RenderbufferObject *renderbuffer = BoundRenderbufferFor(*context, target);
        if (renderbuffer == nullptr)
            return;
        if (width < 0 || height < 0 || width > MAX_RENDERBUFFER_SIZE || height > MAX_RENDERBUFFER_SIZE) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        static_cast<void>(DefineRenderbuffer(*context, *renderbuffer, internalFormat, width, height));
    });
}

extern "C" void APIENTRY glGetRenderbufferParameterivEXT(GLenum target, GLenum name, GLint *value)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    RenderbufferObject *renderbuffer = BoundRenderbufferFor(*context, target);
    if (renderbuffer != nullptr && !RenderbufferParameter(*renderbuffer, name, value))
        RecordError(*context, GL_INVALID_ENUM);
}

// --- Framebuffer objects

extern "C" GLboolean APIENTRY glIsFramebufferEXT(GLuint name)
{
    Context *context = ContextForCommand();
    if (context == nullptr || name == 0)
        return GL_FALSE;
    auto found = context->framebuffers->framebuffers.find(name);
    return found != context->framebuffers->framebuffers.end() && found->second ? GL_TRUE : GL_FALSE;
}

extern "C" void APIENTRY glGenFramebuffersEXT(GLsizei count, GLuint *names)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (count < 0) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        FramebufferState &framebuffers = *context->framebuffers;
        for (GLsizei index = 0; index < count; index++) {
            while (framebuffers.nextFramebufferName == 0 || framebuffers.framebuffers.contains(framebuffers.nextFramebufferName))
                framebuffers.nextFramebufferName++;
            names[index] = framebuffers.nextFramebufferName++;
            framebuffers.framebuffers[names[index]] = nullptr;
        }
    });
}

extern "C" void APIENTRY glBindFramebufferEXT(GLenum target, GLuint name)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (target != GL_FRAMEBUFFER_EXT) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        FramebufferState &framebuffers = *context->framebuffers;
        FramebufferObject *next = nullptr;
        if (name != 0) {
            std::unique_ptr<FramebufferObject> &object = framebuffers.framebuffers[name];
            if (!object) {
                object = std::make_unique<FramebufferObject>();
                object->name = name;
            }
            next = object.get();
        }
        if (next == framebuffers.bound)
            return;
        framebuffers.bound = next;
        SurfaceChanged(*context);
    });
}

extern "C" void APIENTRY glDeleteFramebuffersEXT(GLsizei count, const GLuint *names)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (count < 0) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    FramebufferState &framebuffers = *context->framebuffers;
    for (GLsizei index = 0; index < count; index++) {
        auto found = framebuffers.framebuffers.find(names[index]);
        if (names[index] == 0 || found == framebuffers.framebuffers.end())
            continue;
        // Deleting the bound framebuffer object binds the window's again.
        if (found->second && found->second.get() == framebuffers.bound) {
            framebuffers.bound = nullptr;
            SurfaceChanged(*context);
        }
        framebuffers.framebuffers.erase(found);
    }
}

extern "C" GLenum APIENTRY glCheckFramebufferStatusEXT(GLenum target)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return 0;
    if (target != GL_FRAMEBUFFER_EXT) {
        RecordError(*context, GL_INVALID_ENUM);
        return 0;
    }
    const FramebufferObject *bound = context->framebuffers->bound;
    return bound != nullptr ? FramebufferStatus(*bound) : GL_FRAMEBUFFER_COMPLETE_EXT;
}

extern "C" void APIENTRY glFramebufferTexture1DEXT(GLenum target, GLenum attachment, GLenum textureTarget, GLuint texture, GLint level)
{
    GuardAllocations([&] {
        FramebufferTexture(1, target, attachment, textureTarget, texture, level, 0);
    });
}

extern "C" void APIENTRY glFramebufferTexture2DEXT(GLenum target, GLenum attachment, GLenum textureTarget, GLuint texture, GLint level)
{
    GuardAllocations([&] {
        FramebufferTexture(2, target, attachment, textureTarget, texture, level, 0);
    });
}

// A 3D texture's slice is recorded and never complete: the NV2A's swizzled 3D textures interleave their slices.
extern "C" void APIENTRY glFramebufferTexture3DEXT(GLenum target, GLenum attachment, GLenum textureTarget, GLuint texture, GLint level, GLint zOffset)
{
    GuardAllocations([&] {
        FramebufferTexture(3, target, attachment, textureTarget, texture, level, zOffset);
    });
}

extern "C" void APIENTRY glFramebufferRenderbufferEXT(GLenum target, GLenum attachmentName, GLenum renderbufferTarget, GLuint name)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        Attachment *attachment = AttachmentForCommand(*context, target, attachmentName);
        if (attachment == nullptr)
            return;
        if (renderbufferTarget != GL_RENDERBUFFER_EXT) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        if (name == 0) {
            Attach(*context, *attachment, Attachment{});
            return;
        }
        auto found = context->framebuffers->renderbuffers.find(name);
        RenderbufferObject *renderbuffer = found != context->framebuffers->renderbuffers.end() ? found->second.get() : nullptr;
        if (renderbuffer == nullptr) {
            RecordError(*context, GL_INVALID_OPERATION);
            return;
        }
        Attachment value;
        value.type = GL_RENDERBUFFER_EXT;
        value.name = name;
        value.renderbuffer = renderbuffer;
        Attach(*context, *attachment, value);
    });
}

extern "C" void APIENTRY glGetFramebufferAttachmentParameterivEXT(GLenum target, GLenum attachmentName, GLenum name, GLint *value)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    Attachment *attachment = AttachmentForCommand(*context, target, attachmentName);
    if (attachment != nullptr && !AttachmentParameter(*attachment, name, value))
        RecordError(*context, GL_INVALID_ENUM);
}

// The levels below the base level from it, every one down to 1 x 1 (a CPU box filter, once the GPU has drawn the base
// level).
extern "C" void APIENTRY glGenerateMipmapEXT(GLenum target)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (target != GL_TEXTURE_1D && target != GL_TEXTURE_2D && target != GL_TEXTURE_3D && target != GL_TEXTURE_CUBE_MAP) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        std::optional<TextureTarget> kind = FindTextureTarget(target);
        GenerateMipmaps(*context, BoundTexture(*context, *kind), true);
    });
}

// The same under its OpenGL 3.0 and OpenGL ES 2.0 name, which code written for later versions calls.
extern "C" void APIENTRY glGenerateMipmap(GLenum target)
{
    glGenerateMipmapEXT(target);
}

// --- Draw and read buffers

extern "C" void APIENTRY glDrawBuffer(GLenum buffer)
{
    if (RecordInList([=] { glDrawBuffer(buffer); }))
        return;
    SetBuffer(buffer, true);
}

extern "C" void APIENTRY glReadBuffer(GLenum buffer)
{
    if (RecordInList([=] { glReadBuffer(buffer); }))
        return;
    SetBuffer(buffer, false);
}

// --- ARB_multisample's coverage (recorded: the NV2A has no coverage mask GL can name)

extern "C" void APIENTRY glSampleCoverage(GLclampf value, GLboolean invert)
{
    if (RecordInList([=] { glSampleCoverage(value, invert); }))
        return;
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    context->state.multisample.coverageValue = std::clamp(value, 0.0f, 1.0f);
    context->state.multisample.coverageInvert = invert != GL_FALSE;
}

extern "C" void APIENTRY glSampleCoverageARB(GLclampf value, GLboolean invert)
{
    glSampleCoverage(value, invert);
}

}  // namespace xodk::graphics::gl
