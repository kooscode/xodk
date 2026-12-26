// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the vertex paths share: GL's primitive modes as the NV2A's (it has every one, quads and polygons included),
// the vertex attributes' slots and layouts, the vertex array format words, the
// current values of attributes a draw does not carry, and the vertex cache break.

#include "engines/opengl/geometry/geometry.h"
#include "engines/opengl/state/same_words.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace xodk::graphics::gl {

namespace {

// The method that drops the vertex file (the transformed vertices), next to NV097_BREAK_VERTEX_BUFFER_CACHE (not in
// nv2a_methods.h; SDL's renderer sends both).
constexpr uint32_t INVALIDATE_VERTEX_FILE = 0x00001714;

struct AttributeLayout {
    gpu::VertexAttribute slot;
    uint32_t floats;
    uint32_t offset;
};

// By Attribute: the immediate-mode vertex is position (4), normal (3), colour (4), secondary colour (4), fog
// coordinate (1), four texture coordinates (4 each) and the seven generic attributes of their own (4 each, in the NV2A
// slots shader::GENERIC_ATTRIBUTE_REGISTERS gives them).
constexpr AttributeLayout LAYOUTS[ATTRIBUTES] = {
    {gpu::VertexAttribute::POSITION, 4, 0},       {gpu::VertexAttribute::NORMAL, 3, 4},         {gpu::VertexAttribute::DIFFUSE, 4, 7},
    {gpu::VertexAttribute::SPECULAR, 4, 11},      {gpu::VertexAttribute::FOG, 1, 15},           {gpu::VertexAttribute::TEXTURE0, 4, 16},
    {gpu::VertexAttribute::TEXTURE1, 4, 20},      {gpu::VertexAttribute::TEXTURE2, 4, 24},      {gpu::VertexAttribute::TEXTURE3, 4, 28},
    {gpu::VertexAttribute::WEIGHT, 4, 32},        {gpu::VertexAttribute::POINT_SIZE, 4, 36},    {gpu::VertexAttribute::BACK_DIFFUSE, 4, 40},
    {static_cast<gpu::VertexAttribute>(13), 4, 44}, {static_cast<gpu::VertexAttribute>(14), 4, 48}, {static_cast<gpu::VertexAttribute>(15), 4, 52},
    {gpu::VertexAttribute::BACK_SPECULAR, 4, 56},
};

// By Attribute: the generic attribute each one is (vertex.attrib[n]).
constexpr uint8_t GENERIC_NUMBERS[ATTRIBUTES] = {0, 2, 3, 4, 5, 8, 9, 10, 11, 1, 6, 7, 12, 13, 14, 15};

// By generic attribute: the Attribute it is.
constexpr Attribute GENERIC_ATTRIBUTES_BY_NUMBER[GENERIC_ATTRIBUTES] = {
    Attribute::POSITION,  Attribute::GENERIC1,  Attribute::NORMAL,    Attribute::COLOR,     Attribute::SECONDARY_COLOR, Attribute::FOG_COORDINATE,
    Attribute::GENERIC6,  Attribute::GENERIC7,  Attribute::TEXTURE0,  Attribute::TEXTURE1,  Attribute::TEXTURE2,        Attribute::TEXTURE3,
    Attribute::GENERIC12, Attribute::GENERIC13, Attribute::GENERIC14, Attribute::GENERIC15,
};

static_assert(LAYOUTS[ATTRIBUTES - 1].offset + LAYOUTS[ATTRIBUTES - 1].floats == IMMEDIATE_VERTEX_FLOATS);
static_assert(VERTEX_ATTRIBUTES == VERTEX_SLOTS);

}  // namespace

std::optional<gpu::Primitive> ToPrimitive(GLenum mode)
{
    switch (mode) {
    case GL_POINTS:
        return gpu::Primitive::POINTS;
    case GL_LINES:
        return gpu::Primitive::LINES;
    case GL_LINE_LOOP:
        return gpu::Primitive::LINE_LOOP;
    case GL_LINE_STRIP:
        return gpu::Primitive::LINE_STRIP;
    case GL_TRIANGLES:
        return gpu::Primitive::TRIANGLES;
    case GL_TRIANGLE_STRIP:
        return gpu::Primitive::TRIANGLE_STRIP;
    case GL_TRIANGLE_FAN:
        return gpu::Primitive::TRIANGLE_FAN;
    case GL_QUADS:
        return gpu::Primitive::QUADS;
    case GL_QUAD_STRIP:
        return gpu::Primitive::QUAD_STRIP;
    case GL_POLYGON:
        return gpu::Primitive::POLYGON;
    default:
        return std::nullopt;
    }
}

uint8_t PrimitiveKindOf(gpu::Primitive primitive)
{
    switch (primitive) {
    case gpu::Primitive::POINTS:
        return 0;
    case gpu::Primitive::LINES:
        return 1;
    case gpu::Primitive::LINE_LOOP:
        return 2;
    case gpu::Primitive::LINE_STRIP:
        return 3;
    case gpu::Primitive::TRIANGLES:
        return 4;
    case gpu::Primitive::TRIANGLE_STRIP:
        return 5;
    case gpu::Primitive::TRIANGLE_FAN:
        return 6;
    case gpu::Primitive::QUADS:
        return 7;
    case gpu::Primitive::QUAD_STRIP:
        return 8;
    case gpu::Primitive::POLYGON:
        return 9;
    }
    return 0;
}

uint32_t MinimumVertices(GLenum mode)
{
    switch (mode) {
    case GL_POINTS:
        return 1;
    case GL_LINES:
    case GL_LINE_LOOP:
    case GL_LINE_STRIP:
        return 2;
    case GL_QUADS:
    case GL_QUAD_STRIP:
        return 4;
    default:
        return 3;
    }
}

uint32_t VertexFormatWord(gpu::VertexFormat format, uint32_t size, uint32_t stride)
{
    return gpu::Field(NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE, static_cast<uint32_t>(format)) | gpu::Field(NV097_SET_VERTEX_DATA_ARRAY_FORMAT_SIZE, size)
           | gpu::Field(NV097_SET_VERTEX_DATA_ARRAY_FORMAT_STRIDE, stride);
}

// --- Attributes

gpu::VertexAttribute SlotOf(Attribute attribute)
{
    return LAYOUTS[static_cast<uint32_t>(attribute)].slot;
}

uint32_t FloatsOf(Attribute attribute)
{
    return LAYOUTS[static_cast<uint32_t>(attribute)].floats;
}

uint32_t OffsetOf(Attribute attribute)
{
    return LAYOUTS[static_cast<uint32_t>(attribute)].offset;
}

Attribute GenericAttribute(uint32_t number)
{
    return GENERIC_ATTRIBUTES_BY_NUMBER[number];
}

uint32_t GenericNumberOf(Attribute attribute)
{
    return GENERIC_NUMBERS[static_cast<uint32_t>(attribute)];
}

ClientArray &ArrayOf(VertexArrayState &arrays, Attribute attribute)
{
    // With vertex programs on, an enabled generic array replaces the conventional one; the generic attributes of their own
    // have only theirs.
    ClientArray &generic = arrays.generic[GENERIC_NUMBERS[static_cast<uint32_t>(attribute)]];
    if ((arrays.genericArraysInUse && generic.enabled) || (MaskOf(attribute) & PROGRAM_ONLY_ATTRIBUTES) != 0)
        return generic;
    switch (attribute) {
    case Attribute::POSITION:
        return arrays.vertex;
    case Attribute::NORMAL:
        return arrays.normal;
    case Attribute::COLOR:
        return arrays.color;
    case Attribute::SECONDARY_COLOR:
        return arrays.secondaryColor;
    case Attribute::FOG_COORDINATE:
        return arrays.fogCoordinate;
    default:
        return arrays.textureCoordinates[static_cast<uint32_t>(attribute) - static_cast<uint32_t>(Attribute::TEXTURE0)];
    }
}

void UnbindArrayBuffer(VertexArrayState &arrays, GLuint name)
{
    for (ClientArray *array : {&arrays.vertex, &arrays.color, &arrays.normal, &arrays.secondaryColor, &arrays.fogCoordinate, &arrays.edgeFlag}) {
        if (array->buffer == name)
            array->buffer = 0;
    }
    for (ClientArray &array : arrays.textureCoordinates) {
        if (array.buffer == name)
            array.buffer = 0;
    }
    for (ClientArray &array : arrays.generic) {
        if (array.buffer == name)
            array.buffer = 0;
    }
}

void CurrentValueOf(const CurrentValues &current, Attribute attribute, float (&value)[4])
{
    switch (attribute) {
    case Attribute::POSITION:
        value[0] = value[1] = value[2] = 0.0f;
        value[3] = 1.0f;
        return;
    case Attribute::NORMAL:
        value[0] = current.normal[0];
        value[1] = current.normal[1];
        value[2] = current.normal[2];
        value[3] = 0.0f;
        return;
    case Attribute::COLOR:
        std::copy(std::begin(current.color), std::end(current.color), value);
        return;
    case Attribute::SECONDARY_COLOR:
        std::copy(std::begin(current.secondaryColor), std::end(current.secondaryColor), value);
        return;
    case Attribute::FOG_COORDINATE:
        value[0] = current.fogCoordinate;
        value[1] = value[2] = 0.0f;
        value[3] = 1.0f;
        return;
    case Attribute::GENERIC1:
    case Attribute::GENERIC6:
    case Attribute::GENERIC7:
    case Attribute::GENERIC12:
    case Attribute::GENERIC13:
    case Attribute::GENERIC14:
    case Attribute::GENERIC15: {
        const GLfloat *generic = current.genericAttributes[GENERIC_NUMBERS[static_cast<uint32_t>(attribute)]];
        std::copy(generic, generic + 4, value);
        return;
    }
    default: {
        const GLfloat *coordinates = current.textureCoordinates[static_cast<uint32_t>(attribute) - static_cast<uint32_t>(Attribute::TEXTURE0)];
        std::copy(coordinates, coordinates + 4, value);
        return;
    }
    }
}

void WriteVertexSetup(Context &context, gpu::PushBuffer &push, const uint32_t (&formats)[VERTEX_ATTRIBUTES], const uint32_t (&offsets)[VERTEX_ATTRIBUTES],
                      uint32_t offsetSlots, const CurrentValues &current, AttributeMask carried, AttributeMask unused)
{
    VertexSetupCache &cache = context.vertexSetup;
    if (!cache.formatsKnown || !SameWords(cache.formats, formats)) {
        push.Header(NV097_SET_VERTEX_DATA_ARRAY_FORMAT, VERTEX_ATTRIBUTES).Words(formats, VERTEX_ATTRIBUTES);
        std::memcpy(cache.formats, formats, sizeof(formats));
        cache.formatsKnown = true;
    }
    for (uint32_t slot = 0; slot < VERTEX_ATTRIBUTES; slot++) {
        uint32_t bit = 1u << slot;
        if ((offsetSlots & bit) == 0 || ((cache.knownOffsets & bit) != 0 && cache.offsets[slot] == offsets[slot]))
            continue;
        push.SetVertexArrayOffset(static_cast<gpu::VertexAttribute>(slot), offsets[slot]);
        cache.offsets[slot] = offsets[slot];
        cache.knownOffsets |= bit;
    }
    if (cache.lastKnown && cache.lastCarried == carried && cache.lastUnused == unused && SameWords(cache.last, current))
        return;
    cache.lastKnown = true;
    cache.lastCarried = carried;
    cache.lastUnused = unused;
    std::memcpy(&cache.last, &current, sizeof(current));
    for (uint32_t index = 1; index < ATTRIBUTES; index++) {
        auto attribute = static_cast<Attribute>(index);
        auto slot = static_cast<uint32_t>(SlotOf(attribute));
        uint32_t bit = 1u << slot;
        if ((carried & MaskOf(attribute)) != 0) {
            // The GPU may keep the last vertex's value of an attribute the vertices carry.
            cache.knownCurrentValues &= ~bit;
            continue;
        }
        if ((unused & MaskOf(attribute)) != 0)
            continue;
        float value[4];
        CurrentValueOf(current, attribute, value);
        if ((cache.knownCurrentValues & bit) != 0 && SameWords(cache.currentValues[slot], value))
            continue;
        push.SetVertexData(SlotOf(attribute), value[0], value[1], value[2], value[3]);
        std::memcpy(cache.currentValues[slot], value, sizeof(value));
        cache.knownCurrentValues |= bit;
    }
}

void WriteVertexCacheBreak(gpu::PushBuffer &push)
{
    push.Method(NV097_BREAK_VERTEX_BUFFER_CACHE, 0).Method(INVALIDATE_VERTEX_FILE, 0);
}

}  // namespace xodk::graphics::gl
