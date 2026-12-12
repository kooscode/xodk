// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The objects' GPU memory and the fences after their last draws (state/resources.h).

#include "engines/opengl/state/resources.h"

#include <algorithm>
#include <new>
#include <xodk/debug/output.hpp>

namespace xodk::graphics::gl {

namespace {

// How long the CPU waits for the GPU to finish with an object's memory.
constexpr uint32_t USE_TIMEOUT_MILLISECONDS = 2000;

}  // namespace

void MarkUsed(Context &context, GpuUse &use)
{
    if (use.pending)
        return;
    use.pending = true;
    // Without memory for the list the use stays pending unlisted: FenceOf gives it the next fence, which comes after
    // every draw so far, this one's too.
    try {
        context.objects.pendingUses.push_back(&use);
    } catch (const std::bad_alloc &) {
        debug::output::Print("OpenGL: out of memory: an object drawn with waits for the next fence\n");
    }
}

uint32_t FenceUses(Context &context)
{
    uint32_t fence = gpu::InsertFence();
    for (GpuUse *use : context.objects.pendingUses) {
        use->pending = false;
        use->fence = fence;
    }
    context.objects.pendingUses.clear();
    return fence;
}

uint32_t FenceOf(Context &context, GpuUse &use)
{
    if (!use.pending)
        return use.fence;
    uint32_t fence = FenceUses(context);
    // A use MarkUsed could not list.
    if (use.pending) {
        use.pending = false;
        use.fence = fence;
    }
    return use.fence;
}

bool IsInUse(Context &context, GpuUse &use)
{
    uint32_t fence = FenceOf(context, use);
    return fence != 0 && !gpu::HasPassed(fence);
}

void WaitUntilUnused(Context &context, GpuUse &use)
{
    uint32_t fence = FenceOf(context, use);
    if (fence == 0 || gpu::HasPassed(fence))
        return;
    if (!gpu::WaitForFence(fence, USE_TIMEOUT_MILLISECONDS))
        debug::output::Print("OpenGL: the GPU did not finish with an object's memory within %u ms\n", USE_TIMEOUT_MILLISECONDS);
}

void FreeAfterUse(Context &context, GpuUse &use, void *memory)
{
    if (memory != nullptr) {
        uint32_t fence = FenceOf(context, use);
        if (fence == 0 || gpu::HasPassed(fence))
            gpu::FreeMemory(memory);
        else
            gpu::FreeMemoryAfter(memory, fence);
    }
    ForgetUse(context, use);
}

void ForgetUse(Context &context, GpuUse &use)
{
    if (use.pending) {
        std::vector<GpuUse *> &pending = context.objects.pendingUses;
        pending.erase(std::remove(pending.begin(), pending.end(), &use), pending.end());
        // The draws that used it are in the push buffer: its memory waits for the next fence.
        use.pending = false;
        use.fence = gpu::InsertFence();
    }
}

}  // namespace xodk::graphics::gl
