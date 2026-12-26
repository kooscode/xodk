// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Vertex specification (GL 1.5 §2.6, §2.8): glBegin and glEnd, the vertex arrays (positions, normals, colours,
// secondary colours, fog coordinates, four units' texture coordinates, edge flags; in client memory or the bound array
// buffer), glInterleavedArrays, glArrayElement, glDrawArrays, glDrawElements, glDrawRangeElements, glMultiDraw*,
// EXT_compiled_vertex_array's locks and glGetPointerv. The vertex and current value commands are in
// vertex_attributes.cpp. While a display list is compiled, an array draw becomes the pair of glArrayElement calls GL
// 1.5 §5.4 says it is, kept in the list.

#include "engines/opengl/api/api.h"

#include "engines/opengl/emit/emit_vertex_program.h"
#include "engines/opengl/geometry/geometry.h"
#include "engines/opengl/state/display_lists.h"
#include <algorithm>
#include <initializer_list>
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

// The context for a command outside glBegin/glEnd, or null.
Context *ContextForCommand()
{
    Context *context = CurrentContext();
    if (context == nullptr || IsInsideBeginEnd(*context))
        return nullptr;
    return context;
}

// Sets an array after checking its size, type and stride; types lists the types it takes. The array buffer bound now
// holds its data (pointer is then an offset into it). where is the entry point that called it, for the error report.
void SetArray(ClientArray &array, GLint size, GLenum type, GLsizei stride, const void *pointer, bool sizeValid, std::initializer_list<GLenum> types,
              std::source_location where = std::source_location::current())
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (!sizeValid || stride < 0) {
        RecordError(*context, GL_INVALID_VALUE, where);
        return;
    }
    if (std::find(types.begin(), types.end(), type) == types.end()) {
        RecordError(*context, GL_INVALID_ENUM, where);
        return;
    }
    array.size = size;
    array.type = type;
    array.stride = stride;
    array.pointer = pointer;
    array.buffer = context->state.buffers.array;
}

// The arrays of the current context (null without one).
VertexArrayState *Arrays()
{
    Context *context = CurrentContext();
    return context != nullptr ? &context->state.arrays : nullptr;
}

// Whether a draw's mode and count are valid; records the error when not.
bool CheckDraw(Context &context, GLenum mode, GLsizei count)
{
    if (count < 0) {
        RecordError(context, GL_INVALID_VALUE);
        return false;
    }
    if (!ToPrimitive(mode)) {
        RecordError(context, GL_INVALID_ENUM);
        return false;
    }
    // No draw while vertex programs are on without a loaded program.
    return IsRecording(context) || CheckVertexProgramForDraw(context);
}

bool IsIndexType(GLenum type)
{
    return type == GL_UNSIGNED_BYTE || type == GL_UNSIGNED_SHORT || type == GL_UNSIGNED_INT;
}

// An array draw compiled into a display list: the vertices index(0) to index(count - 1) as a pair.
template <typename Index>
void CompileArrayDraw(Context &context, GLenum mode, GLsizei count, Index index)
{
    BeginPrimitive(context, mode);
    for (GLsizei element = 0; element < count; element++)
        ArrayElement(context, index(element));
    EndPrimitive(context);
}

void DrawIndexed(GLenum mode, GLsizei count, GLenum type, const void *indices, GLuint start, GLuint end)
{
    Context *context = ContextForCommand();
    if (context == nullptr || !CheckDraw(*context, mode, count))
        return;
    if (!IsIndexType(type)) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (IsRecording(*context)) {
        // The indices are read now (from client memory; a list cannot hold buffer offsets).
        const auto *bytes = static_cast<const uint8_t *>(indices);
        if (bytes == nullptr)
            return;
        CompileArrayDraw(*context, mode, count, [bytes, type](GLsizei element) {
            auto position = static_cast<size_t>(element);
            if (type == GL_UNSIGNED_BYTE)
                return static_cast<GLint>(bytes[position]);
            if (type == GL_UNSIGNED_SHORT)
                return static_cast<GLint>(reinterpret_cast<const GLushort *>(bytes)[position]);
            return static_cast<GLint>(reinterpret_cast<const GLuint *>(bytes)[position]);
        });
        return;
    }
    DrawElements(*context, mode, count, type, indices, start, end);
}

// One layout of glInterleavedArrays (GL 1.5 table 2.5): sizes of the texture coordinates, colour (4 with bytes) and
// vertex; whether it has normals and byte colours.
struct InterleavedLayout {
    GLenum format;
    GLint textureSize;
    GLint colorSize;
    bool byteColor;
    bool normal;
    GLint vertexSize;
};

constexpr InterleavedLayout INTERLEAVED_LAYOUTS[] = {
    {GL_V2F, 0, 0, false, false, 2},          {GL_V3F, 0, 0, false, false, 3},          {GL_C4UB_V2F, 0, 4, true, false, 2},
    {GL_C4UB_V3F, 0, 4, true, false, 3},      {GL_C3F_V3F, 0, 3, false, false, 3},      {GL_N3F_V3F, 0, 0, false, true, 3},
    {GL_C4F_N3F_V3F, 0, 4, false, true, 3},   {GL_T2F_V3F, 2, 0, false, false, 3},      {GL_T4F_V4F, 4, 0, false, false, 4},
    {GL_T2F_C4UB_V3F, 2, 4, true, false, 3},  {GL_T2F_C3F_V3F, 2, 3, false, false, 3},  {GL_T2F_N3F_V3F, 2, 0, false, true, 3},
    {GL_T2F_C4F_N3F_V3F, 2, 4, false, true, 3}, {GL_T4F_C4F_N3F_V4F, 4, 4, false, true, 4},
};

}  // namespace

// --- glBegin and glEnd

extern "C" void APIENTRY glBegin(GLenum mode)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (!ToPrimitive(mode)) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (!IsRecording(*context) && !CheckVertexProgramForDraw(*context))
        return;
    // The pair's draws (a full batch while vertices come, the rest at glEnd) are the code's that called glBegin.
    if (profile::RecordsDraws() || profile::WhatIfSite() != 0) [[unlikely]]
        profile::detail::drawCallSite = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    BeginPrimitive(*context, mode);
}

extern "C" void APIENTRY glEnd()
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context == nullptr)
            return;
        if (!context->immediate.inside) {
            RecordError(*context, GL_INVALID_OPERATION);
            return;
        }
        EndPrimitive(*context);
    });
    profile::detail::drawCallSite = 0;
}

// --- The arrays

extern "C" void APIENTRY glVertexPointer(GLint size, GLenum type, GLsizei stride, const void *pointer)
{
    if (VertexArrayState *arrays = Arrays())
        SetArray(arrays->vertex, size, type, stride, pointer, size >= 2 && size <= 4, {GL_SHORT, GL_INT, GL_FLOAT, GL_DOUBLE, GL_FIXED, GL_BYTE});
}

extern "C" void APIENTRY glColorPointer(GLint size, GLenum type, GLsizei stride, const void *pointer)
{
    if (VertexArrayState *arrays = Arrays()) {
        SetArray(arrays->color, size, type, stride, pointer, size == 3 || size == 4,
                 {GL_BYTE, GL_UNSIGNED_BYTE, GL_SHORT, GL_UNSIGNED_SHORT, GL_INT, GL_UNSIGNED_INT, GL_FLOAT, GL_DOUBLE, GL_FIXED});
    }
}

extern "C" void APIENTRY glNormalPointer(GLenum type, GLsizei stride, const void *pointer)
{
    if (VertexArrayState *arrays = Arrays())
        SetArray(arrays->normal, 3, type, stride, pointer, true, {GL_BYTE, GL_SHORT, GL_INT, GL_FLOAT, GL_DOUBLE, GL_FIXED});
}

extern "C" void APIENTRY glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const void *pointer)
{
    if (VertexArrayState *arrays = Arrays()) {
        SetArray(arrays->textureCoordinates[arrays->clientActiveUnit], size, type, stride, pointer, size >= 1 && size <= 4,
                 {GL_SHORT, GL_INT, GL_FLOAT, GL_DOUBLE, GL_FIXED, GL_BYTE});
    }
}

extern "C" void APIENTRY glSecondaryColorPointer(GLint size, GLenum type, GLsizei stride, const void *pointer)
{
    if (VertexArrayState *arrays = Arrays()) {
        SetArray(arrays->secondaryColor, size, type, stride, pointer, size == 3,
                 {GL_BYTE, GL_UNSIGNED_BYTE, GL_SHORT, GL_UNSIGNED_SHORT, GL_INT, GL_UNSIGNED_INT, GL_FLOAT, GL_DOUBLE});
    }
}

extern "C" void APIENTRY glSecondaryColorPointerEXT(GLint size, GLenum type, GLsizei stride, const void *pointer)
{
    glSecondaryColorPointer(size, type, stride, pointer);
}

extern "C" void APIENTRY glFogCoordPointer(GLenum type, GLsizei stride, const void *pointer)
{
    if (VertexArrayState *arrays = Arrays())
        SetArray(arrays->fogCoordinate, 1, type, stride, pointer, true, {GL_FLOAT, GL_DOUBLE});
}

extern "C" void APIENTRY glFogCoordPointerEXT(GLenum type, GLsizei stride, const void *pointer)
{
    glFogCoordPointer(type, stride, pointer);
}

// Edge flags are kept but not drawn (the NV2A draws every edge).
extern "C" void APIENTRY glEdgeFlagPointer(GLsizei stride, const void *pointer)
{
    if (VertexArrayState *arrays = Arrays())
        SetArray(arrays->edgeFlag, 1, GL_BOOL, stride, pointer, true, {GL_BOOL});
}

extern "C" void APIENTRY glClientActiveTexture(GLenum texture)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (texture < GL_TEXTURE0 || texture >= GL_TEXTURE0 + TEXTURE_UNITS) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    context->state.arrays.clientActiveUnit = static_cast<int>(texture - GL_TEXTURE0);
}

extern "C" void APIENTRY glClientActiveTextureARB(GLenum texture)
{
    glClientActiveTexture(texture);
}

extern "C" void APIENTRY glInterleavedArrays(GLenum format, GLsizei stride, const void *pointer)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    const InterleavedLayout *layout = nullptr;
    for (const InterleavedLayout &candidate : INTERLEAVED_LAYOUTS) {
        if (candidate.format == format)
            layout = &candidate;
    }
    if (layout == nullptr) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    if (stride < 0) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    GLsizei colorBytes = layout->colorSize == 0 ? 0 : layout->byteColor ? 4 : layout->colorSize * static_cast<GLsizei>(sizeof(GLfloat));
    GLsizei colorOffset = layout->textureSize * static_cast<GLsizei>(sizeof(GLfloat));
    GLsizei normalOffset = colorOffset + colorBytes;
    GLsizei vertexOffset = normalOffset + (layout->normal ? 3 * static_cast<GLsizei>(sizeof(GLfloat)) : 0);
    GLsizei size = vertexOffset + layout->vertexSize * static_cast<GLsizei>(sizeof(GLfloat));
    GLsizei step = stride != 0 ? stride : size;
    const auto *base = static_cast<const uint8_t *>(pointer);
    VertexArrayState &arrays = context->state.arrays;
    GLuint buffer = context->state.buffers.array;
    ClientArray &textures = arrays.textureCoordinates[arrays.clientActiveUnit];
    textures = ClientArray{layout->textureSize > 0, layout->textureSize > 0 ? layout->textureSize : 4, GL_FLOAT, step, base, buffer};
    arrays.color = ClientArray{layout->colorSize > 0, layout->colorSize > 0 ? layout->colorSize : 4,
                               static_cast<GLenum>(layout->byteColor ? GL_UNSIGNED_BYTE : GL_FLOAT), step, base + colorOffset, buffer, true};
    arrays.normal = ClientArray{layout->normal, 3, GL_FLOAT, step, base + normalOffset, buffer, true};
    arrays.vertex = ClientArray{true, layout->vertexSize, GL_FLOAT, step, base + vertexOffset, buffer};
    arrays.edgeFlag.enabled = false;
    arrays.secondaryColor.enabled = false;
    arrays.fogCoordinate.enabled = false;
}

extern "C" void APIENTRY glGetPointerv(GLenum name, void **values)
{
    Context *context = ContextForCommand();
    if (context == nullptr || values == nullptr)
        return;
    VertexArrayState &arrays = context->state.arrays;
    const void *pointer = nullptr;
    switch (name) {
    case GL_VERTEX_ARRAY_POINTER:
        pointer = arrays.vertex.pointer;
        break;
    case GL_NORMAL_ARRAY_POINTER:
        pointer = arrays.normal.pointer;
        break;
    case GL_COLOR_ARRAY_POINTER:
        pointer = arrays.color.pointer;
        break;
    case GL_SECONDARY_COLOR_ARRAY_POINTER:
        pointer = arrays.secondaryColor.pointer;
        break;
    case GL_FOG_COORD_ARRAY_POINTER:
        pointer = arrays.fogCoordinate.pointer;
        break;
    case GL_TEXTURE_COORD_ARRAY_POINTER:
        pointer = arrays.textureCoordinates[arrays.clientActiveUnit].pointer;
        break;
    case GL_EDGE_FLAG_ARRAY_POINTER:
        pointer = arrays.edgeFlag.pointer;
        break;
    case GL_INDEX_ARRAY_POINTER:
    case GL_FEEDBACK_BUFFER_POINTER:
    case GL_SELECTION_BUFFER_POINTER:
        break;
    default:
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    *values = const_cast<void *>(pointer);
}

extern "C" void APIENTRY glGetPointervEXT(GLenum name, void **values)
{
    glGetPointerv(name, values);
}

// EXT_compiled_vertex_array: the locked range is kept for glGet; draws stage their client arrays as without a lock.
// Reusing a locked draw's copies for the next draw saved too little for multi-pass renderers that refill their
// per-stage arrays (9% of the bytes in the Quake3 port) and measured slower on a 1.6.
extern "C" void APIENTRY glLockArraysEXT(GLint first, GLsizei count)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (first < 0 || count < 0) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    context->state.arrays.lockedFirst = first;
    context->state.arrays.lockedCount = count;
}

extern "C" void APIENTRY glUnlockArraysEXT()
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    context->state.arrays.lockedFirst = 0;
    context->state.arrays.lockedCount = 0;
}

// --- Drawing from the arrays

// Inside a pair, a vertex from the arrays.
extern "C" void APIENTRY glArrayElement(GLint index)
{
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context == nullptr || !context->immediate.inside)
            return;
        ArrayElement(*context, index);
    });
}

extern "C" void APIENTRY glArrayElementEXT(GLint index)
{
    glArrayElement(index);
}

extern "C" void APIENTRY glDrawArrays(GLenum mode, GLint first, GLsizei count)
{
    profile::DrawCallSite callSite(__builtin_return_address(0));
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (first < 0) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        if (!CheckDraw(*context, mode, count))
            return;
        if (IsRecording(*context)) {
            CompileArrayDraw(*context, mode, count, [first](GLsizei element) {
                return first + element;
            });
            return;
        }
        DrawArrays(*context, mode, first, count);
    });
}

extern "C" void APIENTRY glDrawArraysEXT(GLenum mode, GLint first, GLsizei count)
{
    profile::DrawCallSite callSite(__builtin_return_address(0));
    glDrawArrays(mode, first, count);
}

extern "C" void APIENTRY glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices)
{
    profile::DrawCallSite callSite(__builtin_return_address(0));
    GuardAllocations([&] {
        DrawIndexed(mode, count, type, indices, 1, 0);
    });
}

extern "C" void APIENTRY glDrawRangeElements(GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const void *indices)
{
    profile::DrawCallSite callSite(__builtin_return_address(0));
    GuardAllocations([&] {
        Context *context = CurrentContext();
        if (context != nullptr && end < start) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        DrawIndexed(mode, count, type, indices, start, end);
    });
}

extern "C" void APIENTRY glDrawRangeElementsEXT(GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const void *indices)
{
    profile::DrawCallSite callSite(__builtin_return_address(0));
    glDrawRangeElements(mode, start, end, count, type, indices);
}

extern "C" void APIENTRY glMultiDrawArrays(GLenum mode, const GLint *first, const GLsizei *count, GLsizei drawCount)
{
    profile::DrawCallSite callSite(__builtin_return_address(0));
    for (GLsizei draw = 0; draw < drawCount; draw++)
        glDrawArrays(mode, first[draw], count[draw]);
}

extern "C" void APIENTRY glMultiDrawArraysEXT(GLenum mode, const GLint *first, const GLsizei *count, GLsizei drawCount)
{
    profile::DrawCallSite callSite(__builtin_return_address(0));
    glMultiDrawArrays(mode, first, count, drawCount);
}

extern "C" void APIENTRY glMultiDrawElements(GLenum mode, const GLsizei *count, GLenum type, const void *const *indices, GLsizei drawCount)
{
    profile::DrawCallSite callSite(__builtin_return_address(0));
    for (GLsizei draw = 0; draw < drawCount; draw++)
        glDrawElements(mode, count[draw], type, indices[draw]);
}

extern "C" void APIENTRY glMultiDrawElementsEXT(GLenum mode, const GLsizei *count, GLenum type, const void *const *indices, GLsizei drawCount)
{
    profile::DrawCallSite callSite(__builtin_return_address(0));
    glMultiDrawElements(mode, count, type, indices, drawCount);
}

}  // namespace xodk::graphics::gl
