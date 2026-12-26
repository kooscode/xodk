// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Buffer objects (GL 1.5 §2.9, ARB_vertex_buffer_object): their data in GPU
// memory (write-combined, which the GPU reads vertices from), and a copy in cached memory for what the CPU reads (index
// data, which the NV2A takes inline in the push buffer; formats the NV2A has no vertex format for; mapping for reading).
//
// Memory the GPU may still read is never written over: glBufferData takes new memory and frees the old once the GPU is
// done with it; glBufferSubData and glMapBuffer wait for the GPU (or, with the cached copy, take new memory too).

#pragma once

#include "engines/opengl/state/state.h"

namespace xodk::graphics::gl {

// The lowest and highest of the indices a draw found in a buffer (glDrawElements without a range scans them), kept
// for the next draw of the same indices until the buffer's data changes.
struct IndexRangeCache {
    bool known = false;
    uintptr_t offset = 0;
    uint32_t count = 0;
    GLenum type = 0;
    uint32_t lowest = 0;
    uint32_t highest = 0;
};

struct BufferObject {
    GLuint name = 0;
    GLsizeiptr size = 0;
    GLenum usage = GL_STATIC_DRAW;
    // What the GPU reads (null while the size is 0).
    uint8_t *memory = nullptr;
    // The copy the CPU reads, kept once a buffer serves indices, is read or mapped for reading, or holds vertex data
    // that is converted.
    std::vector<uint8_t> copy;
    bool hasCopy = false;
    bool mapped = false;
    GLenum access = GL_READ_WRITE;
    void *mapPointer = nullptr;
    // The mapping is of the cached copy (written to GPU memory at glUnmapBuffer), not of the GPU memory itself.
    bool mappedThroughCopy = false;
    GpuUse use;
    IndexRangeCache indexRange;
    // Earlier memory of this size the buffer was renamed away from while the GPU still read it (glBufferData, or a map
    // that invalidates the buffer): taken again once the GPU is done with it, so a buffer respecified every frame
    // allocates nothing after its first few frames.
    struct Spare {
        uint8_t *memory;
        GpuUse use;
    };
    std::vector<Spare> spares;
};

// The buffer a name is bound to, or null for 0 or a name that has no buffer.
[[nodiscard]] BufferObject *FindBuffer(Context &context, GLuint name);

// The buffer bound to target (GL_ARRAY_BUFFER, GL_ELEMENT_ARRAY_BUFFER), or null.
[[nodiscard]] BufferObject *BoundBuffer(Context &context, GLenum target);

// glBufferData: size bytes of data (null: undefined contents); false (GL_OUT_OF_MEMORY recorded) when there is no memory.
[[nodiscard]] bool SetBufferData(Context &context, BufferObject &buffer, GLsizeiptr size, const void *data, GLenum usage);

// glBufferSubData: size bytes at offset (inside the buffer).
void SetBufferSubData(Context &context, BufferObject &buffer, GLintptr offset, GLsizeiptr size, const void *data);

// glMapBufferRange (ARB_map_buffer_range): the buffer from offset (the range checked by the caller) with access's bits. Written-only maps of a buffer
// without a cached copy point straight into GPU memory: GL_MAP_INVALIDATE_BUFFER_BIT renames the buffer to memory the
// GPU is not reading, GL_MAP_UNSYNCHRONIZED_BIT does not wait for the GPU (the title writes only what no queued draw
// reads), and otherwise the map waits until the GPU is done with the buffer. Other maps go through the cached copy.
[[nodiscard]] void *MapBufferRange(Context &context, BufferObject &buffer, GLintptr offset, GLbitfield access);

// The buffer's data as the CPU reads it (the cached copy, made on first use).
[[nodiscard]] const uint8_t *ReadableData(BufferObject &buffer);

// glMapBuffer and glUnmapBuffer.
[[nodiscard]] void *MapBuffer(Context &context, BufferObject &buffer, GLenum access);
void UnmapBuffer(Context &context, BufferObject &buffer);

// Frees a buffer's memory once the GPU is done with it.
void FreeBuffer(Context &context, BufferObject &buffer);

}  // namespace xodk::graphics::gl
