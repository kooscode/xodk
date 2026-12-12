// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Buffer objects' memory (geometry/buffers.h).

#include "engines/opengl/geometry/buffers.h"

#include "engines/opengl/state/resources.h"
#include <cstring>

namespace xodk::graphics::gl {

namespace {

// Buffers start on the GPU heap's 128-byte boundaries (index and vertex data need no more).
constexpr size_t BUFFER_ALIGNMENT = 128;

// New GPU memory for the buffer's size, the old freed once the GPU is done with it; false when there is none.
bool RenewMemory(Context &context, BufferObject &buffer)
{
    uint8_t *memory = nullptr;
    if (buffer.size > 0) {
        memory = static_cast<uint8_t *>(gpu::AllocateMemory(static_cast<size_t>(buffer.size), BUFFER_ALIGNMENT));
        if (memory == nullptr)
            return false;
    }
    FreeAfterUse(context, buffer.use, buffer.memory);
    buffer.use = GpuUse{};
    buffer.memory = memory;
    return true;
}

// Writes the cached copy over the GPU memory (new memory when the GPU may still read the old).
void UploadCopy(Context &context, BufferObject &buffer)
{
    if (IsInUse(context, buffer.use) && !RenewMemory(context, buffer))
        WaitUntilUnused(context, buffer.use);
    if (buffer.memory != nullptr)
        std::memcpy(buffer.memory, buffer.copy.data(), static_cast<size_t>(buffer.size));
}

}  // namespace

BufferObject *FindBuffer(Context &context, GLuint name)
{
    if (name == 0)
        return nullptr;
    ObjectTables &objects = context.objects;
    if (name == objects.foundBufferName)
        return objects.foundBuffer;
    auto found = objects.buffers.find(name);
    if (found == objects.buffers.end() || !found->second)
        return nullptr;
    objects.foundBufferName = name;
    objects.foundBuffer = found->second.get();
    return objects.foundBuffer;
}

BufferObject *BoundBuffer(Context &context, GLenum target)
{
    const BufferBindings &bindings = context.state.buffers;
    if (target == GL_ARRAY_BUFFER)
        return FindBuffer(context, bindings.array);
    if (target == GL_ELEMENT_ARRAY_BUFFER)
        return FindBuffer(context, bindings.elementArray);
    return nullptr;
}

bool SetBufferData(Context &context, BufferObject &buffer, GLsizeiptr size, const void *data, GLenum usage)
{
    // The cached copy's memory comes first: when there is none (std::bad_alloc) the buffer is as it was.
    std::vector<uint8_t> copy;
    if (buffer.hasCopy)
        copy.assign(static_cast<size_t>(size), 0);
    buffer.usage = usage;
    buffer.indexRange.known = false;
    bool reuse = buffer.size == size && buffer.memory != nullptr && !IsInUse(context, buffer.use);
    buffer.size = size;
    if (!reuse && !RenewMemory(context, buffer)) {
        buffer.size = 0;
        buffer.copy.clear();
        RecordError(context, GL_OUT_OF_MEMORY);
        return false;
    }
    if (buffer.hasCopy)
        buffer.copy = std::move(copy);
    if (data == nullptr || size == 0)
        return true;
    std::memcpy(buffer.memory, data, static_cast<size_t>(size));
    if (buffer.hasCopy)
        std::memcpy(buffer.copy.data(), data, static_cast<size_t>(size));
    return true;
}

void SetBufferSubData(Context &context, BufferObject &buffer, GLintptr offset, GLsizeiptr size, const void *data)
{
    if (size == 0 || data == nullptr)
        return;
    buffer.indexRange.known = false;
    auto start = static_cast<size_t>(offset);
    auto bytes = static_cast<size_t>(size);
    if (buffer.hasCopy) {
        std::memcpy(buffer.copy.data() + start, data, bytes);
        if (IsInUse(context, buffer.use)) {
            UploadCopy(context, buffer);
            return;
        }
    } else {
        WaitUntilUnused(context, buffer.use);
    }
    std::memcpy(buffer.memory + start, data, bytes);
}

const uint8_t *ReadableData(BufferObject &buffer)
{
    if (!buffer.hasCopy) {
        // A read of write-combined memory, once; the copy is kept from here on.
        buffer.copy.resize(static_cast<size_t>(buffer.size));
        if (buffer.memory != nullptr)
            std::memcpy(buffer.copy.data(), buffer.memory, static_cast<size_t>(buffer.size));
        buffer.hasCopy = true;
    }
    return buffer.copy.data();
}

void *MapBuffer(Context &context, BufferObject &buffer, GLenum access)
{
    buffer.mapped = true;
    buffer.access = access;
    buffer.indexRange.known = false;
    // Written only: straight into GPU memory once the GPU is done with it.
    if (access == GL_WRITE_ONLY && !buffer.hasCopy) {
        WaitUntilUnused(context, buffer.use);
        buffer.mapPointer = buffer.memory;
        return buffer.mapPointer;
    }
    static_cast<void>(ReadableData(buffer));
    buffer.mapPointer = buffer.copy.data();
    return buffer.mapPointer;
}

void UnmapBuffer(Context &context, BufferObject &buffer)
{
    bool throughCopy = buffer.mapPointer == buffer.copy.data() && buffer.hasCopy;
    if (throughCopy && buffer.access != GL_READ_ONLY)
        UploadCopy(context, buffer);
    buffer.mapped = false;
    buffer.mapPointer = nullptr;
}

void FreeBuffer(Context &context, BufferObject &buffer)
{
    FreeAfterUse(context, buffer.use, buffer.memory);
    buffer.memory = nullptr;
    buffer.copy.clear();
    buffer.size = 0;
}

}  // namespace xodk::graphics::gl
