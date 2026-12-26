// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The runtime area's C API (src/runtime/memory/memory.h, src/runtime/threads/threads.h): each function is one call into its C++ twin, which link-time
// optimisation folds (docs/cpp_style.md section 8). The C enums carry the C++ enums' values, checked here.

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <xodk/runtime/memory.h>
#include <xodk/runtime/memory.hpp>
#include <xodk/runtime/threads.h>
#include <xodk/runtime/threads.hpp>

using namespace xodk::runtime;

static_assert(XODK_RUNTIME_CACHE_MODE_CACHED == static_cast<uint32_t>(memory::CacheMode::CACHED));
static_assert(XODK_RUNTIME_CACHE_MODE_UNCACHED == static_cast<uint32_t>(memory::CacheMode::UNCACHED));
static_assert(XODK_RUNTIME_CACHE_MODE_WRITE_COMBINED == static_cast<uint32_t>(memory::CacheMode::WRITE_COMBINED));
static_assert(XODK_RUNTIME_GPU_ADDRESS_LIMIT == memory::GPU_ADDRESS_LIMIT);
static_assert(XODK_RUNTIME_THREAD_PRIORITY_IDLE == static_cast<int32_t>(threads::Priority::IDLE));
static_assert(XODK_RUNTIME_THREAD_PRIORITY_NORMAL == static_cast<int32_t>(threads::Priority::NORMAL));
static_assert(XODK_RUNTIME_THREAD_PRIORITY_TIME_CRITICAL == static_cast<int32_t>(threads::Priority::TIME_CRITICAL));

// Memory for devices, and the memory sizes.

extern "C" void *xodk_runtime_allocate_contiguous(size_t bytes, xodk_runtime_cache_mode mode, size_t alignment, uintptr_t highest_address)
{
    return memory::AllocateContiguous(bytes, static_cast<memory::CacheMode>(mode), alignment, highest_address);
}

extern "C" void xodk_runtime_free_contiguous(void *block)
{
    memory::FreeContiguous(block);
}

extern "C" uintptr_t xodk_runtime_get_physical_address(const void *address)
{
    return memory::GetPhysicalAddress(address);
}

extern "C" size_t xodk_runtime_get_total_memory_bytes(void)
{
    return memory::GetTotalMemoryBytes();
}

extern "C" size_t xodk_runtime_get_available_memory_bytes(void)
{
    return memory::GetAvailableMemoryBytes();
}

// Thread priorities.

extern "C" bool xodk_runtime_set_current_thread_priority(xodk_runtime_thread_priority priority)
{
    return threads::SetCurrentThreadPriority(static_cast<threads::Priority>(priority));
}

// The threads' stacks.

static_assert(sizeof(xodk_runtime_stack_use) == sizeof(threads::StackUse));
static_assert(offsetof(xodk_runtime_stack_use, name) == offsetof(threads::StackUse, name));
static_assert(XODK_RUNTIME_MAX_THREAD_NAME_BYTES == threads::MAX_THREAD_NAME_BYTES);
static_assert(XODK_RUNTIME_MAX_TRACKED_THREADS == threads::MAX_TRACKED_THREADS);

extern "C" void xodk_runtime_get_current_stack_use(xodk_runtime_stack_use *use)
{
    *use = std::bit_cast<xodk_runtime_stack_use>(threads::GetCurrentStackUse());
}

extern "C" size_t xodk_runtime_get_stack_uses(xodk_runtime_stack_use *uses, size_t capacity)
{
    return threads::GetStackUses(std::span(reinterpret_cast<threads::StackUse *>(uses), capacity));
}

extern "C" void xodk_runtime_name_current_thread(const char *name)
{
    threads::NameCurrentThread(name);
}
