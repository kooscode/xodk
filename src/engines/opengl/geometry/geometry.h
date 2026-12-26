// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The vertex paths: immediate mode batched into inline arrays, vertex arrays
// from buffer objects (read by the GPU where they are) or client memory (copied into the staging ring, converted where
// the NV2A has no format for them), indices sent inline, and the vertices display lists keep.

#pragma once

#include "engines/opengl/state/state.h"
#include <optional>

namespace xodk::graphics::gl {

struct StoredGeometry;

// --- Primitives, attributes and vertex formats (primitives.cpp)

// The NV2A primitive of a GL primitive mode (every GL 1.5 mode has one); empty for a value that is not a mode.
[[nodiscard]] std::optional<gpu::Primitive> ToPrimitive(GLenum mode);

// The primitive kind number the profiler's DRAW_PIPELINE record uses: its @Primitive declaration order, points 0 to
// polygon 9.
[[nodiscard]] uint8_t PrimitiveKindOf(gpu::Primitive primitive);

// The fewest vertices a primitive of mode draws anything with.
[[nodiscard]] uint32_t MinimumVertices(GLenum mode);

// NV097_SET_VERTEX_DATA_ARRAY_FORMAT's value for an attribute of size components of format, stride bytes apart (size
// 0: the attribute is not in the vertices and keeps its current value).
[[nodiscard]] uint32_t VertexFormatWord(gpu::VertexFormat format, uint32_t size, uint32_t stride);

// The NV097_SET_VERTEX_DATA_ARRAY_FORMAT methods of all 16 attributes.
inline constexpr uint32_t VERTEX_ATTRIBUTES = 16;
inline constexpr size_t VERTEX_FORMAT_WORDS = 1 + VERTEX_ATTRIBUTES;

[[nodiscard]] constexpr AttributeMask MaskOf(Attribute attribute)
{
    return AttributeMask{1} << static_cast<uint32_t>(attribute);
}

// An attribute's NV2A slot, its floats in an immediate-mode vertex and where they start in it.
[[nodiscard]] gpu::VertexAttribute SlotOf(Attribute attribute);
[[nodiscard]] uint32_t FloatsOf(Attribute attribute);
[[nodiscard]] uint32_t OffsetOf(Attribute attribute);

// The attribute generic vertex attribute number is (vertex.attrib[number], glVertexAttribPointerARB's index), and the
// generic attribute number an attribute is.
[[nodiscard]] Attribute GenericAttribute(uint32_t number);
[[nodiscard]] uint32_t GenericNumberOf(Attribute attribute);

// An attribute's client array: while vertex programs are on (VertexArrayState::genericArraysInUse) the generic array of
// its number when that is enabled.
[[nodiscard]] ClientArray &ArrayOf(VertexArrayState &arrays, Attribute attribute);

// Unbinds the buffer name from every array that reads it (conventional, generic and edge flag arrays).
void UnbindArrayBuffer(VertexArrayState &arrays, GLuint name);

// An attribute's current value as four floats.
void CurrentValueOf(const CurrentValues &current, Attribute attribute, float (&value)[4]);

// The most words the current values of the attributes a draw's vertices do not carry take.
inline constexpr size_t CURRENT_VALUE_WORDS = 5 * (ATTRIBUTES - 1);

// What a draw sends before its vertices: each slot's format word (formats), the array offsets of the slots in
// offsetSlots (a bit per slot), and the current values of the attributes neither carried nor unused. Only what differs
// from what the GPU holds (context.vertexSetup) is sent; at most VERTEX_FORMAT_WORDS + 2 * VERTEX_ATTRIBUTES +
// CURRENT_VALUE_WORDS words.
void WriteVertexSetup(Context &context, gpu::PushBuffer &push, const uint32_t (&formats)[VERTEX_ATTRIBUTES], const uint32_t (&offsets)[VERTEX_ATTRIBUTES],
                      uint32_t offsetSlots, const CurrentValues &current, AttributeMask carried, AttributeMask unused);

// The two methods that drop the vertex cache and the vertex file (the transformed vertices), which the NV2A keeps from one
// draw to the next by index; every draw sends them before it starts.
inline constexpr size_t VERTEX_CACHE_WORDS = 4;
void WriteVertexCacheBreak(gpu::PushBuffer &push);

// --- Immediate mode (immediate.cpp)

// glBegin with a valid mode, outside a pair: starts a batch.
void BeginPrimitive(Context &context, GLenum mode);

// A vertex with the current values (VertexValues), between glBegin and glEnd; a full batch is drawn first.
void AddVertex(Context &context, float x, float y, float z, float w);

// glEnd: draws what the batch holds (or keeps it in the list being compiled).
void EndPrimitive(Context &context);

// glArrayElement: a vertex from the enabled arrays at index (inside a pair; its attributes become the current values,
// as GL 1.5 §2.8 says).
void ArrayElement(Context &context, GLint index);

// --- Vertex arrays (arrays.cpp)

// glDrawArrays with a valid mode and a count of at least 0, outside a pair.
void DrawArrays(Context &context, GLenum mode, GLint first, GLsizei count);

// glDrawElements and glDrawRangeElements with a valid mode and type: count indices at indices (client memory, or an
// offset into the element array buffer). start and end bound the indices when known (end < start: they are scanned).
void DrawElements(Context &context, GLenum mode, GLsizei count, GLenum type, const void *indices, GLuint start, GLuint end);

// A display list's stored vertices, with the current values for the attributes they do not carry.
void DrawStoredGeometry(Context &context, StoredGeometry &geometry);

// Element index of an attribute's enabled array as four floats (missing components 0, w 1; colours and normals
// normalised as GL 1.5 table 2.9 says); false when the array has no data (a buffer offset without a buffer).
[[nodiscard]] bool ReadArrayElement(Context &context, Attribute attribute, GLint index, float (&value)[4]);

// --- The staging ring (staging.cpp)

// bytes of staging memory (16-byte aligned) for a draw about to be emitted; null when they do not fit at all.
[[nodiscard]] uint8_t *AllocateStaging(Context &context, size_t bytes);

}  // namespace xodk::graphics::gl
