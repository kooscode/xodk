// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Immediate mode: the vertices of a glBegin/glEnd pair gather in the context's
// batch with every attribute's current value, and are drawn as one NV097_INLINE_ARRAY in one push buffer block at glEnd,
// carrying the position and the attributes the pair set; the others go once, as current values. A batch that fills up
// is drawn first and the primitive goes on in the next one: lists keep their incomplete last primitive, strips their
// last two vertices (an even count drawn, so the winding stays), fans and polygons their first and last vertex, line
// strips their last; a split line loop is drawn as strips and closed at glEnd. While a display list is compiled,
// the vertices go into it (state/display_lists.h) and are drawn only in GL_COMPILE_AND_EXECUTE.

#include "engines/opengl/geometry/geometry.h"
#include "engines/opengl/statistics/automatic_pass.h"

#include "engines/opengl/emit/emit_vertex_program.h"
#include "engines/opengl/emit/emitter.h"
#include "engines/opengl/emit/fixed_function.h"
#include "engines/opengl/framebuffer/framebuffers.h"
#include "engines/opengl/state/display_lists.h"
#include "engines/opengl/statistics/draw_measure.h"
#include "engines/opengl/texture/textures.h"
#include <algorithm>
#include <cstring>
#include <iterator>

namespace xodk::graphics::gl {

namespace {

// Bytes from one vertex to the next in the batch.
constexpr uint32_t BATCH_VERTEX_BYTES = IMMEDIATE_VERTEX_FLOATS * sizeof(float);
// Inline array words under one method header: at most 128, so the FIFO is not held up.
constexpr uint32_t WORDS_PER_HEADER = 128;

// The floats a vertex carrying the attributes in carried has.
uint32_t CarriedFloats(AttributeMask carried)
{
    uint32_t floats = 0;
    for (uint32_t index = 0; index < ATTRIBUTES; index++) {
        if ((carried & MaskOf(static_cast<Attribute>(index))) != 0)
            floats += FloatsOf(static_cast<Attribute>(index));
    }
    return floats;
}

// The most words a draw of count vertices writes besides the state.
size_t DrawWords(uint32_t count, uint32_t floats)
{
    uint32_t verticesPerHeader = std::max(WORDS_PER_HEADER / floats, 1u);
    uint32_t headers = (count + verticesPerHeader - 1) / verticesPerHeader;
    return VERTEX_FORMAT_WORDS + CURRENT_VALUE_WORDS + VERTEX_CACHE_WORDS + 2 + headers + count * floats + 2;
}

// The inline array of count vertices, each the attributes in carried (floats of them).
void WriteInlineArray(gpu::PushBuffer &push, const float (*vertices)[IMMEDIATE_VERTEX_FLOATS], uint32_t count, AttributeMask carried, uint32_t floats)
{
    uint32_t verticesPerHeader = std::max(WORDS_PER_HEADER / floats, 1u);
    for (uint32_t first = 0; first < count; first += verticesPerHeader) {
        uint32_t vertexCount = std::min(verticesPerHeader, count - first);
        push.Header(gpu::SameMethod(NV097_INLINE_ARRAY), vertexCount * floats);
        for (uint32_t vertex = first; vertex < first + vertexCount; vertex++) {
            for (uint32_t index = 0; index < ATTRIBUTES; index++) {
                auto attribute = static_cast<Attribute>(index);
                if ((carried & MaskOf(attribute)) == 0)
                    continue;
                const float *values = vertices[vertex] + OffsetOf(attribute);
                for (uint32_t component = 0; component < FloatsOf(attribute); component++)
                    push.Float(values[component]);
            }
        }
    }
}

// Draws count vertices of the batch as a primitive of mode in one block, in the passes the fixed-function state needs
// (or keeps them in the list being compiled).
void DrawUnmeasured(Context &context, GLenum mode, const float (*vertices)[IMMEDIATE_VERTEX_FLOATS], uint32_t count)
{
    std::optional<gpu::Primitive> primitive = ToPrimitive(mode);
    if (!primitive || count < MinimumVertices(mode))
        return;
    AttributeMask carried = context.immediate.changed | MaskOf(Attribute::POSITION);
    if (IsRecording(context)) {
        StoreGeometry(context, mode, vertices, count, carried);
        if (!ExecutesCommands(context))
            return;
    }
    if (!SurfaceAcceptsDraws(context))
        return;
    // The passes the fixed-function state needs (emit/fixed_function.h): none when culling removes every face.
    DrawPlan plan = PlanDraw(context, mode);
    if (plan.count == 0)
        return;
    uint32_t floats = CarriedFloats(carried);
    if (context.drawMeasure.on) {
        context.drawMeasure.primitiveKind = PrimitiveKindOf(*primitive);
        context.drawMeasure.indexed = 0;
        context.drawMeasure.vertexSource = 2;
        context.drawMeasure.vertexBytes = floats * sizeof(float);
    }
    ClaimGpu(context);
    gpu::PushBuffer push = gpu::Reserve(DirtyStateWords(context) + DrawPlanWords(plan, DrawWords(count, floats)));
    if (context.drawMeasure.on)
        context.drawMeasure.pushBufferOffset = gpu::GetPushBufferBlockOffset();
    context.drawCount++;
    if (!context.drawMeasure.on) [[likely]] {
        WriteDirtyState(context, push);
    } else {
        uint64_t stateStart = __builtin_ia32_rdtsc();
        WriteDirtyState(context, push);
        context.drawMeasure.state += __builtin_ia32_rdtsc() - stateStart;
    }
    MarkTexturesUsed(context);
    MarkAttachmentsUsed(context);
    NoteStencilWrites(context);
    uint32_t formats[VERTEX_ATTRIBUTES];
    std::fill(std::begin(formats), std::end(formats), VertexFormatWord(gpu::VertexFormat::FLOAT, 0, 0));
    for (uint32_t index = 0; index < ATTRIBUTES; index++) {
        auto attribute = static_cast<Attribute>(index);
        if ((carried & MaskOf(attribute)) != 0)
            formats[static_cast<uint32_t>(SlotOf(attribute))] = VertexFormatWord(gpu::VertexFormat::FLOAT, FloatsOf(attribute), floats * sizeof(float));
    }
    const uint32_t noOffsets[VERTEX_ATTRIBUTES] = {};
    WriteVertexSetup(context, push, formats, noOffsets, 0, VertexValues(context), carried, UnusedAttributes(context));
    WriteVertexCacheBreak(push);
    for (uint32_t pass = 0; pass < plan.count; pass++) {
        WriteDrawPass(context, plan, pass, push);
        push.Begin(*primitive);
        WriteInlineArray(push, vertices, count, carried, floats);
        push.End();
    }
    EndDrawPlan(context, plan);
    gpu::EndPushBatched(push);
}

// Draw, measured for the profiler while it records draws (statistics/draw_measure.h): a batch is a draw, with its
// vertices inline in the push buffer (no arrays copied).
void Draw(Context &context, GLenum mode, const float (*vertices)[IMMEDIATE_VERTEX_FLOATS], uint32_t count)
{
    if (WhatIfSkipsDraw(context))
        return;
    AutomaticPass(context);
    if (!profile::RecordsDraws()) [[likely]] {
        DrawUnmeasured(context, mode, vertices, count);
        return;
    }
    DrawMeasureScope measured(context, count);
    DrawUnmeasured(context, mode, vertices, count);
}

// Moves the batch's vertices from first on to its front.
void KeepFrom(ImmediateBatch &batch, uint32_t first)
{
    uint32_t kept = batch.count - first;
    std::memmove(batch.vertices[0], batch.vertices[first], kept * BATCH_VERTEX_BYTES);
    batch.count = kept;
}

// Draws a full batch and keeps what the primitive goes on from.
void DrawFullBatch(Context &context)
{
    ImmediateBatch &batch = context.immediate;
    switch (batch.mode) {
    case GL_POINTS:
    case GL_LINES:
    case GL_TRIANGLES:
    case GL_QUADS: {
        // A point, line, triangle or quad takes as many vertices as the least the mode draws.
        uint32_t complete = batch.count - batch.count % MinimumVertices(batch.mode);
        Draw(context, batch.mode, batch.vertices, complete);
        KeepFrom(batch, complete);
        break;
    }
    case GL_LINE_LOOP:
    case GL_LINE_STRIP:
        if (batch.mode == GL_LINE_LOOP && !batch.split)
            std::memcpy(batch.firstVertex, batch.vertices[0], BATCH_VERTEX_BYTES);
        batch.split = true;
        Draw(context, GL_LINE_STRIP, batch.vertices, batch.count);
        KeepFrom(batch, batch.count - 1);
        break;
    case GL_TRIANGLE_STRIP:
    case GL_QUAD_STRIP: {
        uint32_t even = batch.count - batch.count % 2;
        Draw(context, batch.mode, batch.vertices, even);
        KeepFrom(batch, even - 2);
        break;
    }
    default:
        // GL_TRIANGLE_FAN, GL_POLYGON: the next part fans out from the first vertex again.
        Draw(context, batch.mode, batch.vertices, batch.count);
        std::memcpy(batch.vertices[1], batch.vertices[batch.count - 1], BATCH_VERTEX_BYTES);
        batch.count = 2;
        break;
    }
}

}  // namespace

void BeginPrimitive(Context &context, GLenum mode)
{
    ImmediateBatch &batch = context.immediate;
    batch.inside = true;
    batch.mode = mode;
    batch.count = 0;
    batch.changed = 0;
    batch.split = false;
}

void AddVertex(Context &context, float x, float y, float z, float w)
{
    ImmediateBatch &batch = context.immediate;
    if (batch.count == IMMEDIATE_BATCH_VERTICES)
        DrawFullBatch(context);
    float *vertex = batch.vertices[batch.count];
    vertex[0] = x;
    vertex[1] = y;
    vertex[2] = z;
    vertex[3] = w;
    const CurrentValues &current = VertexValues(context);
    // The generic attributes of vertex programs only once the pair sets them (the earlier vertices get their values
    // then: api/vertex_program_attributes.cpp).
    AttributeMask copied = ~PROGRAM_ONLY_ATTRIBUTES | batch.changed;
    for (uint32_t index = 1; index < ATTRIBUTES; index++) {
        auto attribute = static_cast<Attribute>(index);
        if ((MaskOf(attribute) & copied) == 0)
            continue;
        float value[4];
        CurrentValueOf(current, attribute, value);
        std::memcpy(vertex + OffsetOf(attribute), value, FloatsOf(attribute) * sizeof(float));
    }
    batch.count++;
}

void EndPrimitive(Context &context)
{
    ImmediateBatch &batch = context.immediate;
    batch.inside = false;
    if (batch.mode == GL_LINE_LOOP && batch.split) {
        // The closing vertex needs a place in the batch.
        if (batch.count == IMMEDIATE_BATCH_VERTICES)
            DrawFullBatch(context);
        std::memcpy(batch.vertices[batch.count], batch.firstVertex, BATCH_VERTEX_BYTES);
        Draw(context, GL_LINE_STRIP, batch.vertices, batch.count + 1);
    } else {
        Draw(context, batch.mode, batch.vertices, batch.count);
    }
    batch.count = 0;
    if (IsRecording(context))
        RecordCurrentValues(context, batch.changed);
}

void ArrayElement(Context &context, GLint index)
{
    CurrentValues &current = VertexValues(context);
    for (uint32_t attributeIndex = 1; attributeIndex < ATTRIBUTES; attributeIndex++) {
        auto attribute = static_cast<Attribute>(attributeIndex);
        const ClientArray &array = ArrayOf(context.state.arrays, attribute);
        float value[4];
        if (!array.enabled || !ReadArrayElement(context, attribute, index, value))
            continue;
        switch (attribute) {
        case Attribute::NORMAL:
            std::copy(value, value + 3, current.normal);
            break;
        case Attribute::COLOR:
            std::copy(value, value + 4, current.color);
            break;
        case Attribute::SECONDARY_COLOR:
            std::copy(value, value + 3, current.secondaryColor);
            break;
        case Attribute::FOG_COORDINATE:
            current.fogCoordinate = value[0];
            break;
        case Attribute::GENERIC1:
        case Attribute::GENERIC6:
        case Attribute::GENERIC7:
        case Attribute::GENERIC12:
        case Attribute::GENERIC13:
        case Attribute::GENERIC14:
        case Attribute::GENERIC15:
            std::copy(value, value + 4, current.genericAttributes[GenericNumberOf(attribute)]);
            break;
        default:
            std::copy(value, value + 4, current.textureCoordinates[attributeIndex - static_cast<uint32_t>(Attribute::TEXTURE0)]);
            break;
        }
        context.immediate.changed |= MaskOf(attribute);
    }
    float position[4];
    if (context.state.arrays.vertex.enabled && ReadArrayElement(context, Attribute::POSITION, index, position))
        AddVertex(context, position[0], position[1], position[2], position[3]);
}

}  // namespace xodk::graphics::gl
