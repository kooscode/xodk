// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Vertex array draws: glDrawArrays, glDrawElements and glDrawRangeElements, and
// the vertices display lists keep. Each enabled array is read by the GPU where it is when it is in a buffer object in a
// format the NV2A has (floats; shorts that are not normalised; four bytes of colour); otherwise the elements drawn are
// copied into the staging ring, packed, converted to floats where the NV2A has no format for them (GL_BYTE, GL_INT,
// GL_DOUBLE, GL_FIXED, normalised shorts, ...). With staged arrays the draw's elements start at the lowest index
// (glDrawRangeElements' start, or the lowest index found), buffer arrays are offset to match and the indices lowered.
// Disabled arrays take the current values. Indices go inline (two 16-bit ones a word); a long draw goes on over several
// push buffer blocks between its begin and end. No index a draw sends reaches 0x10000 (the NV2A rejects a start index above 0xFFFF): a draw further
// on moves its arrays' offsets so that it starts at index 0, a longer one goes in parts, and indices that span more are
// drawn in parts, each from its own lowest index, or gathered (every array staged in the indices' order).

#include "engines/opengl/geometry/geometry.h"
#include "engines/opengl/statistics/automatic_pass.h"

#include "engines/opengl/emit/emit_vertex_program.h"
#include "engines/opengl/emit/emitter.h"
#include "engines/opengl/emit/emitter.h"
#include "engines/opengl/emit/fixed_function.h"
#include "engines/opengl/framebuffer/framebuffers.h"
#include "engines/opengl/geometry/buffers.h"
#include "engines/opengl/state/display_lists.h"
#include "engines/opengl/state/resources.h"
#include "engines/opengl/statistics/draw_measure.h"
#include "engines/opengl/texture/textures.h"
#include "runtime/kernel/kernel.h"
#include <algorithm>
#include <bit>
#include <cstring>
#include <xodk/debug/output.hpp>
#include <utility>
#include <vector>
#include <xmmintrin.h>
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

// Staged arrays start on 16-byte boundaries.
constexpr size_t STAGING_ALIGNMENT = 16;
// The vertices one NV097_DRAW_ARRAYS word draws at most, and the words under one method header.
constexpr uint32_t VERTICES_PER_DRAW_WORD = 256;
constexpr uint32_t WORDS_PER_HEADER = 256;
// The words of one push buffer block of a long draw's vertices or indices.
constexpr size_t CHUNK_WORDS = 8192;
// The words a draw writes besides its state and its passes: formats, offsets, current values and the vertex cache break.
constexpr size_t DRAW_SETUP_WORDS = VERTEX_FORMAT_WORDS + 2 * ATTRIBUTES + CURRENT_VALUE_WORDS + VERTEX_CACHE_WORDS;

// Where an attribute's vertices are for a draw.
struct ArraySource {
    gpu::VertexFormat format;
    uint32_t size;
    uint32_t stride;
    uint32_t address;
};

struct VertexSetup {
    ArraySource sources[ATTRIBUTES];
    AttributeMask carried = 0;
};

// The elements a draw sets its arrays up for: count elements from first on, or, when indices is not null, the elements
// its count indices of type name, in their order (a gathered draw: every array is staged, the vertices drawn in order).
struct Elements {
    GLint first = 0;
    uint32_t count = 0;
    const uint8_t *indices = nullptr;
    GLenum type = GL_UNSIGNED_INT;
};

// --- Reading components

GLsizei ComponentBytes(GLenum type)
{
    switch (type) {
    case GL_BYTE:
    case GL_UNSIGNED_BYTE:
        return 1;
    case GL_SHORT:
    case GL_UNSIGNED_SHORT:
        return 2;
    case GL_DOUBLE:
        return 8;
    default:
        return 4;
    }
}

// Colours and normals are normalised (GL 1.5 table 2.9), positions, texture and fog coordinates not; a generic
// attribute's array as it was set up (ClientArray::normalized).
bool IsNormalized(Context &context, Attribute attribute)
{
    return ArrayOf(context.state.arrays, attribute).normalized;
}

// A component of type at source as a float; normalized maps integers onto 0 to 1 (unsigned) or -1 to 1 (signed).
float ReadComponent(GLenum type, const uint8_t *source, bool normalized)
{
    switch (type) {
    case GL_BYTE: {
        auto value = static_cast<float>(*reinterpret_cast<const int8_t *>(source));
        return normalized ? (2.0f * value + 1.0f) / 255.0f : value;
    }
    case GL_UNSIGNED_BYTE: {
        auto value = static_cast<float>(*source);
        return normalized ? value / 255.0f : value;
    }
    case GL_SHORT: {
        int16_t value;
        std::memcpy(&value, source, sizeof(value));
        return normalized ? (2.0f * value + 1.0f) / 65535.0f : static_cast<float>(value);
    }
    case GL_UNSIGNED_SHORT: {
        uint16_t value;
        std::memcpy(&value, source, sizeof(value));
        return normalized ? value / 65535.0f : static_cast<float>(value);
    }
    case GL_INT: {
        int32_t value;
        std::memcpy(&value, source, sizeof(value));
        return normalized ? static_cast<float>((2.0 * value + 1.0) / 4294967295.0) : static_cast<float>(value);
    }
    case GL_UNSIGNED_INT: {
        uint32_t value;
        std::memcpy(&value, source, sizeof(value));
        return normalized ? static_cast<float>(value / 4294967295.0) : static_cast<float>(value);
    }
    case GL_FIXED: {
        int32_t value;
        std::memcpy(&value, source, sizeof(value));
        return static_cast<float>(value) / 65536.0f;
    }
    case GL_DOUBLE: {
        double value;
        std::memcpy(&value, source, sizeof(value));
        return static_cast<float>(value);
    }
    default: {
        float value;
        std::memcpy(&value, source, sizeof(value));
        return value;
    }
    }
}

// The NV2A format an array's data has as it is: floats, shorts that are not normalised, four bytes of colour.
std::optional<gpu::VertexFormat> NativeFormat(const ClientArray &array, bool normalized)
{
    if (array.type == GL_FLOAT)
        return gpu::VertexFormat::FLOAT;
    if (array.type == GL_SHORT && !normalized)
        return gpu::VertexFormat::SHORT;
    if (array.type == GL_UNSIGNED_BYTE && normalized && array.size == 4)
        return gpu::VertexFormat::UNSIGNED_BYTE_OGL;
    return std::nullopt;
}

GLsizei SourceStride(const ClientArray &array)
{
    return array.stride != 0 ? array.stride : array.size * ComponentBytes(array.type);
}

// The bytes from one staged element to the next: whole words.
uint32_t StagedStride(const ClientArray &array, bool normalized)
{
    auto size = static_cast<uint32_t>(array.size);
    uint32_t elementBytes = NativeFormat(array, normalized) ? size * static_cast<uint32_t>(ComponentBytes(array.type)) : size * sizeof(float);
    return (elementBytes + 3) & ~3u;
}

size_t StagedBytes(const ClientArray &array, bool normalized, uint32_t count)
{
    size_t bytes = size_t{StagedStride(array, normalized)} * count;
    return (bytes + STAGING_ALIGNMENT - 1) & ~(STAGING_ALIGNMENT - 1);
}

// Where an array's data starts for the CPU: the buffer's copy plus the offset, or the client pointer; null for an
// offset without a buffer.
const uint8_t *ArrayData(Context &context, const ClientArray &array)
{
    if (array.buffer == 0)
        return static_cast<const uint8_t *>(array.pointer);
    BufferObject *buffer = FindBuffer(context, array.buffer);
    if (buffer == nullptr || buffer->size == 0)
        return nullptr;
    return ReadableData(*buffer) + reinterpret_cast<uintptr_t>(array.pointer);
}

// Index number index of the indices of type at indices.
uint32_t IndexAt(const uint8_t *indices, GLenum type, uint32_t index)
{
    switch (type) {
    case GL_UNSIGNED_BYTE:
        return indices[index];
    case GL_UNSIGNED_SHORT: {
        uint16_t value;
        std::memcpy(&value, indices + size_t{index} * 2, sizeof(value));
        return value;
    }
    default: {
        uint32_t value;
        std::memcpy(&value, indices + size_t{index} * 4, sizeof(value));
        return value;
    }
    }
}

// The bytes an index of type takes.
uint32_t IndexBytes(GLenum type)
{
    switch (type) {
    case GL_UNSIGNED_BYTE:
        return 1;
    case GL_UNSIGNED_SHORT:
        return 2;
    default:
        return 4;
    }
}

// The lowest and the highest of count indices of one type (Index: uint8_t, uint16_t or uint32_t).
template <typename Index>
std::pair<uint32_t, uint32_t> TypedIndexRange(const uint8_t *indices, uint32_t count)
{
    uint32_t lowest = 0xFFFFFFFFu;
    uint32_t highest = 0;
    for (uint32_t index = 0; index < count; index++) {
        Index value;
        std::memcpy(&value, indices + size_t{index} * sizeof(Index), sizeof(value));
        lowest = std::min<uint32_t>(lowest, value);
        highest = std::max<uint32_t>(highest, value);
    }
    return {lowest, highest};
}

// The lowest and the highest of count indices of type.
std::pair<uint32_t, uint32_t> IndexRange(const uint8_t *indices, GLenum type, uint32_t count)
{
    switch (type) {
    case GL_UNSIGNED_BYTE:
        return TypedIndexRange<uint8_t>(indices, count);
    case GL_UNSIGNED_SHORT:
        return TypedIndexRange<uint16_t>(indices, count);
    default:
        return TypedIndexRange<uint32_t>(indices, count);
    }
}

// The lowest and the highest of count indices of type at offset in an element array buffer, scanned once until the
// buffer's data changes.
std::pair<uint32_t, uint32_t> BufferIndexRange(BufferObject &buffer, uintptr_t offset, GLenum type, uint32_t count)
{
    IndexRangeCache &cache = buffer.indexRange;
    if (!cache.known || cache.offset != offset || cache.type != type || cache.count != count) {
        auto [lowest, highest] = IndexRange(ReadableData(buffer) + offset, type, count);
        cache = IndexRangeCache{true, offset, count, type, lowest, highest};
    }
    return {cache.lowest, cache.highest};
}

// count elements of BYTES bytes each, sourceStride apart from source, to destination stride apart.
template <uint32_t BYTES>
void CopyElements(uint8_t *destination, uint32_t stride, const uint8_t *source, uint32_t sourceStride, uint32_t count)
{
    for (uint32_t element = 0; element < count; element++)
        std::memcpy(destination + size_t{element} * stride, source + size_t{element} * sourceStride, BYTES);
}

// Copies the elements of array to destination (staging memory, at the physical address given).
ArraySource StageArray(const ClientArray &array, const uint8_t *data, bool normalized, const Elements &elements, uint8_t *destination, uint32_t address)
{
    auto size = static_cast<uint32_t>(array.size);
    GLsizei componentBytes = ComponentBytes(array.type);
    GLsizei sourceStride = SourceStride(array);
    std::optional<gpu::VertexFormat> native = NativeFormat(array, normalized);
    uint32_t stride = StagedStride(array, normalized);
    uint32_t nativeBytes = size * static_cast<uint32_t>(componentBytes);
    if (native && elements.indices == nullptr) {
        // A run of elements in their own format: each copied as a whole, the common sizes as fixed-size copies.
        const uint8_t *from = data + static_cast<ptrdiff_t>(elements.first) * sourceStride;
        switch (nativeBytes) {
        case 8:
            CopyElements<8>(destination, stride, from, static_cast<uint32_t>(sourceStride), elements.count);
            break;
        case 12:
            CopyElements<12>(destination, stride, from, static_cast<uint32_t>(sourceStride), elements.count);
            break;
        case 16:
            CopyElements<16>(destination, stride, from, static_cast<uint32_t>(sourceStride), elements.count);
            break;
        default:
            for (uint32_t element = 0; element < elements.count; element++)
                std::memcpy(destination + size_t{element} * stride, from + size_t{element} * static_cast<uint32_t>(sourceStride), nativeBytes);
            break;
        }
        return ArraySource{*native, size, stride, address};
    }
    for (uint32_t element = 0; element < elements.count; element++) {
        uint8_t *target = destination + size_t{element} * stride;
        uint32_t index = elements.indices != nullptr ? IndexAt(elements.indices, elements.type, element) : static_cast<uint32_t>(elements.first) + element;
        const uint8_t *from = data + static_cast<ptrdiff_t>(index) * sourceStride;
        if (native) {
            std::memcpy(target, from, nativeBytes);
            continue;
        }
        for (uint32_t component = 0; component < size; component++) {
            float value = ReadComponent(array.type, from + component * static_cast<uint32_t>(componentBytes), normalized);
            std::memcpy(target + component * sizeof(float), &value, sizeof(value));
        }
    }
    return ArraySource{native.value_or(gpu::VertexFormat::FLOAT), size, stride, address};
}

// --- Setting up the arrays

// The arrays a draw reads, found once for the draw: the enabled ones with data (the generic attributes of their own
// only for a vertex program), and the buffers of those read where they are (in a buffer, in a format the NV2A has).
struct ArraySet {
    AttributeMask enabled = 0;
    AttributeMask direct = 0;
    // The attributes no vertex program reads (UnusedAttributes).
    AttributeMask unused = 0;
    const ClientArray *arrays[ATTRIBUTES] = {};
    BufferObject *buffers[ATTRIBUTES] = {};
};

ArraySet FindArrays(Context &context)
{
    ArraySet set;
    set.unused = UnusedAttributes(context);
    for (uint32_t index = 0; index < ATTRIBUTES; index++) {
        auto attribute = static_cast<Attribute>(index);
        if ((MaskOf(attribute) & set.unused) != 0)
            continue;
        const ClientArray &array = ArrayOf(context.state.arrays, attribute);
        if (!array.enabled || (array.buffer == 0 && array.pointer == nullptr))
            continue;
        set.enabled |= MaskOf(attribute);
        set.arrays[index] = &array;
        BufferObject *buffer = FindBuffer(context, array.buffer);
        if (buffer == nullptr || buffer->memory == nullptr || !NativeFormat(array, array.normalized))
            continue;
        set.direct |= MaskOf(attribute);
        set.buffers[index] = buffer;
    }
    return set;
}

// The profiler's DRAW_PIPELINE source facts for an array draw: the largest enabled array's stride (the bytes from one
// vertex to the next in an interleaved layout), and buffer or client arrays.
uint32_t ArrayVertexBytes(const ArraySet &set)
{
    uint32_t largest = 0;
    for (uint32_t index = 0; index < ATTRIBUTES; index++) {
        if ((set.enabled & MaskOf(static_cast<Attribute>(index))) == 0 || set.arrays[index] == nullptr)
            continue;
        const ClientArray &array = *set.arrays[index];
        uint32_t stride = array.stride > 0 ? static_cast<uint32_t>(array.stride)
                                           : static_cast<uint32_t>(array.size) * static_cast<uint32_t>(ComponentBytes(array.type));
        largest = std::max(largest, stride);
    }
    return largest;
}

void NoteDrawSource(Context &context, gpu::Primitive primitive, bool indexed, const ArraySet &set)
{
    if (!context.drawMeasure.on)
        return;
    context.drawMeasure.primitiveKind = PrimitiveKindOf(primitive);
    context.drawMeasure.indexed = indexed ? 1 : 0;
    context.drawMeasure.vertexSource = (set.enabled & ~set.direct) != 0 ? 1 : 0;
    context.drawMeasure.vertexBytes = ArrayVertexBytes(set);
}

// Whether a draw of the arrays stages any.
bool StagesAny(const ArraySet &set)
{
    return (set.enabled & ~set.direct) != 0;
}

// The buffer an array of a draw is read from where it is, or null when it is staged (always, for a gathered draw).
BufferObject *DirectBuffer(const ArraySet &set, uint32_t index, bool gathered)
{
    return gathered ? nullptr : set.buffers[index];
}

// --- Staging in blocks

// The most bytes from one element to the next a staged block keeps (the NV2A's vertex stride field has 8 bits).
constexpr uint32_t BLOCK_STRIDE_LIMIT = 252;

// A run of client memory that one or more staged arrays read (an interleaved layout, or one array with a padded stride),
// copied as it is in one piece: a single long copy into write-combined memory instead of one small copy an element,
// the GPU reading each array at its offset in the copy with the source's stride. Taken when the arrays use at least
// half of each element's bytes.
struct StagedBlock {
    const uint8_t *low = nullptr;
    const uint8_t *high = nullptr;
    uint32_t stride = 0;
    uint32_t usedBytes = 0;
};

// Which staged arrays of a draw go in blocks, and where each staged array's data is: found once, for the draw's size,
// its stack check and its copies. Only the entries of the draw's enabled arrays are set (block[index]: the block's
// number, or -1 for an array staged on its own, packed and converted; data[index]: null for an array read where it is
// in its buffer, or without data).
struct StagingPlan {
    StagedBlock blocks[ATTRIBUTES];
    // The arrays that stay in each block (none: the block is not staged).
    uint8_t blockArrays[ATTRIBUTES];
    int blockCount = 0;
    int8_t block[ATTRIBUTES];
    const uint8_t *data[ATTRIBUTES];
};

// The lowest attribute of mask (which is not empty).
uint32_t FirstAttribute(AttributeMask mask)
{
    return static_cast<uint32_t>(std::countr_zero(mask));
}

// The plan for the staged arrays of set (none in blocks for a gathered draw, whose elements go in the indices' order).
void PlanStaging(Context &context, const ArraySet &set, bool gathered, StagingPlan &plan)
{
    plan.blockCount = 0;
    for (AttributeMask left = set.enabled; left != 0; left &= left - 1) {
        uint32_t index = FirstAttribute(left);
        plan.block[index] = -1;
        plan.data[index] = nullptr;
        if (DirectBuffer(set, index, gathered) != nullptr)
            continue;
        const ClientArray &array = *set.arrays[index];
        const uint8_t *data = ArrayData(context, array);
        plan.data[index] = data;
        if (gathered || data == nullptr || !NativeFormat(array, array.normalized))
            continue;
        auto stride = static_cast<uint32_t>(SourceStride(array));
        uint32_t elementBytes = static_cast<uint32_t>(array.size * ComponentBytes(array.type));
        if (stride % 4 != 0 || stride > BLOCK_STRIDE_LIMIT || reinterpret_cast<uintptr_t>(data) % 4 != 0)
            continue;
        // Joins a block of the same stride whose elements it shares.
        int joined = -1;
        for (int number = 0; number < plan.blockCount && joined < 0; number++) {
            StagedBlock &block = plan.blocks[number];
            const uint8_t *low = std::min(block.low, data);
            const uint8_t *high = std::max(block.high, data + elementBytes);
            if (block.stride == stride && static_cast<uint32_t>(high - low) <= stride) {
                block.low = low;
                block.high = high;
                block.usedBytes += elementBytes;
                plan.blockArrays[number]++;
                joined = number;
            }
        }
        if (joined < 0) {
            joined = plan.blockCount++;
            plan.blocks[joined] = StagedBlock{data, data + elementBytes, stride, elementBytes};
            plan.blockArrays[joined] = 1;
        }
        plan.block[index] = static_cast<int8_t>(joined);
    }
    if (plan.blockCount == 0)
        return;
    // A block of mostly unread bytes is staged array by array instead.
    for (AttributeMask left = set.enabled; left != 0; left &= left - 1) {
        uint32_t index = FirstAttribute(left);
        int number = plan.block[index];
        if (number >= 0 && plan.blocks[number].usedBytes * 2 < plan.blocks[number].stride) {
            plan.block[index] = -1;
            plan.blockArrays[number]--;
        }
    }
}

// Copies bytes from source to destination (16-byte aligned, in write-combined GPU memory) with SSE's non-temporal
// stores, 64 bytes a step: they go to memory in whole lines without reading it or filling the caches, which a
// byte-wise copy into write-combined memory does not manage as well (sdk/PERFORMANCE.md). The push buffer's kick fences
// them (gpu::EndPush).
void StreamCopy(uint8_t *destination, const uint8_t *source, size_t bytes)
{
    size_t steps = bytes / 64;
    for (size_t step = 0; step < steps; step++) {
        const auto *from = reinterpret_cast<const float *>(source + step * 64);
        auto *to = reinterpret_cast<float *>(destination + step * 64);
        __m128 first = _mm_loadu_ps(from);
        __m128 second = _mm_loadu_ps(from + 4);
        __m128 third = _mm_loadu_ps(from + 8);
        __m128 fourth = _mm_loadu_ps(from + 12);
        _mm_stream_ps(to, first);
        _mm_stream_ps(to + 4, second);
        _mm_stream_ps(to + 8, third);
        _mm_stream_ps(to + 12, fourth);
    }
    std::memcpy(destination + steps * 64, source + steps * 64, bytes - steps * 64);
}

// The calling thread's stack, from its limit up to its base.
struct StackBounds {
    uintptr_t limit;
    uintptr_t base;
};

StackBounds CurrentStack()
{
    auto *thread = KeGetCurrentThread();
    return StackBounds{reinterpret_cast<uintptr_t>(thread->StackLimit), reinterpret_cast<uintptr_t>(thread->StackBase)};
}

// Whether bytes from source, in an array on the calling thread's stack, run past the stack's top: a draw's range larger than a
// stack array, or an array pointer left on a frame that has returned. Reading on would stop the console with a bug check
// (0x1E) inside the copy, far from the call that caused it.
bool RunsOffStack(const StackBounds &stack, const uint8_t *array, const uint8_t *source, size_t bytes)
{
    auto pointer = reinterpret_cast<uintptr_t>(array);
    // The array is on the stack; the part of the draw read now (a split draw's later parts start further on) ends past
    // the stack's top.
    return pointer >= stack.limit && pointer < stack.base && reinterpret_cast<uintptr_t>(source) + bytes > stack.base;
}

// The bytes block number of plan takes in staging memory for count elements.
size_t BlockBytes(const StagingPlan &plan, int number, uint32_t count)
{
    const StagedBlock &block = plan.blocks[number];
    size_t bytes = size_t{block.stride} * (count - 1) + static_cast<size_t>(block.high - block.low);
    return (bytes + STAGING_ALIGNMENT - 1) & ~(STAGING_ALIGNMENT - 1);
}

// Whether a staged array of the draw reads a stack array past the stack's top (RunsOffStack), named on the debug output.
// Checked before staging memory is taken, so that a refused draw leaves nothing behind.
bool ReadsPastStack(const ArraySet &set, const StagingPlan &plan, const Elements &elements, bool gathered)
{
    // Gathered draws read only the elements their indices name.
    if (gathered)
        return false;
    auto report = [&elements](const uint8_t *source, size_t bytes, size_t stride) {
        debug::output::Print("OpenGL: a draw reads %u vertices (%u bytes from %p, stride %u) of a client array on the stack, past the "
                             "stack's top: the draw's range is larger than the array, or the array pointer is on a frame that "
                             "returned; the draw is skipped\n",
                             elements.count, static_cast<unsigned>(bytes), static_cast<const void *>(source), static_cast<unsigned>(stride));
        return true;
    };
    StackBounds stack = CurrentStack();
    for (int number = 0; number < plan.blockCount; number++) {
        if (plan.blockArrays[number] == 0)
            continue;
        const StagedBlock &block = plan.blocks[number];
        size_t bytes = size_t{block.stride} * (elements.count - 1) + static_cast<size_t>(block.high - block.low);
        const uint8_t *source = block.low + static_cast<ptrdiff_t>(elements.first) * block.stride;
        if (RunsOffStack(stack, block.low, source, bytes))
            return report(source, bytes, block.stride);
    }
    for (AttributeMask left = set.enabled; left != 0; left &= left - 1) {
        uint32_t index = FirstAttribute(left);
        const uint8_t *data = plan.data[index];
        if (data == nullptr || plan.block[index] >= 0)
            continue;
        const ClientArray &array = *set.arrays[index];
        auto stride = static_cast<size_t>(SourceStride(array));
        const uint8_t *source = data + static_cast<ptrdiff_t>(elements.first) * static_cast<ptrdiff_t>(stride);
        size_t bytes = stride * (elements.count - 1) + static_cast<size_t>(array.size) * static_cast<size_t>(ComponentBytes(array.type));
        if (RunsOffStack(stack, data, source, bytes))
            return report(source, bytes, stride);
    }
    return false;
}

// Sets up the arrays for elements: buffers in place (offset by elements.first elements when rebase), the others staged
// (all of them for a gathered draw); false (with the error recorded) when the staging ring cannot hold them.
bool SetUpArraysUnmeasured(Context &context, const ArraySet &set, const Elements &elements, bool rebase, VertexSetup &setup)
{
    bool gathered = elements.indices != nullptr;
    StagingPlan plan;
    PlanStaging(context, set, gathered, plan);
    uint32_t blockOffsets[ATTRIBUTES];
    size_t stagedBytes = 0;
    for (int number = 0; number < plan.blockCount; number++) {
        blockOffsets[number] = static_cast<uint32_t>(stagedBytes);
        if (plan.blockArrays[number] != 0)
            stagedBytes += BlockBytes(plan, number, elements.count);
    }
    for (AttributeMask left = set.enabled; left != 0; left &= left - 1) {
        uint32_t index = FirstAttribute(left);
        if (DirectBuffer(set, index, gathered) == nullptr && plan.block[index] < 0)
            stagedBytes += StagedBytes(*set.arrays[index], set.arrays[index]->normalized, elements.count);
    }
    if (ReadsPastStack(set, plan, elements, gathered)) {
        RecordError(context, GL_INVALID_OPERATION);
        return false;
    }
    context.drawMeasure.stagedBytes += static_cast<uint32_t>(stagedBytes);
    // Every staged array in one allocation, so that a wrap of the ring cannot come between them.
    uint8_t *staging = nullptr;
    uint32_t stagingAddress = 0;
    if (stagedBytes > 0) {
        staging = AllocateStaging(context, stagedBytes);
        if (staging == nullptr) {
            debug::output::Print("OpenGL: a draw of %u vertices is more than the staging memory holds\n", elements.count);
            RecordError(context, GL_OUT_OF_MEMORY);
            return false;
        }
        // The ring is one block of contiguous memory: an address in it is the ring's plus the offset.
        stagingAddress = context.staging.physicalAddress + static_cast<uint32_t>(staging - context.staging.memory);
    }
    // The blocks first, each in one copy.
    uint8_t *packed = staging;
    for (int number = 0; number < plan.blockCount; number++) {
        if (plan.blockArrays[number] == 0)
            continue;
        const StagedBlock &block = plan.blocks[number];
        size_t bytes = size_t{block.stride} * (elements.count - 1) + static_cast<size_t>(block.high - block.low);
        StreamCopy(staging + blockOffsets[number], block.low + static_cast<ptrdiff_t>(elements.first) * block.stride, bytes);
        packed = staging + blockOffsets[number] + BlockBytes(plan, number, elements.count);
    }
    setup.carried = 0;
    for (AttributeMask left = set.enabled; left != 0; left &= left - 1) {
        uint32_t index = FirstAttribute(left);
        const ClientArray &array = *set.arrays[index];
        bool normalized = array.normalized;
        if (BufferObject *buffer = DirectBuffer(set, index, gathered)) {
            auto stride = static_cast<uint32_t>(SourceStride(array));
            uint32_t offset = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(array.pointer)) + (rebase ? static_cast<uint32_t>(elements.first) * stride : 0);
            setup.sources[index] = ArraySource{*NativeFormat(array, normalized), static_cast<uint32_t>(array.size), stride,
                                               gpu::PhysicalAddressOf(buffer->memory) + offset};
            MarkUsed(context, buffer->use);
        } else if (int number = plan.block[index]; number >= 0) {
            const StagedBlock &block = plan.blocks[number];
            setup.sources[index] = ArraySource{*NativeFormat(array, normalized), static_cast<uint32_t>(array.size), block.stride,
                                               stagingAddress + blockOffsets[number] + static_cast<uint32_t>(plan.data[index] - block.low)};
        } else {
            const uint8_t *data = plan.data[index];
            if (data == nullptr)
                continue;
            setup.sources[index] = StageArray(array, data, normalized, elements, packed, stagingAddress + static_cast<uint32_t>(packed - staging));
            packed += StagedBytes(array, normalized, elements.count);
        }
        setup.carried |= MaskOf(static_cast<Attribute>(index));
    }
    return (setup.carried & MaskOf(Attribute::POSITION)) != 0;
}

// SetUpArrays, with the profiler's measure of the draw while it records draws: the time the arrays take. Measured
// apart, so that draws run the plain code when nothing records.
bool SetUpArrays(Context &context, const ArraySet &set, const Elements &elements, bool rebase, VertexSetup &setup)
{
    if (!context.drawMeasure.on) [[likely]]
        return SetUpArraysUnmeasured(context, set, elements, rebase, setup);
    uint64_t start = __builtin_ia32_rdtsc();
    bool done = SetUpArraysUnmeasured(context, set, elements, rebase, setup);
    context.drawMeasure.arrays += __builtin_ia32_rdtsc() - start;
    return done;
}

// --- Emitting

// A draw's body over as many push buffer blocks as it needs.
class DrawWriter {
public:
    DrawWriter(gpu::PushBuffer first, size_t words) : push(first), left(words) {}

    // Room for words more words (in this block or a new one).
    gpu::PushBuffer &Room(size_t words)
    {
        if (words > left) {
            gpu::EndPushBatched(push);
            left = std::max(words, CHUNK_WORDS);
            push = gpu::Reserve(left);
        }
        left -= words;
        return push;
    }

    // The GPU starts on draws in batches (gpu::EndPushBatched): the swap, fences and waits start it on the rest.
    void Finish()
    {
        gpu::EndPushBatched(push);
    }

private:
    gpu::PushBuffer push;
    size_t left;
};

// Starts a draw of setup's arrays: the dirty state, the formats and offsets, the current values of what the arrays do
// not carry and the vertex cache break, in a block with room for bodyWords more (up to a chunk).
DrawWriter BeginDraw(Context &context, const VertexSetup &setup, AttributeMask unused, size_t bodyWords)
{
    size_t room = std::min(bodyWords, CHUNK_WORDS);
    uint64_t lap = DrawLapStart(context);
    gpu::PushBuffer push = gpu::Reserve(DirtyStateWords(context) + DRAW_SETUP_WORDS + room);
    if (context.drawMeasure.on)
        context.drawMeasure.pushBufferOffset = gpu::GetPushBufferBlockOffset();
    DrawLapEnd(context, lap, &DrawMeasure::block);
    if (!context.drawMeasure.on) [[likely]] {
        WriteDirtyState(context, push);
    } else {
        uint64_t stateStart = __builtin_ia32_rdtsc();
        WriteDirtyState(context, push);
        context.drawMeasure.state += __builtin_ia32_rdtsc() - stateStart;
    }
    lap = DrawLapStart(context);
    MarkTexturesUsed(context);
    MarkAttachmentsUsed(context);
    NoteStencilWrites(context);
    uint32_t formats[VERTEX_ATTRIBUTES];
    std::fill(std::begin(formats), std::end(formats), VertexFormatWord(gpu::VertexFormat::FLOAT, 0, 0));
    uint32_t offsets[VERTEX_ATTRIBUTES] = {};
    uint32_t offsetSlots = 0;
    for (uint32_t index = 0; index < ATTRIBUTES; index++) {
        if ((setup.carried & MaskOf(static_cast<Attribute>(index))) == 0)
            continue;
        const ArraySource &source = setup.sources[index];
        auto slot = static_cast<uint32_t>(SlotOf(static_cast<Attribute>(index)));
        formats[slot] = VertexFormatWord(source.format, source.size, source.stride);
        offsets[slot] = source.address;
        offsetSlots |= 1u << slot;
    }
    WriteVertexSetup(context, push, formats, offsets, offsetSlots, context.state.current, setup.carried, unused);
    // The vertex cache is keyed by index, and draws start at index 0 again (the NV2A keeps it from one draw to the next).
    WriteVertexCacheBreak(push);
    DrawLapEnd(context, lap, &DrawMeasure::vertexSetup);
    return DrawWriter(push, room);
}

// Draws setup's arrays as primitive in the passes of plan (emit/fixed_function.h), each pass's vertices written by
// body(writer); bodyWords is the most words body writes.
template <typename Body>
void DrawInPasses(Context &context, gpu::Primitive primitive, const VertexSetup &setup, AttributeMask unused, const DrawPlan &plan, size_t bodyWords,
                  Body body)
{
    DrawWriter writer = BeginDraw(context, setup, unused, DrawPlanWords(plan, bodyWords + 4));
    context.drawCount++;
    for (uint32_t pass = 0; pass < plan.count; pass++) {
        gpu::PushBuffer &push = writer.Room(DRAW_PASS_WORDS + 2);
        WriteDrawPass(context, plan, pass, push);
        push.Begin(primitive);
        body(writer);
        writer.Room(2).End();
    }
    EndDrawPlan(context, plan);
    uint64_t lap = DrawLapStart(context);
    writer.Finish();
    DrawLapEnd(context, lap, &DrawMeasure::block);
}

// NV097_DRAW_ARRAYS words for vertices start to start + count, several under each header.
void WriteDrawArrays(DrawWriter &writer, uint32_t start, uint32_t count)
{
    uint32_t words = (count + VERTICES_PER_DRAW_WORD - 1) / VERTICES_PER_DRAW_WORD;
    for (uint32_t word = 0; word < words; word += WORDS_PER_HEADER) {
        uint32_t headerWords = std::min(WORDS_PER_HEADER, words - word);
        gpu::PushBuffer &push = writer.Room(1 + headerWords);
        push.Header(gpu::SameMethod(NV097_DRAW_ARRAYS), headerWords);
        for (uint32_t index = word; index < word + headerWords; index++) {
            uint32_t first = start + index * VERTICES_PER_DRAW_WORD;
            uint32_t vertices = std::min(VERTICES_PER_DRAW_WORD, start + count - first);
            push.Word(gpu::Field(NV097_DRAW_ARRAYS_COUNT, vertices - 1) | gpu::Field(NV097_DRAW_ARRAYS_START_INDEX, first));
        }
    }
}

size_t DrawArraysWords(uint32_t count)
{
    uint32_t words = (count + VERTICES_PER_DRAW_WORD - 1) / VERTICES_PER_DRAW_WORD;
    return words + (words + WORDS_PER_HEADER - 1) / WORDS_PER_HEADER;
}

// The indices, lowered by base (each then below gpu::VERTEX_INDEX_LIMIT), as ARRAY_ELEMENT16 pairs and an ARRAY_ELEMENT32 for an
// odd last one.
// headerWords ARRAY_ELEMENT16 words of the 16-bit indices from pair first on, lowered by base: two indices in memory are
// the word as it goes (low index first), and lowering both halves at once cannot borrow, as neither is below base.
void WriteShortIndexPairs(gpu::PushBuffer &push, const uint8_t *indices, uint32_t first, uint32_t headerWords, uint32_t base)
{
    const uint8_t *pairs = indices + size_t{first} * 4;
    if (base == 0) {
        push.Words(reinterpret_cast<const uint32_t *>(pairs), headerWords);
        return;
    }
    uint32_t lowered = base * 0x10001u;
    for (uint32_t pair = 0; pair < headerWords; pair++) {
        uint32_t word;
        std::memcpy(&word, pairs + size_t{pair} * 4, sizeof(word));
        push.Word(word - lowered);
    }
}

// The same for indices of one other type (Index: uint8_t or uint32_t).
template <typename Index>
void WriteIndexPairs(gpu::PushBuffer &push, const uint8_t *indices, uint32_t first, uint32_t headerWords, uint32_t base)
{
    const auto *typed = reinterpret_cast<const Index *>(indices);
    for (uint32_t pair = first; pair < first + headerWords; pair++) {
        Index low;
        Index high;
        std::memcpy(&low, typed + size_t{pair} * 2, sizeof(low));
        std::memcpy(&high, typed + size_t{pair} * 2 + 1, sizeof(high));
        push.Word(((static_cast<uint32_t>(high) - base) << 16) | (static_cast<uint32_t>(low) - base));
    }
}

void WriteIndices(DrawWriter &writer, const uint8_t *indices, GLenum type, uint32_t count, uint32_t base)
{
    uint32_t pairs = count / 2;
    for (uint32_t first = 0; first < pairs; first += WORDS_PER_HEADER) {
        uint32_t headerWords = std::min(WORDS_PER_HEADER, pairs - first);
        gpu::PushBuffer &push = writer.Room(1 + headerWords);
        push.Header(gpu::SameMethod(NV097_ARRAY_ELEMENT16), headerWords);
        if (type == GL_UNSIGNED_SHORT)
            WriteShortIndexPairs(push, indices, first, headerWords, base);
        else if (type == GL_UNSIGNED_BYTE)
            WriteIndexPairs<uint8_t>(push, indices, first, headerWords, base);
        else
            WriteIndexPairs<uint32_t>(push, indices, first, headerWords, base);
    }
    if (count % 2 != 0)
        writer.Room(2).Method(NV097_ARRAY_ELEMENT32, IndexAt(indices, type, count - 1) - base);
}

size_t IndexWords(uint32_t count)
{
    uint32_t words = count / 2;
    return words + (words + WORDS_PER_HEADER - 1) / WORDS_PER_HEADER + 2;
}

// Whether a draw can reach the framebuffer at all (complete, the scissor is not empty, something is written).
bool CanDraw(Context &context)
{
    return SurfaceAcceptsDraws(context);
}

// The part of a list primitive or strip a split draw can take: whole primitives, an even count for strips.
uint32_t SplitCount(GLenum mode, uint32_t most)
{
    switch (mode) {
    case GL_POINTS:
    case GL_LINE_STRIP:
        return most;
    case GL_LINES:
    case GL_TRIANGLE_STRIP:
    case GL_QUAD_STRIP:
        return most - most % 2;
    case GL_TRIANGLES:
        return most - most % 3;
    case GL_QUADS:
        return most - most % 4;
    default:
        return 0;
    }
}

// How many vertices a split strip or line strip repeats from one part to the next.
uint32_t SplitOverlap(GLenum mode)
{
    switch (mode) {
    case GL_LINE_STRIP:
        return 1;
    case GL_TRIANGLE_STRIP:
    case GL_QUAD_STRIP:
        return 2;
    default:
        return 0;
    }
}

// The bytes a vertex of the enabled arrays takes in staging memory (every array's, for a gathered draw), with room for
// each staged piece's alignment.
size_t StagedVertexBytes(Context &context, const ArraySet &set, bool gathered)
{
    StagingPlan plan;
    PlanStaging(context, set, gathered, plan);
    size_t bytes = 0;
    for (int number = 0; number < plan.blockCount; number++) {
        if (plan.blockArrays[number] != 0)
            bytes += plan.blocks[number].stride + STAGING_ALIGNMENT;
    }
    for (AttributeMask left = set.enabled; left != 0; left &= left - 1) {
        uint32_t index = FirstAttribute(left);
        if (DirectBuffer(set, index, gathered) == nullptr && plan.block[index] < 0)
            bytes += StagedStride(*set.arrays[index], set.arrays[index]->normalized) + STAGING_ALIGNMENT;
    }
    return bytes;
}

// The most vertices one draw (or one part of a split draw) takes: what the indices reach, and half the staging ring when
// arrays are staged.
uint32_t MostVerticesPerDraw(Context &context, const ArraySet &set, bool gathered)
{
    size_t vertexBytes = StagedVertexBytes(context, set, gathered);
    if (vertexBytes == 0)
        return gpu::VERTEX_INDEX_LIMIT;
    return static_cast<uint32_t>(std::min<size_t>(context.staging.bytes / 2 / vertexBytes, gpu::VERTEX_INDEX_LIMIT));
}

// Draws the vertices that count indices of type name, in their order, every array staged; count is at most
// MostVerticesPerDraw(context, enabled, true).
void DrawGathered(Context &context, GLenum mode, const ArraySet &set, const uint8_t *indices, GLenum type, uint32_t count)
{
    std::optional<gpu::Primitive> primitive = ToPrimitive(mode);
    if (!primitive || count < MinimumVertices(mode))
        return;
    if (context.drawMeasure.on)
        context.drawMeasure.vertexSource = 1;
    DrawPlan plan = PlanDraw(context, mode);
    if (plan.count == 0)
        return;
    ClaimGpu(context);
    VertexSetup setup;
    if (!SetUpArrays(context, set, Elements{0, count, indices, type}, false, setup))
        return;
    DrawInPasses(context, *primitive, setup, set.unused, plan, DrawArraysWords(count), [count](DrawWriter &writer) {
        WriteDrawArrays(writer, 0, count);
    });
}

// A fan, polygon or line loop of more vertices than one draw takes (or whose indices span more than they reach), gathered
// in parts: fans and polygons as parts that each start with the first vertex and go on from the previous part's last,
// a line loop as line strips that share their ends and a last line back to the first vertex. vertexIndex(n) is the index
// of the primitive's vertex n.
template <typename VertexIndex>
void DrawFanInParts(Context &context, GLenum mode, const ArraySet &set, uint32_t vertices, VertexIndex vertexIndex)
{
    uint32_t most = MostVerticesPerDraw(context, set, true);
    if (most < 4) {
        debug::output::Print("OpenGL: a draw of %u vertices of this mode is more than the staging memory holds\n", vertices);
        RecordError(context, GL_OUT_OF_MEMORY);
        return;
    }
    std::vector<uint32_t> part(most);
    auto drawPart = [&context, &set, &part](GLenum partMode, uint32_t count) {
        DrawGathered(context, partMode, set, reinterpret_cast<const uint8_t *>(part.data()), GL_UNSIGNED_INT, count);
    };
    if (mode == GL_LINE_LOOP) {
        for (uint32_t start = 0; start + 1 < vertices; start += most - 1) {
            uint32_t count = std::min(most, vertices - start);
            for (uint32_t index = 0; index < count; index++)
                part[index] = vertexIndex(start + index);
            drawPart(GL_LINE_STRIP, count);
        }
        part[0] = vertexIndex(vertices - 1);
        part[1] = vertexIndex(0);
        drawPart(GL_LINES, 2);
        return;
    }
    for (uint32_t next = 1; next + 1 < vertices; next += most - 2) {
        uint32_t count = std::min(most - 1, vertices - next);
        part[0] = vertexIndex(0);
        for (uint32_t index = 0; index < count; index++)
            part[index + 1] = vertexIndex(next + index);
        drawPart(mode, count + 1);
    }
}

void DrawIndexed(Context &context, GLenum mode, const ArraySet &set, const uint8_t *indices, GLenum type, uint32_t count, uint32_t lowest,
                 uint32_t highest);

// Indices whose vertices span more than gpu::VERTEX_INDEX_LIMIT, in parts of whole primitives: each part is drawn from its own
// lowest index when its span fits, and gathered when it does not.
void DrawIndexedInParts(Context &context, GLenum mode, const ArraySet &set, const uint8_t *indices, GLenum type, uint32_t count)
{
    uint32_t most = MostVerticesPerDraw(context, set, true);
    uint32_t part = SplitCount(mode, most);
    uint32_t overlap = SplitOverlap(mode);
    if (part <= overlap) {
        DrawFanInParts(context, mode, set, count, [indices, type](uint32_t vertex) {
            return IndexAt(indices, type, vertex);
        });
        return;
    }
    uint32_t indexBytes = IndexBytes(type);
    for (uint32_t start = 0; start + overlap < count; start += part - overlap) {
        uint32_t partCount = std::min(part, count - start);
        const uint8_t *partIndices = indices + size_t{start} * indexBytes;
        auto [lowest, highest] = IndexRange(partIndices, type, partCount);
        if (highest - lowest < gpu::VERTEX_INDEX_LIMIT)
            DrawIndexed(context, mode, set, partIndices, type, partCount, lowest, highest);
        else
            DrawGathered(context, mode, set, partIndices, type, partCount);
    }
}

// The triangles count vertices of primitive make, for DRAW_GEOMETRY's misses per triangle (0 for points and lines).
uint32_t PrimitiveTriangles(gpu::Primitive primitive, uint32_t vertices)
{
    switch (primitive) {
    case gpu::Primitive::TRIANGLES:
        return vertices / 3;
    case gpu::Primitive::TRIANGLE_STRIP:
    case gpu::Primitive::TRIANGLE_FAN:
    case gpu::Primitive::POLYGON:
        return vertices >= 3 ? vertices - 2 : 0;
    case gpu::Primitive::QUADS:
        return (vertices / 4) * 2;
    case gpu::Primitive::QUAD_STRIP:
        return vertices >= 4 ? ((vertices - 2) / 2) * 2 : 0;
    default:
        return 0;
    }
}

// Draws count indices of type at indices (in CPU memory), lowest to highest; the indices are lowered by the lowest (and
// the buffers' offsets moved to it) when arrays are staged or the highest is beyond gpu::VERTEX_INDEX_LIMIT.
void DrawIndexed(Context &context, GLenum mode, const ArraySet &set, const uint8_t *indices, GLenum type, uint32_t count, uint32_t lowest,
                 uint32_t highest)
{
    std::optional<gpu::Primitive> primitive = ToPrimitive(mode);
    if (!primitive || count < MinimumVertices(mode))
        return;
    if (highest - lowest >= gpu::VERTEX_INDEX_LIMIT) {
        DrawIndexedInParts(context, mode, set, indices, type, count);
        return;
    }
    uint64_t lap = DrawLapStart(context);
    bool rebase = StagesAny(set) || highest >= gpu::VERTEX_INDEX_LIMIT;
    uint32_t base = rebase ? lowest : 0;
    uint32_t vertices = highest - base + 1;
    DrawPlan plan = PlanDraw(context, mode);
    if (plan.count == 0)
        return;
    DrawLapEnd(context, lap, &DrawMeasure::checks);
    lap = DrawLapStart(context);
    ClaimGpu(context);
    DrawLapEnd(context, lap, &DrawMeasure::claim);
    VertexSetup setup;
    if (!SetUpArrays(context, set, Elements{static_cast<GLint>(base), vertices}, rebase, setup))
        return;
    if (context.drawMeasure.on && profile::CapturesFrame()) {
        uint32_t triangles = PrimitiveTriangles(*primitive, count);
        if (triangles > 0) {
            context.drawMeasure.geometryMisses += ModelVertexCache(context, indices, type, count);
            context.drawMeasure.geometryTriangles += triangles;
            context.drawMeasure.geometryCacheSize = static_cast<uint16_t>(std::clamp(context.vertexCacheSize, 1u, PROFILE_VERTEX_CACHE_MAX));
        }
    }
    DrawInPasses(context, *primitive, setup, set.unused, plan, IndexWords(count), [=](DrawWriter &writer) {
        WriteIndices(writer, indices, type, count, base);
    });
}

}  // namespace

// --- Draws

namespace {

void DrawArraysUnmeasured(Context &context, GLenum mode, GLint first, GLsizei count)
{
    uint64_t lap = DrawLapStart(context);
    std::optional<gpu::Primitive> primitive = ToPrimitive(mode);
    auto vertices = static_cast<uint32_t>(count);
    ArraySet set = FindArrays(context);
    if ((set.enabled & MaskOf(Attribute::POSITION)) == 0 || !primitive || vertices < MinimumVertices(mode) || !CanDraw(context))
        return;
    NoteDrawSource(context, *primitive, false, set);
    // More vertices than one draw takes (more than the indices reach, staged arrays larger than half the ring) go in parts.
    uint32_t most = MostVerticesPerDraw(context, set, false);
    if (vertices > most) {
        uint32_t part = SplitCount(mode, most);
        uint32_t overlap = SplitOverlap(mode);
        if (part <= overlap) {
            DrawFanInParts(context, mode, set, vertices, [first](uint32_t vertex) {
                return static_cast<uint32_t>(first) + vertex;
            });
            return;
        }
        for (uint32_t start = 0; start + overlap < vertices; start += part - overlap)
            DrawArrays(context, mode, first + static_cast<GLint>(start), static_cast<GLsizei>(std::min(part, vertices - start)));
        return;
    }
    // A draw that reaches beyond gpu::VERTEX_INDEX_LIMIT starts at index 0, its buffers' offsets moved to its first vertex.
    bool rebase = StagesAny(set) || static_cast<uint32_t>(first) + vertices > gpu::VERTEX_INDEX_LIMIT;
    DrawPlan plan = PlanDraw(context, mode);
    if (plan.count == 0)
        return;
    DrawLapEnd(context, lap, &DrawMeasure::checks);
    lap = DrawLapStart(context);
    ClaimGpu(context);
    DrawLapEnd(context, lap, &DrawMeasure::claim);
    VertexSetup setup;
    if (!SetUpArrays(context, set, Elements{first, vertices}, rebase, setup))
        return;
    auto start = static_cast<uint32_t>(rebase ? 0 : first);
    DrawInPasses(context, *primitive, setup, set.unused, plan, DrawArraysWords(vertices), [start, vertices](DrawWriter &writer) {
        WriteDrawArrays(writer, start, vertices);
    });
}

}  // namespace

void DrawArrays(Context &context, GLenum mode, GLint first, GLsizei count)
{
    if (WhatIfSkipsDraw(context))
        return;
    AutomaticPass(context);
    if (!profile::RecordsDraws()) [[likely]] {
        DrawArraysUnmeasured(context, mode, first, count);
        return;
    }
    DrawMeasureScope measured(context, static_cast<uint32_t>(std::max(count, 0)));
    DrawArraysUnmeasured(context, mode, first, count);
}

namespace {

void DrawElementsUnmeasured(Context &context, GLenum mode, GLsizei count, GLenum type, const void *indices, GLuint start, GLuint end)
{
    uint64_t lap = DrawLapStart(context);
    std::optional<gpu::Primitive> primitive = ToPrimitive(mode);
    auto indexCount = static_cast<uint32_t>(count);
    ArraySet set = FindArrays(context);
    if ((set.enabled & MaskOf(Attribute::POSITION)) == 0 || !primitive || indexCount < MinimumVertices(mode) || !CanDraw(context))
        return;
    NoteDrawSource(context, *primitive, true, set);
    const uint8_t *indexData = static_cast<const uint8_t *>(indices);
    BufferObject *elements = BoundBuffer(context, GL_ELEMENT_ARRAY_BUFFER);
    if (elements != nullptr) {
        if (elements->size == 0)
            return;
        indexData = ReadableData(*elements) + reinterpret_cast<uintptr_t>(indices);
    }
    if (indexData == nullptr)
        return;
    std::pair<uint32_t, uint32_t> range{start, end};
    if (end < start && elements != nullptr)
        range = BufferIndexRange(*elements, reinterpret_cast<uintptr_t>(indices), type, indexCount);
    else if (end < start)
        range = IndexRange(indexData, type, indexCount);
    DrawLapEnd(context, lap, &DrawMeasure::checks);
    DrawIndexed(context, mode, set, indexData, type, indexCount, range.first, range.second);
}

}  // namespace

void DrawElements(Context &context, GLenum mode, GLsizei count, GLenum type, const void *indices, GLuint start, GLuint end)
{
    if (WhatIfSkipsDraw(context))
        return;
    AutomaticPass(context);
    if (!profile::RecordsDraws()) [[likely]] {
        DrawElementsUnmeasured(context, mode, count, type, indices, start, end);
        return;
    }
    DrawMeasureScope measured(context, static_cast<uint32_t>(std::max(count, 0)));
    DrawElementsUnmeasured(context, mode, count, type, indices, start, end);
}

namespace {

void DrawStoredGeometryUnmeasured(Context &context, StoredGeometry &geometry)
{
    std::optional<gpu::Primitive> primitive = ToPrimitive(geometry.mode);
    if (!primitive || geometry.memory == nullptr || geometry.count < MinimumVertices(geometry.mode) || !CanDraw(context))
        return;
    DrawPlan plan = PlanDraw(context, geometry.mode);
    if (plan.count == 0)
        return;
    if (context.drawMeasure.on) {
        context.drawMeasure.primitiveKind = PrimitiveKindOf(*primitive);
        context.drawMeasure.indexed = 0;
        context.drawMeasure.vertexSource = 3;
        context.drawMeasure.vertexBytes = geometry.vertexBytes;
    }
    ClaimGpu(context);
    VertexSetup setup;
    setup.carried = geometry.carried;
    uint32_t offset = 0;
    uint32_t address = gpu::PhysicalAddressOf(geometry.memory);
    for (uint32_t index = 0; index < ATTRIBUTES; index++) {
        auto attribute = static_cast<Attribute>(index);
        if ((geometry.carried & MaskOf(attribute)) == 0)
            continue;
        setup.sources[index] = ArraySource{gpu::VertexFormat::FLOAT, FloatsOf(attribute), geometry.vertexBytes, address + offset};
        offset += FloatsOf(attribute) * sizeof(float);
    }
    MarkUsed(context, geometry.use);
    uint32_t count = geometry.count;
    DrawInPasses(context, *primitive, setup, UnusedAttributes(context), plan, DrawArraysWords(count), [count](DrawWriter &writer) {
        WriteDrawArrays(writer, 0, count);
    });
}

}  // namespace

void DrawStoredGeometry(Context &context, StoredGeometry &geometry)
{
    if (WhatIfSkipsDraw(context))
        return;
    AutomaticPass(context);
    if (!profile::RecordsDraws()) [[likely]] {
        DrawStoredGeometryUnmeasured(context, geometry);
        return;
    }
    DrawMeasureScope measured(context, geometry.count);
    DrawStoredGeometryUnmeasured(context, geometry);
}

bool ReadArrayElement(Context &context, Attribute attribute, GLint index, float (&value)[4])
{
    const ClientArray &array = ArrayOf(context.state.arrays, attribute);
    const uint8_t *data = ArrayData(context, array);
    if (data == nullptr)
        return false;
    value[0] = 0.0f;
    value[1] = 0.0f;
    value[2] = 0.0f;
    value[3] = 1.0f;
    const uint8_t *element = data + static_cast<ptrdiff_t>(index) * SourceStride(array);
    GLsizei componentBytes = ComponentBytes(array.type);
    for (GLint component = 0; component < array.size && component < 4; component++)
        value[component] = ReadComponent(array.type, element + component * componentBytes, IsNormalized(context, attribute));
    return true;
}

}  // namespace xodk::graphics::gl
