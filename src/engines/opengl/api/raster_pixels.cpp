// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The raster position and glDrawPixels (GL 1.5 §2.13, §3.6.4, ARB_window_pos):
// glRasterPos transforms its point as a vertex is (model-view, projection, viewport) and keeps it with the current
// colour while it lies in the clip volume; glWindowPos takes window coordinates as they are. glDrawPixels draws its
// image as a textured quad at the raster position (glPixelZoom's size), through the title's fragment operations
// (blending, the alpha, depth and stencil tests, the write masks, the scissor; not texturing or fog): the image goes into
// a rectangle texture of its own. Colour formats only: GL_COLOR_INDEX, GL_STENCIL_INDEX and GL_DEPTH_COMPONENT images
// are GL_INVALID_OPERATION (a documented deviation).

#include "engines/opengl/api/api.h"

#include "engines/opengl/framebuffer/framebuffers.h"
#include "engines/opengl/state/display_lists.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace xodk::graphics::gl {

namespace {

using Kind = StateValue::Kind;

Context *ContextForCommand()
{
    Context *context = CurrentContext();
    if (context == nullptr || IsInsideBeginEnd(*context))
        return nullptr;
    return context;
}

// --- The raster position

void SetRasterPosition(GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    State &state = context->state;
    RasterState &raster = state.raster;
    vec4 object = {x, y, z, w};
    vec4 eye;
    vec4 clip;
    glm_mat4_mulv(state.transform.modelView.Top(), object, eye);
    glm_mat4_mulv(state.transform.projection.Top(), eye, clip);
    raster.valid = clip[3] > 0.0f && std::abs(clip[0]) <= clip[3] && std::abs(clip[1]) <= clip[3] && std::abs(clip[2]) <= clip[3];
    if (!raster.valid)
        return;
    const GLint *viewport = state.transform.viewport;
    const GLfloat *depthRange = state.transform.depthRange;
    raster.position[0] = static_cast<float>(viewport[0]) + (clip[0] / clip[3] + 1.0f) * static_cast<float>(viewport[2]) / 2.0f;
    raster.position[1] = static_cast<float>(viewport[1]) + (clip[1] / clip[3] + 1.0f) * static_cast<float>(viewport[3]) / 2.0f;
    raster.position[2] = depthRange[0] + (depthRange[1] - depthRange[0]) * (clip[2] / clip[3] + 1.0f) / 2.0f;
    raster.position[3] = clip[3];
    std::memcpy(raster.color, state.current.color, sizeof(raster.color));
    std::memcpy(raster.textureCoordinates, state.current.textureCoordinates[0], sizeof(raster.textureCoordinates));
}

void SetWindowPosition(GLfloat x, GLfloat y, GLfloat z)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    State &state = context->state;
    RasterState &raster = state.raster;
    const GLfloat *depthRange = state.transform.depthRange;
    raster.valid = true;
    raster.position[0] = x;
    raster.position[1] = y;
    raster.position[2] = depthRange[0] + (depthRange[1] - depthRange[0]) * std::clamp(z, 0.0f, 1.0f);
    raster.position[3] = 1.0f;
    std::memcpy(raster.color, state.current.color, sizeof(raster.color));
    std::memcpy(raster.textureCoordinates, state.current.textureCoordinates[0], sizeof(raster.textureCoordinates));
}

// --- glDrawPixels

// Draws width x height pixels of format and type (laid out by the unpack state) at the raster position.
void DrawPixelsNow(Context &context, GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels)
{
    const State &state = context.state;
    const RasterState &raster = state.raster;
    if (!raster.valid || width == 0 || height == 0 || pixels == nullptr || !IsSurfaceComplete(context))
        return;
    std::optional<InternalFormat> internal = FindInternalFormat(GL_RGBA8, format, type, false);
    if (!internal)
        return;
    TextureObject &texture = context.framebuffers->drawPixelsTexture;
    texture.target = GL_TEXTURE_RECTANGLE_ARB;
    texture.minFilter = GL_NEAREST;
    texture.magFilter = GL_NEAREST;
    texture.wrapS = GL_CLAMP_TO_EDGE;
    texture.wrapT = GL_CLAMP_TO_EDGE;
    TextureParametersChanged(texture);
    ImageSpecification image{0, 0, GL_RGBA8, *internal, width, height, 1, 0};
    if (!DefineImage(context, texture, image))
        return;
    PixelLayout layout = LayoutOf(state.pixelStore.unpack, pixels, width, height, format, type);
    WriteImage(context, texture, ImageRegion{0, 0, 0, 0, 0, width, height, 1}, layout, format, type);

    // The title's fragment operations, everything before them off.
    ColorBufferState color = state.color;
    DepthState depth = state.depth;
    StencilState stencil = state.stencil;
    ScissorState scissor = state.scissor;
    BlendState blend = state.fixedFunction.blend;
    AlphaTestState alphaTest = state.fixedFunction.alphaTest;
    StencilFaceState stencilFaces = state.fixedFunction.stencil;
    LogicOperationState logicOperation = state.fixedFunction.logicOperation;
    TextureObject *image0 = &texture;
    auto setUp = [&](State &pass) {
        pass.color = color;
        pass.depth = depth;
        pass.stencil = stencil;
        pass.scissor = scissor;
        pass.fixedFunction.blend = blend;
        pass.fixedFunction.alphaTest = alphaTest;
        pass.fixedFunction.stencil = stencilFaces;
        pass.fixedFunction.logicOperation = logicOperation;
        TextureUnit &unit = pass.texture.units[0];
        unit.enabledTargets = 1u << static_cast<int>(TextureTarget::RECTANGLE);
        unit.bound[static_cast<int>(TextureTarget::RECTANGLE)] = image0;
        unit.environment.mode = GL_REPLACE;
    };
    float x0 = raster.position[0];
    float y0 = raster.position[1];
    float x1 = x0 + static_cast<float>(width) * raster.zoomX;
    float y1 = y0 + static_cast<float>(height) * raster.zoomY;
    auto texelsWide = static_cast<float>(width);
    auto texelsHigh = static_cast<float>(height);
    // The pass's glOrtho of -1 to 1 puts z = 1 - 2 d at depth d.
    PassQuad quad{{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}},
                  1.0f - 2.0f * raster.position[2],
                  {{0.0f, 0.0f}, {texelsWide, 0.0f}, {texelsWide, texelsHigh}, {0.0f, texelsHigh}},
                  true};
    DrawPassQuad(context, "OpenGL: glDrawPixels", setUp, quad);
}

}  // namespace

bool QueryRasterState(const Context &context, GLenum name, StateValue &value)
{
    const RasterState &raster = context.state.raster;
    switch (name) {
    case GL_CURRENT_RASTER_POSITION:
        value.Set(Kind::FLOAT, {raster.position[0], raster.position[1], raster.position[2], raster.position[3]});
        return true;
    case GL_CURRENT_RASTER_POSITION_VALID:
        value.Set(Kind::BOOLEAN, {raster.valid ? 1.0 : 0.0});
        return true;
    case GL_CURRENT_RASTER_COLOR:
        value.Set(Kind::NORMALIZED, {raster.color[0], raster.color[1], raster.color[2], raster.color[3]});
        return true;
    case GL_CURRENT_RASTER_TEXTURE_COORDS:
        value.Set(Kind::FLOAT, {raster.textureCoordinates[0], raster.textureCoordinates[1], raster.textureCoordinates[2], raster.textureCoordinates[3]});
        return true;
    case GL_CURRENT_RASTER_DISTANCE:
        value.Set(Kind::FLOAT, {0.0});
        return true;
    case GL_ZOOM_X:
        value.Set(Kind::FLOAT, {raster.zoomX});
        return true;
    case GL_ZOOM_Y:
        value.Set(Kind::FLOAT, {raster.zoomY});
        return true;
    default:
        return false;
    }
}

extern "C" void APIENTRY glDrawPixels(GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels)
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && IsRecording(*context)) {
            // The pixels are kept (tightly, as the default unpack state lays them out) and drawn when the list runs.
            std::shared_ptr<std::vector<uint8_t>> copy;
            if (pixels != nullptr && IsValidPixelFormat(format, type) && width > 0 && height > 0) {
                PixelLayout layout = LayoutOf(context->state.pixelStore.unpack, pixels, width, height, format, type);
                size_t rowBytes = static_cast<size_t>(width) * layout.pixelBytes;
                copy = std::make_shared<std::vector<uint8_t>>(rowBytes * static_cast<size_t>(height));
                for (GLsizei row = 0; row < height; row++)
                    std::memcpy(copy->data() + static_cast<size_t>(row) * rowBytes, layout.pixels + static_cast<size_t>(row) * layout.rowBytes, rowBytes);
            }
            RecordCommand(*context, [=] {
                Context *current = CurrentContext();
                if (current == nullptr)
                    return;
                PixelStore saved = current->state.pixelStore.unpack;
                current->state.pixelStore.unpack = PixelStore{};
                current->state.pixelStore.unpack.alignment = 1;
                glDrawPixels(width, height, format, type, copy ? copy->data() : nullptr);
                current->state.pixelStore.unpack = saved;
            });
            if (!ExecutesCommands(*context))
                return;
        }
        context = ContextForCommand();
        if (context == nullptr)
            return;
        if (width < 0 || height < 0) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        if (!IsValidPixelFormat(format, type) && format != GL_STENCIL_INDEX) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        if (format == GL_COLOR_INDEX || format == GL_STENCIL_INDEX || IsDepthPixelFormat(format)) {
            RecordError(*context, GL_INVALID_OPERATION);
            return;
        }
        DrawPixelsNow(*context, width, height, format, type, pixels);
    });
}

extern "C" void APIENTRY glPixelZoom(GLfloat x, GLfloat y)
{
    if (RecordInList([=] { glPixelZoom(x, y); }))
        return;
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    context->state.raster.zoomX = x;
    context->state.raster.zoomY = y;
}

// --- glRasterPos

extern "C" void APIENTRY glRasterPos4f(GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
    if (RecordInList([=] { glRasterPos4f(x, y, z, w); }))
        return;
    SetRasterPosition(x, y, z, w);
}

extern "C" void APIENTRY glRasterPos2d(GLdouble x, GLdouble y)
{
    glRasterPos4f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), 0.0f, 1.0f);
}

extern "C" void APIENTRY glRasterPos2f(GLfloat x, GLfloat y)
{
    glRasterPos4f(x, y, 0.0f, 1.0f);
}

extern "C" void APIENTRY glRasterPos2i(GLint x, GLint y)
{
    glRasterPos4f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), 0.0f, 1.0f);
}

extern "C" void APIENTRY glRasterPos2s(GLshort x, GLshort y)
{
    glRasterPos4f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), 0.0f, 1.0f);
}

extern "C" void APIENTRY glRasterPos3d(GLdouble x, GLdouble y, GLdouble z)
{
    glRasterPos4f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), static_cast<GLfloat>(z), 1.0f);
}

extern "C" void APIENTRY glRasterPos3f(GLfloat x, GLfloat y, GLfloat z)
{
    glRasterPos4f(x, y, z, 1.0f);
}

extern "C" void APIENTRY glRasterPos3i(GLint x, GLint y, GLint z)
{
    glRasterPos4f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), static_cast<GLfloat>(z), 1.0f);
}

extern "C" void APIENTRY glRasterPos3s(GLshort x, GLshort y, GLshort z)
{
    glRasterPos4f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), static_cast<GLfloat>(z), 1.0f);
}

extern "C" void APIENTRY glRasterPos4d(GLdouble x, GLdouble y, GLdouble z, GLdouble w)
{
    glRasterPos4f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), static_cast<GLfloat>(z), static_cast<GLfloat>(w));
}

extern "C" void APIENTRY glRasterPos4i(GLint x, GLint y, GLint z, GLint w)
{
    glRasterPos4f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), static_cast<GLfloat>(z), static_cast<GLfloat>(w));
}

extern "C" void APIENTRY glRasterPos4s(GLshort x, GLshort y, GLshort z, GLshort w)
{
    glRasterPos4f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), static_cast<GLfloat>(z), static_cast<GLfloat>(w));
}

extern "C" void APIENTRY glRasterPos2dv(const GLdouble *v)
{
    glRasterPos2d(v[0], v[1]);
}

extern "C" void APIENTRY glRasterPos2fv(const GLfloat *v)
{
    glRasterPos2f(v[0], v[1]);
}

extern "C" void APIENTRY glRasterPos2iv(const GLint *v)
{
    glRasterPos2i(v[0], v[1]);
}

extern "C" void APIENTRY glRasterPos2sv(const GLshort *v)
{
    glRasterPos2s(v[0], v[1]);
}

extern "C" void APIENTRY glRasterPos3dv(const GLdouble *v)
{
    glRasterPos3d(v[0], v[1], v[2]);
}

extern "C" void APIENTRY glRasterPos3fv(const GLfloat *v)
{
    glRasterPos3f(v[0], v[1], v[2]);
}

extern "C" void APIENTRY glRasterPos3iv(const GLint *v)
{
    glRasterPos3i(v[0], v[1], v[2]);
}

extern "C" void APIENTRY glRasterPos3sv(const GLshort *v)
{
    glRasterPos3s(v[0], v[1], v[2]);
}

extern "C" void APIENTRY glRasterPos4dv(const GLdouble *v)
{
    glRasterPos4d(v[0], v[1], v[2], v[3]);
}

extern "C" void APIENTRY glRasterPos4fv(const GLfloat *v)
{
    glRasterPos4f(v[0], v[1], v[2], v[3]);
}

extern "C" void APIENTRY glRasterPos4iv(const GLint *v)
{
    glRasterPos4i(v[0], v[1], v[2], v[3]);
}

extern "C" void APIENTRY glRasterPos4sv(const GLshort *v)
{
    glRasterPos4s(v[0], v[1], v[2], v[3]);
}

// --- glWindowPos (GL 1.4, ARB_window_pos)

extern "C" void APIENTRY glWindowPos3f(GLfloat x, GLfloat y, GLfloat z)
{
    if (RecordInList([=] { glWindowPos3f(x, y, z); }))
        return;
    SetWindowPosition(x, y, z);
}

extern "C" void APIENTRY glWindowPos2d(GLdouble x, GLdouble y)
{
    glWindowPos3f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), 0.0f);
}

extern "C" void APIENTRY glWindowPos2f(GLfloat x, GLfloat y)
{
    glWindowPos3f(x, y, 0.0f);
}

extern "C" void APIENTRY glWindowPos2i(GLint x, GLint y)
{
    glWindowPos3f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), 0.0f);
}

extern "C" void APIENTRY glWindowPos2s(GLshort x, GLshort y)
{
    glWindowPos3f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), 0.0f);
}

extern "C" void APIENTRY glWindowPos3d(GLdouble x, GLdouble y, GLdouble z)
{
    glWindowPos3f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), static_cast<GLfloat>(z));
}

extern "C" void APIENTRY glWindowPos3i(GLint x, GLint y, GLint z)
{
    glWindowPos3f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), static_cast<GLfloat>(z));
}

extern "C" void APIENTRY glWindowPos3s(GLshort x, GLshort y, GLshort z)
{
    glWindowPos3f(static_cast<GLfloat>(x), static_cast<GLfloat>(y), static_cast<GLfloat>(z));
}

extern "C" void APIENTRY glWindowPos2dv(const GLdouble *v)
{
    glWindowPos2d(v[0], v[1]);
}

extern "C" void APIENTRY glWindowPos2fv(const GLfloat *v)
{
    glWindowPos2f(v[0], v[1]);
}

extern "C" void APIENTRY glWindowPos2iv(const GLint *v)
{
    glWindowPos2i(v[0], v[1]);
}

extern "C" void APIENTRY glWindowPos2sv(const GLshort *v)
{
    glWindowPos2s(v[0], v[1]);
}

extern "C" void APIENTRY glWindowPos3dv(const GLdouble *v)
{
    glWindowPos3d(v[0], v[1], v[2]);
}

extern "C" void APIENTRY glWindowPos3fv(const GLfloat *v)
{
    glWindowPos3f(v[0], v[1], v[2]);
}

extern "C" void APIENTRY glWindowPos3iv(const GLint *v)
{
    glWindowPos3i(v[0], v[1], v[2]);
}

extern "C" void APIENTRY glWindowPos3sv(const GLshort *v)
{
    glWindowPos3s(v[0], v[1], v[2]);
}

}  // namespace xodk::graphics::gl
