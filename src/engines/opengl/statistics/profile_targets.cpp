// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profiler's render target records (profile_targets.h).

#include "engines/opengl/statistics/profile_targets.h"

#include "engines/opengl/state/state.h"
#include <algorithm>
#include <cstdint>
#include <xodk/graphics/gpu.hpp>
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

// Whether the context's target state belongs to the recording now on; resets it for a new recording.
bool EnsureTargetEpoch(Context &context)
{
    ProfileTargets &targets = context.profileTargets;
    uint32_t epoch = profile::RecordingEpoch();
    if (targets.epoch == epoch)
        return false;
    targets = ProfileTargets{};
    targets.epoch = epoch;
    return true;
}

uint32_t ColorFormatCode(const Surface &surface)
{
    if (!surface.hasColor)
        return 0;
    if (surface.redBits == 5 && surface.greenBits == 6 && surface.blueBits == 5)
        return 1;
    if (surface.redBits == 5 && surface.greenBits == 5 && surface.blueBits == 5)
        return 2;
    if (surface.redBits == 8 && surface.greenBits == 8 && surface.blueBits == 8)
        return surface.alphaBits == 8 ? 3 : 4;
    if (surface.redBits == 4 && surface.greenBits == 4 && surface.blueBits == 4)
        return 5;
    return 6;
}

uint64_t PackTarget(const Context &context, const gpu::BufferTile &tile)
{
    const Surface &surface = context.surface;
    uint64_t value = static_cast<uint64_t>(std::min<uint32_t>(surface.width, 0xFFF));
    value |= static_cast<uint64_t>(std::min<uint32_t>(surface.height, 0xFFF)) << 12;
    uint32_t samples = surface.samples >= 4 ? 2 : surface.samples == 2 ? 1 : 0;
    value |= static_cast<uint64_t>(samples) << 24;
    value |= static_cast<uint64_t>(ColorFormatCode(surface)) << 26;
    uint32_t depthFormat = !surface.hasDepth ? 0 : surface.depthBits == 16 ? 1 : 2;
    value |= static_cast<uint64_t>(depthFormat) << 30;
    bool depthTiled = tile.tiled && tile.depth;
    value |= static_cast<uint64_t>(surface.hasColor ? 1u : 0u) << 33;
    value |= static_cast<uint64_t>(surface.hasDepth ? 1u : 0u) << 34;
    value |= static_cast<uint64_t>(surface.hasStencil ? 1u : 0u) << 35;
    value |= static_cast<uint64_t>(surface.swizzled ? 1u : 0u) << 36;
    value |= static_cast<uint64_t>(surface.colorStandIn ? 1u : 0u) << 37;
    value |= static_cast<uint64_t>(depthTiled ? 1u : 0u) << 38;
    value |= static_cast<uint64_t>(depthTiled && tile.compressed ? 1u : 0u) << 39;
    value |= static_cast<uint64_t>(surface.depthSource & 7u) << 40;
    value |= static_cast<uint64_t>(depthTiled ? tile.index : 0u) << 43;
    value |= static_cast<uint64_t>(depthTiled ? std::min<uint32_t>(tile.firstTag, 0x1FFFFu) : 0u) << 46;
    bool filterNicest = surface.samples > 1 && context.state.multisample.filterHint == GL_NICEST;
    value |= static_cast<uint64_t>(filterNicest ? 1u : 0u) << 63;
    return value;
}

uint64_t KeyOf(uint64_t value, const Surface &surface)
{
    uint64_t key = 1469598103934665603ull;
    auto mix = [&key](uint64_t part) {
        key ^= part;
        key *= 1099511628211ull;
    };
    mix(value);
    mix(reinterpret_cast<uintptr_t>(surface.depthMemory));
    mix(reinterpret_cast<uintptr_t>(surface.colorMemory));
    mix(surface.framebufferName);
    return key;
}

}  // namespace

void RecordTargetForProfile(Context &context)
{
    ProfileTargets &targets = context.profileTargets;
    if (!profile::IsRecording()) {
        targets.dirty = true;
        return;
    }
    if (EnsureTargetEpoch(context))
        targets.dirty = true;
    if (!targets.dirty)
        return;
    targets.dirty = false;
    gpu::BufferTile tile;
    if (context.surface.depthMemory != nullptr)
        tile = gpu::DescribeBufferTile(context.surface.depthMemory);
    uint64_t value = PackTarget(context, tile);
    uint64_t key = KeyOf(value, context.surface);
    if (targets.valid && targets.lastKey == key)
        return;
    targets.valid = true;
    targets.lastKey = key;
    uint32_t number = targets.nextNumber++;
    profile::RecordTarget(number, value);
}

void NoteDepthOnlyClearAfterStencil(Context &context)
{
    if (!profile::IsRecording())
        return;
    static_cast<void>(EnsureTargetEpoch(context));
    context.profileTargets.depthOnlyClears++;
}

void RecordTargetFrameForProfile(Context &context)
{
    if (!profile::IsRecording()) {
        context.profileTargets.depthOnlyClears = 0;
        return;
    }
    static_cast<void>(EnsureTargetEpoch(context));
    profile::Count("depth-only clears leaving stencil a frame", context.profileTargets.depthOnlyClears);
    context.profileTargets.depthOnlyClears = 0;
}

}  // namespace xodk::graphics::gl
