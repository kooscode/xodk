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

// The spares a buffer keeps: enough for a buffer respecified each frame while the GPU is up to two frames behind.
constexpr size_t MAXIMUM_SPARES = 3;

// Frees the buffer's spares once the GPU is done with them.
void FreeSpares(Context &context, BufferObject &buffer)
{
    for (BufferObject::Spare &spare : buffer.spares)
        FreeAfterUse(context, spare.use, spare.memory);
    buffer.spares.clear();
}

// Other GPU memory for the buffer (its size unchanged: renamed): a spare the GPU is done with, else new memory; the
// memory left goes to the spares while the GPU may still read it. With sizeChanged the spares no longer fit and are
// freed, and so is the old memory. False when there is no memory.
bool RenewMemory(Context &context, BufferObject &buffer, bool sizeChanged)
{
    if (sizeChanged)
        FreeSpares(context, buffer);
    uint8_t *memory = nullptr;
    for (size_t index = 0; index < buffer.spares.size() && memory == nullptr; index++) {
        if (!IsInUse(context, buffer.spares[index].use)) {
            memory = buffer.spares[index].memory;
            buffer.spares.erase(buffer.spares.begin() + static_cast<ptrdiff_t>(index));
        }
    }
    if (memory == nullptr && buffer.size > 0) {
        memory = static_cast<uint8_t *>(gpu::AllocateMemory(static_cast<size_t>(buffer.size), BUFFER_ALIGNMENT));
        if (memory == nullptr)
            return false;
    }
    if (!sizeChanged && buffer.memory != nullptr && buffer.spares.size() < MAXIMUM_SPARES)
        buffer.spares.push_back(BufferObject::Spare{buffer.memory, buffer.use});
    else
        FreeAfterUse(context, buffer.use, buffer.memory);
    buffer.use = GpuUse{};
    buffer.memory = memory;
    return true;
}

// Writes the cached copy over the GPU memory (new memory when the GPU may still read the old).
void UploadCopy(Context &context, BufferObject &buffer)
{
    if (IsInUse(context, buffer.use) && !RenewMemory(context, buffer, false))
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
    bool sizeChanged = buffer.size != size || buffer.memory == nullptr;
    bool reuse = !sizeChanged && !IsInUse(context, buffer.use);
    buffer.size = size;
    if (!reuse && !RenewMemory(context, buffer, sizeChanged)) {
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
        buffer.mappedThroughCopy = false;
        return buffer.mapPointer;
    }
    static_cast<void>(ReadableData(buffer));
    buffer.mapPointer = buffer.copy.data();
    buffer.mappedThroughCopy = true;
    return buffer.mapPointer;
}

void *MapBufferRange(Context &context, BufferObject &buffer, GLintptr offset, GLbitfield access)
{
    buffer.mapped = true;
    buffer.access = (access & GL_MAP_READ_BIT) == 0 ? GL_WRITE_ONLY : (access & GL_MAP_WRITE_BIT) == 0 ? GL_READ_ONLY : GL_READ_WRITE;
    buffer.indexRange.known = false;
    bool writeOnly = buffer.access == GL_WRITE_ONLY;
    if ((access & GL_MAP_INVALIDATE_BUFFER_BIT) != 0 && writeOnly && IsInUse(context, buffer.use) && RenewMemory(context, buffer, false)) {
        // Renamed: the new memory is not read by any queued draw.
    } else if (writeOnly && !buffer.hasCopy && (access & GL_MAP_UNSYNCHRONIZED_BIT) == 0) {
        WaitUntilUnused(context, buffer.use);
    }
    if (writeOnly && !buffer.hasCopy) {
        buffer.mapPointer = buffer.memory + offset;
        buffer.mappedThroughCopy = false;
        return buffer.mapPointer;
    }
    static_cast<void>(ReadableData(buffer));
    buffer.mapPointer = buffer.copy.data() + offset;
    buffer.mappedThroughCopy = true;
    return buffer.mapPointer;
}

void UnmapBuffer(Context &context, BufferObject &buffer)
{
    if (buffer.mappedThroughCopy && buffer.access != GL_READ_ONLY)
        UploadCopy(context, buffer);
    buffer.mapped = false;
    buffer.mapPointer = nullptr;
    buffer.mappedThroughCopy = false;
}

void FreeBuffer(Context &context, BufferObject &buffer)
{
    FreeSpares(context, buffer);
    FreeAfterUse(context, buffer.use, buffer.memory);
    buffer.memory = nullptr;
    buffer.copy.clear();
    buffer.size = 0;
}

}  // namespace xodk::graphics::gl
