// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What OpenGL tells the profiler at each swap (profile_records.h).

#include "engines/opengl/statistics/profile_records.h"

#include "engines/opengl/framebuffer/framebuffers.h"
#include "engines/opengl/geometry/buffers.h"
#include "engines/opengl/state/display_lists.h"
#include "engines/opengl/state/state.h"
#include "engines/opengl/statistics/profile_targets.h"
#include "engines/opengl/texture/textures.h"
#include <algorithm>
#include <xodk/graphics/gpu.hpp>
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

// A size or a GL enum in a 16-bit field of the record (sizes on the NV2A stay far below it).
uint16_t Field(uint64_t value)
{
    return static_cast<uint16_t>(std::min<uint64_t>(value, 0xFFFF));
}

uint32_t Bytes(uint64_t value)
{
    return static_cast<uint32_t>(std::min<uint64_t>(value, 0xFFFFFFFFu));
}

// The texture's record: its GPU memory, level 0's size and the format the title gave its base level.
profile::Resource TextureRecord(const TextureObject &texture)
{
    const TextureStorage &storage = texture.storage;
    int base = std::clamp(texture.baseLevel, 0, MAX_TEXTURE_LEVELS - 1);
    return profile::Resource{"texture", texture.name, Bytes(storage.bytes), Field(storage.width), Field(storage.height), Field(storage.depth),
                             Field(texture.levels[0][base].internalFormat), Field(storage.levelCount), Field(storage.faces), texture.uploadSite};
}

// Calls record with every resource the context holds, in GPU memory or (display lists, buffers' copies) in the heap.
template <typename Record>
void ForEachResource(Context &context, Record &&record)
{
    ObjectTables &objects = context.objects;
    for (const auto &[name, texture] : objects.textures) {
        if (texture != nullptr && texture->storage.bytes > 0)
            record(TextureRecord(*texture));
    }
    for (const auto &texture : objects.defaultTextures) {
        if (texture != nullptr && texture->storage.bytes > 0)
            record(TextureRecord(*texture));
    }
    for (const auto &[name, buffer] : objects.buffers) {
        if (buffer == nullptr || buffer->size == 0)
            continue;
        record(profile::Resource{"buffer", name, Bytes(static_cast<uint64_t>(buffer->size)), 0, 0, 0, Field(buffer->usage), 0, 0});
        if (buffer->hasCopy)
            record(profile::Resource{"buffer copy", name, Bytes(buffer->copy.size()), 0, 0, 0, Field(buffer->usage), 0, 0});
    }
    if (objects.lists != nullptr) {
        for (const auto &[name, list] : objects.lists->lists) {
            if (list == nullptr)
                continue;
            uint64_t bytes = 0;
            for (const auto &geometry : list->geometry)
                bytes += static_cast<uint64_t>(geometry->count) * geometry->vertexBytes;
            record(profile::Resource{"display list", name, Bytes(bytes), 0, 0, 0, 0, Field(list->commands.size()), 0});
        }
    }
    if (context.framebuffers != nullptr) {
        for (const auto &[name, renderbuffer] : context.framebuffers->renderbuffers) {
            if (renderbuffer != nullptr && renderbuffer->bytes > 0)
                record(profile::Resource{"renderbuffer", name, Bytes(renderbuffer->bytes), Field(renderbuffer->width), Field(renderbuffer->height), 0,
                                         Field(renderbuffer->internalFormat), 1, 1});
        }
        const MultisampleBuffers &multisample = context.framebuffers->multisample;
        if (multisample.bytes > 0)
            record(profile::Resource{"multisampled buffers", 0, Bytes(multisample.bytes), 0, 0, 0, 0, 1, 1});
    }
    if (context.staging.bytes > 0)
        record(profile::Resource{"staging ring", 0, Bytes(context.staging.bytes), 0, 0, 0, 0, 0, 0});
    // The window's colour buffers, its depth-stencil buffer and the extra buffers, together; levels holds the colour
    // buffers' count.
    int framebuffers = gpu::GetFramebufferCount();
    if (gpu::GetFramebufferBytes() > 0)
        record(profile::Resource{"framebuffers", 0, Bytes(gpu::GetFramebufferBytes()),
                                 Field(gpu::GetFramebufferWidth()), Field(gpu::GetFramebufferHeight()), 0, 0, Field(framebuffers), 1});
}

}  // namespace

void RecordFrameForProfile(Context &context)
{
    RecordTargetFrameForProfile(context);
    ProfileFrameMarks &marks = context.profileMarks;
    // Not recording: the marks are forgotten, so that the next recording's first frame counts only itself.
    if (!profile::IsRecording()) {
        marks.known = false;
        return;
    }
    gpu::MemoryStatistics memory = gpu::GetMemoryStatistics();
    profile::Count("GPU heap used", static_cast<int64_t>(memory.usedBytes));
    profile::Count("GPU heap regions", memory.regionCount);
    // What the frame took of the staging ring (client arrays) and of the push buffer: their highest values over a
    // capture against the ring's and the buffer's sizes say how close a frame came to waiting for the GPU.
    const Staging &staging = context.staging;
    uint64_t stagingBytes = static_cast<uint64_t>(staging.laps - marks.stagingLaps) * staging.bytes + staging.head - marks.stagingHead;
    uint64_t pushWords = gpu::GetPushBufferStatistics().words;
    const CombinerSetupCache &setups = context.combinerSetups;
    if (marks.known) {
        profile::Count("staging bytes a frame", static_cast<int64_t>(stagingBytes));
        profile::Count("push buffer bytes a frame", static_cast<int64_t>((pushWords - marks.pushBufferWords) * 4));
        // How the frame's combiner set-ups came: the one the GPU held, a kept one sent again, one built.
        profile::Count("combiner set-ups on the GPU a frame", setups.onGpuCount - marks.combinersOnGpu);
        profile::Count("combiner set-ups replayed a frame", setups.replayedCount - marks.combinersReplayed);
        profile::Count("combiner set-ups built a frame", setups.builtCount - marks.combinersBuilt);
        profile::Count("GL_ALWAYS depth writes a frame", context.profilePipeline.alwaysDepthWrites - marks.alwaysDepthWrites);
    }
    marks.known = true;
    marks.stagingHead = staging.head;
    marks.stagingLaps = staging.laps;
    marks.pushBufferWords = pushWords;
    marks.combinersOnGpu = setups.onGpuCount;
    marks.combinersReplayed = setups.replayedCount;
    marks.combinersBuilt = setups.builtCount;
    marks.alwaysDepthWrites = context.profilePipeline.alwaysDepthWrites;
    uint32_t snapshot = profile::GetSnapshotNumber();
    if (snapshot == marks.snapshotNumber)
        return;
    marks.snapshotNumber = snapshot;
    uint32_t count = 0;
    ForEachResource(context, [&count](const profile::Resource &) {
        count++;
    });
    profile::BeginSnapshot("OpenGL", count);
    ForEachResource(context, [](const profile::Resource &resource) {
        profile::RecordResource(resource);
    });
}

}  // namespace xodk::graphics::gl
