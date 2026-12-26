// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Buffer objects (GL 1.5 §2.9, ARB_vertex_buffer_object): names, bindings, data, mapping and their queries, with the
// ARB-suffixed names of the extension; and the glGet state of the vertex arrays. None of these is
// compiled into display lists. The memory is geometry/buffers.cpp.

#include "engines/opengl/api/api.h"

#include "engines/opengl/geometry/buffers.h"
#include "engines/opengl/geometry/geometry.h"
#include <cstring>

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

bool IsBufferTarget(GLenum target)
{
    return target == GL_ARRAY_BUFFER || target == GL_ELEMENT_ARRAY_BUFFER;
}

bool IsUsage(GLenum usage)
{
    return usage == GL_STREAM_DRAW || usage == GL_STREAM_READ || usage == GL_STREAM_COPY || usage == GL_STATIC_DRAW || usage == GL_STATIC_READ
           || usage == GL_STATIC_COPY || usage == GL_DYNAMIC_DRAW || usage == GL_DYNAMIC_READ || usage == GL_DYNAMIC_COPY;
}

// The buffer bound to target for a command that needs one; null with the error recorded (GL_INVALID_ENUM for a bad
// target, GL_INVALID_OPERATION with none bound or, unless mappedAllowed, while it is mapped).
BufferObject *BufferForCommand(Context &context, GLenum target, bool mappedAllowed)
{
    if (!IsBufferTarget(target)) {
        RecordError(context, GL_INVALID_ENUM);
        return nullptr;
    }
    BufferObject *buffer = BoundBuffer(context, target);
    if (buffer == nullptr || (buffer->mapped && !mappedAllowed)) {
        RecordError(context, GL_INVALID_OPERATION);
        return nullptr;
    }
    return buffer;
}

// The state of an array (GL 1.5 tables 6.6-6.8) the queries of queries.cpp and fixed_function_queries.cpp do not cover
// (a name of 0: not asked here).
bool QueryArray(const ClientArray &array, GLenum name, GLenum sizeName, GLenum typeName, GLenum strideName, GLenum bindingName, StateValue &value)
{
    if (name == sizeName && sizeName != 0)
        value.Set(Kind::INTEGER, {static_cast<double>(array.size)});
    else if (name == typeName && typeName != 0)
        value.Set(Kind::INTEGER, {static_cast<double>(array.type)});
    else if (name == strideName && strideName != 0)
        value.Set(Kind::INTEGER, {static_cast<double>(array.stride)});
    else if (name == bindingName)
        value.Set(Kind::INTEGER, {static_cast<double>(array.buffer)});
    else
        return false;
    return true;
}

}  // namespace

bool QueryBufferState(Context &context, GLenum name, StateValue &value)
{
    VertexArrayState &arrays = context.state.arrays;
    switch (name) {
    case GL_ARRAY_BUFFER_BINDING:
        value.Set(Kind::INTEGER, {static_cast<double>(context.state.buffers.array)});
        return true;
    case GL_ELEMENT_ARRAY_BUFFER_BINDING:
        value.Set(Kind::INTEGER, {static_cast<double>(context.state.buffers.elementArray)});
        return true;
    case GL_VERTEX_ARRAY_BUFFER_BINDING:
        value.Set(Kind::INTEGER, {static_cast<double>(arrays.vertex.buffer)});
        return true;
    case GL_NORMAL_ARRAY_BUFFER_BINDING:
        value.Set(Kind::INTEGER, {static_cast<double>(arrays.normal.buffer)});
        return true;
    case GL_COLOR_ARRAY_BUFFER_BINDING:
        value.Set(Kind::INTEGER, {static_cast<double>(arrays.color.buffer)});
        return true;
    case GL_ARRAY_ELEMENT_LOCK_FIRST_EXT:
        value.Set(Kind::INTEGER, {static_cast<double>(arrays.lockedFirst)});
        return true;
    case GL_ARRAY_ELEMENT_LOCK_COUNT_EXT:
        value.Set(Kind::INTEGER, {static_cast<double>(arrays.lockedCount)});
        return true;
    case GL_CURRENT_SECONDARY_COLOR: {
        const GLfloat *color = context.state.current.secondaryColor;
        value.Set(Kind::NORMALIZED, {color[0], color[1], color[2], color[3]});
        return true;
    }
    case GL_CURRENT_FOG_COORDINATE:
        value.Set(Kind::FLOAT, {context.state.current.fogCoordinate});
        return true;
    case GL_EDGE_FLAG:
        value.Set(Kind::BOOLEAN, {context.state.current.edgeFlag ? 1.0 : 0.0});
        return true;
    default:
        break;
    }
    const ClientArray &textures = arrays.textureCoordinates[arrays.clientActiveUnit];
    return QueryArray(textures, name, GL_TEXTURE_COORD_ARRAY_SIZE, GL_TEXTURE_COORD_ARRAY_TYPE, GL_TEXTURE_COORD_ARRAY_STRIDE,
                      GL_TEXTURE_COORD_ARRAY_BUFFER_BINDING, value)
           || QueryArray(arrays.secondaryColor, name, 0, 0, 0, GL_SECONDARY_COLOR_ARRAY_BUFFER_BINDING, value)
           || QueryArray(arrays.fogCoordinate, name, 0, 0, 0, GL_FOG_COORD_ARRAY_BUFFER_BINDING, value)
           || QueryArray(arrays.edgeFlag, name, 0, 0, GL_EDGE_FLAG_ARRAY_STRIDE, GL_EDGE_FLAG_ARRAY_BUFFER_BINDING, value);
}

// --- Names and bindings

extern "C" void APIENTRY glGenBuffers(GLsizei count, GLuint *names)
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
            while (objects.nextBufferName == 0 || objects.buffers.contains(objects.nextBufferName))
                objects.nextBufferName++;
            names[index] = objects.nextBufferName++;
            objects.buffers[names[index]] = nullptr;
        }
    });
}

extern "C" void APIENTRY glDeleteBuffers(GLsizei count, const GLuint *names)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (count < 0) {
        RecordError(*context, GL_INVALID_VALUE);
        return;
    }
    for (GLsizei index = 0; index < count; index++) {
        GLuint name = names[index];
        auto found = context->objects.buffers.find(name);
        if (name == 0 || found == context->objects.buffers.end())
            continue;
        // A deleted buffer is unbound from its targets and from the arrays (GL 1.5 §2.9).
        BufferBindings &bindings = context->state.buffers;
        if (bindings.array == name)
            bindings.array = 0;
        if (bindings.elementArray == name)
            bindings.elementArray = 0;
        UnbindArrayBuffer(context->state.arrays, name);
        if (found->second)
            FreeBuffer(*context, *found->second);
        context->objects.buffers.erase(found);
        context->objects.foundBufferName = 0;
        context->objects.foundBuffer = nullptr;
    }
}

extern "C" void APIENTRY glBindBuffer(GLenum target, GLuint name)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (!IsBufferTarget(target)) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        if (name != 0) {
            std::unique_ptr<BufferObject> &slot = context->objects.buffers[name];
            if (!slot) {
                slot = std::make_unique<BufferObject>();
                slot->name = name;
            }
            // Index data is read by the CPU (the NV2A takes indices inline): such buffers keep a copy from the start.
            if (target == GL_ELEMENT_ARRAY_BUFFER && !slot->hasCopy)
                static_cast<void>(ReadableData(*slot));
        }
        if (target == GL_ARRAY_BUFFER)
            context->state.buffers.array = name;
        else
            context->state.buffers.elementArray = name;
    });
}

extern "C" GLboolean APIENTRY glIsBuffer(GLuint name)
{
    Context *context = ContextForCommand();
    if (context == nullptr || name == 0)
        return GL_FALSE;
    auto found = context->objects.buffers.find(name);
    return found != context->objects.buffers.end() && found->second ? GL_TRUE : GL_FALSE;
}

// --- Data

extern "C" void APIENTRY glBufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        if (size < 0) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        if (!IsUsage(usage)) {
            RecordError(*context, GL_INVALID_ENUM);
            return;
        }
        if (BufferObject *buffer = BufferForCommand(*context, target, false))
            static_cast<void>(SetBufferData(*context, *buffer, size, data, usage));
    });
}

extern "C" void APIENTRY glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void *data)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        BufferObject *buffer = BufferForCommand(*context, target, false);
        if (buffer == nullptr)
            return;
        if (offset < 0 || size < 0 || offset + size > buffer->size) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        SetBufferSubData(*context, *buffer, offset, size, data);
    });
}

extern "C" void APIENTRY glGetBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, void *data)
{
    GuardAllocations([&] {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return;
        BufferObject *buffer = BufferForCommand(*context, target, false);
        if (buffer == nullptr)
            return;
        if (offset < 0 || size < 0 || offset + size > buffer->size) {
            RecordError(*context, GL_INVALID_VALUE);
            return;
        }
        if (data != nullptr && size > 0)
            std::memcpy(data, ReadableData(*buffer) + offset, static_cast<size_t>(size));
    });
}

extern "C" void *APIENTRY glMapBuffer(GLenum target, GLenum access)
{
    return GuardAllocations<void *>(nullptr, [&]() -> void * {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return nullptr;
        if (access != GL_READ_ONLY && access != GL_WRITE_ONLY && access != GL_READ_WRITE) {
            RecordError(*context, GL_INVALID_ENUM);
            return nullptr;
        }
        BufferObject *buffer = BufferForCommand(*context, target, false);
        if (buffer == nullptr || buffer->size == 0)
            return nullptr;
        return MapBuffer(*context, *buffer, access);
    });
}

// ARB_map_buffer_range's access bits.
constexpr GLbitfield MAP_BITS = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT
                                | GL_MAP_FLUSH_EXPLICIT_BIT | GL_MAP_UNSYNCHRONIZED_BIT;
constexpr GLbitfield MAP_WRITE_ONLY_BITS = GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT | GL_MAP_UNSYNCHRONIZED_BIT;

// ARB_map_buffer_range: a range of the buffer, for titles streaming vertices into one buffer a batch at a time
// (geometry/buffers.h, MapBufferRange). The errors are GL 3.0's.
extern "C" void *APIENTRY glMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access)
{
    return GuardAllocations<void *>(nullptr, [&]() -> void * {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return nullptr;
        if ((access & ~MAP_BITS) != 0 || offset < 0 || length <= 0) {
            RecordError(*context, GL_INVALID_VALUE);
            return nullptr;
        }
        bool reads = (access & GL_MAP_READ_BIT) != 0;
        bool writes = (access & GL_MAP_WRITE_BIT) != 0;
        if ((!reads && !writes) || (reads && (access & MAP_WRITE_ONLY_BITS) != 0) || ((access & GL_MAP_FLUSH_EXPLICIT_BIT) != 0 && !writes)) {
            RecordError(*context, GL_INVALID_OPERATION);
            return nullptr;
        }
        BufferObject *buffer = BufferForCommand(*context, target, false);
        if (buffer == nullptr)
            return nullptr;
        if (offset + length > buffer->size) {
            RecordError(*context, GL_INVALID_VALUE);
            return nullptr;
        }
        return MapBufferRange(*context, *buffer, offset, access);
    });
}

// Writes to a mapped range go straight to the memory the GPU reads (or reach it at glUnmapBuffer through the cached
// copy), so there is nothing to flush; the arguments are checked.
extern "C" void APIENTRY glFlushMappedBufferRange(GLenum target, GLintptr offset, GLsizeiptr length)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    BufferObject *buffer = BufferForCommand(*context, target, true);
    if (buffer == nullptr)
        return;
    if (!buffer->mapped) {
        RecordError(*context, GL_INVALID_OPERATION);
        return;
    }
    if (offset < 0 || length < 0 || offset + length > buffer->size)
        RecordError(*context, GL_INVALID_VALUE);
}

extern "C" GLboolean APIENTRY glUnmapBuffer(GLenum target)
{
    return GuardAllocations<GLboolean>(GL_FALSE, [&]() -> GLboolean {
        Context *context = ContextForCommand();
        if (context == nullptr)
            return GL_FALSE;
        BufferObject *buffer = BufferForCommand(*context, target, true);
        if (buffer == nullptr)
            return GL_FALSE;
        if (!buffer->mapped) {
            RecordError(*context, GL_INVALID_OPERATION);
            return GL_FALSE;
        }
        UnmapBuffer(*context, *buffer);
        return GL_TRUE;
    });
}

extern "C" void APIENTRY glGetBufferParameteriv(GLenum target, GLenum name, GLint *value)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    BufferObject *buffer = BufferForCommand(*context, target, true);
    if (buffer == nullptr)
        return;
    switch (name) {
    case GL_BUFFER_SIZE:
        *value = static_cast<GLint>(buffer->size);
        break;
    case GL_BUFFER_USAGE:
        *value = static_cast<GLint>(buffer->usage);
        break;
    case GL_BUFFER_ACCESS:
        *value = static_cast<GLint>(buffer->access);
        break;
    case GL_BUFFER_MAPPED:
        *value = buffer->mapped ? GL_TRUE : GL_FALSE;
        break;
    default:
        RecordError(*context, GL_INVALID_ENUM);
        break;
    }
}

extern "C" void APIENTRY glGetBufferPointerv(GLenum target, GLenum name, void **value)
{
    Context *context = ContextForCommand();
    if (context == nullptr)
        return;
    if (name != GL_BUFFER_MAP_POINTER) {
        RecordError(*context, GL_INVALID_ENUM);
        return;
    }
    BufferObject *buffer = BufferForCommand(*context, target, true);
    if (buffer != nullptr)
        *value = buffer->mapped ? buffer->mapPointer : nullptr;
}

// --- ARB_vertex_buffer_object's names

extern "C" void APIENTRY glGenBuffersARB(GLsizei count, GLuint *names)
{
    glGenBuffers(count, names);
}

extern "C" void APIENTRY glDeleteBuffersARB(GLsizei count, const GLuint *names)
{
    glDeleteBuffers(count, names);
}

extern "C" void APIENTRY glBindBufferARB(GLenum target, GLuint name)
{
    glBindBuffer(target, name);
}

extern "C" GLboolean APIENTRY glIsBufferARB(GLuint name)
{
    return glIsBuffer(name);
}

extern "C" void APIENTRY glBufferDataARB(GLenum target, GLsizeiptrARB size, const void *data, GLenum usage)
{
    glBufferData(target, size, data, usage);
}

extern "C" void APIENTRY glBufferSubDataARB(GLenum target, GLintptrARB offset, GLsizeiptrARB size, const void *data)
{
    glBufferSubData(target, offset, size, data);
}

extern "C" void APIENTRY glGetBufferSubDataARB(GLenum target, GLintptrARB offset, GLsizeiptrARB size, void *data)
{
    glGetBufferSubData(target, offset, size, data);
}

extern "C" void *APIENTRY glMapBufferARB(GLenum target, GLenum access)
{
    return glMapBuffer(target, access);
}

extern "C" GLboolean APIENTRY glUnmapBufferARB(GLenum target)
{
    return glUnmapBuffer(target);
}

extern "C" void APIENTRY glGetBufferParameterivARB(GLenum target, GLenum name, GLint *value)
{
    glGetBufferParameteriv(target, name, value);
}

extern "C" void APIENTRY glGetBufferPointervARB(GLenum target, GLenum name, void **value)
{
    glGetBufferPointerv(target, name, value);
}

}  // namespace xodk::graphics::gl
