// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Memory the GPU reads (<xodk/graphics/gpu.hpp>): the GPU heap. It takes large contiguous write-combined regions from
// runtime::memory (1 MB, or one allocation's size when larger) and hands out blocks of them, so textures and buffers do
// not each cost a kernel call and a page.
//
// The heap's bookkeeping lives in ordinary memory, never in the blocks: the regions are write-combined, and reading them
// back would be very slow (which also rules out allocators that keep headers inside the memory, such as dlmalloc's
// mspaces). Free blocks are kept by address (to merge neighbours) and by size (to find a block), allocations by address.
// Blocks never merge across regions; a region that becomes entirely free goes back to the system at once, so freeing
// everything returns the heap to what it held before. Memory the GPU may still read is freed once a fence has passed
// (FreeMemoryAfter): the heap looks for passed fences when it allocates, at each frame's end, after a fence wait
// (WaitForFence) and when asked for its statistics.
//
// Running out of memory never leaves the heap half changed and never throws: an allocation makes the bookkeeping entries
// it and its later free need before it changes anything (when there is no memory for them it returns null), and each
// allocation keeps the map nodes its free block will take, so freeing (at once or after a fence) allocates nothing and
// cannot fail, even when the system has no memory left, which is when titles free memory.

#include "graphics/gpu/driver.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <new>
#include <optional>
#include <xodk/runtime/memory.hpp>
#include <unordered_map>
#include <vector>
#include <xodk/debug/output.hpp>
#include <xodk/profile/profile.hpp>
#include "profile/memory_buckets.hpp"

namespace xodk::graphics::gpu {

namespace {

constexpr size_t REGION_BYTES = 1024 * 1024;
// Larger allocations get a region of their own, rounded up to this.
constexpr size_t LARGE_REGION_GRANULE = 64 * 1024;
// Regions are aligned for the GPU's tiles: an allocation aligned to this or less needs no room to align it in a region.
constexpr size_t REGION_ALIGNMENT = 16 * 1024;
// Every block starts and ends on this boundary. The NV2A rejects a texture offset that is only 64-byte aligned
// (NV097_SET_TEXTURE_OFFSET "invalid data" for 0x...240 on a 1.6; xemu accepts it), so blocks are 128-byte aligned.
constexpr size_t MINIMUM_ALIGNMENT = 128;
// The pending frees' first capacity; it doubles from there.
constexpr size_t FIRST_PENDING_CAPACITY = 64;

size_t AlignUp(size_t value, size_t alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

// Free block start -> bytes, and bytes -> start.
using FreeByAddress = std::map<uintptr_t, size_t>;
using FreeBySize = std::multimap<size_t, uintptr_t>;

// The two map nodes a free block's entries take, made before they are needed so that inserting them allocates nothing.
struct FreeBlockNodes {
    FreeByAddress::node_type byAddress;
    FreeBySize::node_type bySize;
};

// A block given out: its size, and the nodes it takes as a free block again.
struct Allocation {
    size_t bytes = 0;
    FreeBlockNodes nodes;
};

using Allocations = std::unordered_map<uintptr_t, Allocation>;

struct PendingFree {
    uintptr_t address;
    uint32_t fence;
};

struct Heap {
    std::mutex lock;
    // Region start -> bytes.
    std::map<uintptr_t, size_t> regions;
    FreeByAddress freeByAddress;
    FreeBySize freeBySize;
    Allocations allocations;
    // Never longer than allocations, and never with less capacity: FreeMemoryAfter appends without allocating.
    std::vector<PendingFree> pending;
    size_t reservedBytes = 0;
    size_t usedBytes = 0;
    size_t pendingBytes = 0;
};

Heap &TheHeap()
{
    static Heap heap;
    return heap;
}

// --- Free blocks (nothing here allocates but MakeFreeBlockNodes)

// The nodes of one free block; throws std::bad_alloc when there is no memory for them.
FreeBlockNodes MakeFreeBlockNodes()
{
    FreeByAddress addresses;
    addresses.emplace(0, 0);
    FreeBySize sizes;
    sizes.emplace(0, 0);
    return FreeBlockNodes{addresses.extract(addresses.begin()), sizes.extract(sizes.begin())};
}

bool IsRegionStart(const Heap &heap, uintptr_t address)
{
    return heap.regions.contains(address);
}

void AddFreeBlock(Heap &heap, uintptr_t address, size_t bytes, FreeBlockNodes &&nodes)
{
    nodes.byAddress.key() = address;
    nodes.byAddress.mapped() = bytes;
    heap.freeByAddress.insert(std::move(nodes.byAddress));
    nodes.bySize.key() = bytes;
    nodes.bySize.mapped() = address;
    heap.freeBySize.insert(std::move(nodes.bySize));
}

// Takes a free block out of both maps; its nodes come back for another block.
FreeBlockNodes RemoveFreeBlock(Heap &heap, uintptr_t address, size_t bytes)
{
    FreeBlockNodes nodes;
    nodes.byAddress = heap.freeByAddress.extract(address);
    auto [first, last] = heap.freeBySize.equal_range(bytes);
    for (auto entry = first; entry != last; ++entry) {
        if (entry->second == address) {
            nodes.bySize = heap.freeBySize.extract(entry);
            break;
        }
    }
    return nodes;
}

// Gives a free block that covers a whole region back to the system.
void ReleaseRegionIfEmpty(Heap &heap, uintptr_t address, size_t bytes)
{
    auto region = heap.regions.find(address);
    if (region == heap.regions.end() || region->second != bytes)
        return;
    static_cast<void>(RemoveFreeBlock(heap, address, bytes));
    heap.regions.erase(region);
    heap.reservedBytes -= bytes;
    runtime::memory::FreeContiguous(reinterpret_cast<void *>(address));
}

// Returns a block to the free blocks in nodes, merged with free neighbours in the same region (whose nodes are then
// dropped).
void FreeBlock(Heap &heap, uintptr_t address, size_t bytes, FreeBlockNodes &&nodes)
{
    auto next = heap.freeByAddress.lower_bound(address);
    if (next != heap.freeByAddress.end() && next->first == address + bytes && !IsRegionStart(heap, next->first)) {
        size_t nextBytes = next->second;
        static_cast<void>(RemoveFreeBlock(heap, next->first, nextBytes));
        bytes += nextBytes;
        next = heap.freeByAddress.lower_bound(address);
    }
    if (next != heap.freeByAddress.begin() && !IsRegionStart(heap, address)) {
        auto previous = std::prev(next);
        if (previous->first + previous->second == address) {
            uintptr_t previousAddress = previous->first;
            size_t previousBytes = previous->second;
            static_cast<void>(RemoveFreeBlock(heap, previousAddress, previousBytes));
            address = previousAddress;
            bytes += previousBytes;
        }
    }
    AddFreeBlock(heap, address, bytes, std::move(nodes));
    ReleaseRegionIfEmpty(heap, address, bytes);
}

// Frees an allocation: its entry goes, and its block returns to the free blocks in the nodes it kept.
void FreeAllocation(Heap &heap, Allocations::iterator allocation)
{
    uintptr_t address = allocation->first;
    size_t bytes = allocation->second.bytes;
    FreeBlockNodes nodes = std::move(allocation->second.nodes);
    heap.allocations.erase(allocation);
    FreeBlock(heap, address, bytes, std::move(nodes));
}

// --- Taking blocks

// Where an allocation goes: in the free block at blockStart (blockBytes long), from start on.
struct Placement {
    uintptr_t blockStart;
    size_t blockBytes;
    uintptr_t start;
};

// The smallest free block that holds bytes at alignment, or none; changes nothing.
std::optional<Placement> FindPlacement(const Heap &heap, size_t bytes, size_t alignment)
{
    for (auto candidate = heap.freeBySize.lower_bound(bytes); candidate != heap.freeBySize.end(); ++candidate) {
        uintptr_t blockStart = candidate->second;
        size_t blockBytes = candidate->first;
        uintptr_t start = AlignUp(blockStart, alignment);
        if (start + bytes <= blockStart + blockBytes)
            return Placement{blockStart, blockBytes, start};
    }
    return std::nullopt;
}

// Takes bytes at placement out of the free blocks, allocating nothing: the space before and after it stays free, in the
// block's own nodes and, when there is space on both sides, in spare.
void TakePlacement(Heap &heap, const Placement &placement, size_t bytes, FreeBlockNodes &&spare)
{
    FreeBlockNodes nodes = RemoveFreeBlock(heap, placement.blockStart, placement.blockBytes);
    if (placement.start > placement.blockStart) {
        AddFreeBlock(heap, placement.blockStart, placement.start - placement.blockStart, std::move(nodes));
        nodes = std::move(spare);
    }
    uintptr_t end = placement.start + bytes;
    uintptr_t blockEnd = placement.blockStart + placement.blockBytes;
    if (end < blockEnd)
        AddFreeBlock(heap, end, blockEnd - end, std::move(nodes));
}

// Adds a region that holds bytes at alignment; false when the system has no contiguous memory for it. Throws
// std::bad_alloc, with nothing changed, when there is no memory for its bookkeeping.
bool AddRegion(Heap &heap, size_t bytes, size_t alignment)
{
    // A region starts REGION_ALIGNMENT aligned: only a larger alignment needs room in front of the block.
    size_t padding = alignment > REGION_ALIGNMENT ? alignment : 0;
    size_t regionBytes = REGION_BYTES;
    if (bytes + padding > REGION_BYTES)
        regionBytes = AlignUp(bytes + padding, LARGE_REGION_GRANULE);
    FreeBlockNodes nodes = MakeFreeBlockNodes();
    void *region = runtime::memory::AllocateContiguous(regionBytes, runtime::memory::CacheMode::WRITE_COMBINED, REGION_ALIGNMENT, ALL_MEMORY_LIMIT);
    if (region == nullptr)
        return false;
    auto address = reinterpret_cast<uintptr_t>(region);
    try {
        heap.regions.emplace(address, regionBytes);
    } catch (const std::bad_alloc &) {
        runtime::memory::FreeContiguous(region);
        throw;
    }
    heap.reservedBytes += regionBytes;
    AddFreeBlock(heap, address, regionBytes, std::move(nodes));
    return true;
}

void CollectLocked(Heap &heap)
{
    size_t kept = 0;
    for (const PendingFree &entry : heap.pending) {
        if (!HasPassed(entry.fence)) {
            heap.pending[kept] = entry;
            kept++;
            continue;
        }
        auto allocation = heap.allocations.find(entry.address);
        heap.pendingBytes -= allocation->second.bytes;
        FreeAllocation(heap, allocation);
    }
    heap.pending.resize(kept);
}

// Says on the debug output what an allocation that failed asked for and what there was: a level or a map that does not
// load names the GPU heap's state and the system's free memory instead of failing quietly. It allocates nothing.
void ReportOutOfMemory(const Heap &heap, size_t bytes, size_t alignment)
{
    size_t largest = heap.freeBySize.empty() ? 0 : std::prev(heap.freeBySize.end())->first;
    size_t region = bytes > REGION_BYTES ? AlignUp(bytes, LARGE_REGION_GRANULE) : REGION_BYTES;
    debug::output::Print("GPU: out of memory: %lu KB asked (aligned to %lu); the GPU heap has %lu KB in %lu regions, %lu KB used, %lu KB waiting for the "
                         "GPU, its largest free block %lu KB; a new %lu KB region did not fit in the system's %lu KB free\n",
                         static_cast<unsigned long>(bytes / 1024), static_cast<unsigned long>(alignment), static_cast<unsigned long>(heap.reservedBytes / 1024),
                         static_cast<unsigned long>(heap.regions.size()), static_cast<unsigned long>(heap.usedBytes / 1024),
                         static_cast<unsigned long>(heap.pendingBytes / 1024), static_cast<unsigned long>(largest / 1024),
                         static_cast<unsigned long>(region / 1024), static_cast<unsigned long>(runtime::memory::GetAvailableMemoryBytes() / 1024));
    profile::Mark("GPU memory ran out", static_cast<int64_t>(bytes));
}

// AllocateMemory's work under the lock: every allocation of bookkeeping first (any of them may throw std::bad_alloc, with
// nothing changed), then the block, which allocates nothing.
void *AllocateLocked(Heap &heap, size_t bytes, size_t alignment)
{
    FreeBlockNodes allocationNodes = MakeFreeBlockNodes();
    FreeBlockNodes spare = MakeFreeBlockNodes();
    if (heap.pending.capacity() < heap.allocations.size() + 1)
        heap.pending.reserve(std::max(heap.pending.capacity() * 2, FIRST_PENDING_CAPACITY));
    std::optional<Placement> placement = FindPlacement(heap, bytes, alignment);
    if (!placement) {
        if (!AddRegion(heap, bytes, alignment)) {
            ReportOutOfMemory(heap, bytes, alignment);
            return nullptr;
        }
        placement = FindPlacement(heap, bytes, alignment);
    }
    // The entry is the last step that may fail; a region just added stays, free, for the next allocation.
    Allocation &allocation = heap.allocations.try_emplace(placement->start).first->second;
    allocation.bytes = bytes;
    allocation.nodes = std::move(allocationNodes);
    TakePlacement(heap, *placement, bytes, std::move(spare));
    heap.usedBytes += bytes;
    return reinterpret_cast<void *>(placement->start);
}

}  // namespace

void *AllocateMemory(size_t bytes, size_t alignment)
{
    if (alignment < MINIMUM_ALIGNMENT)
        alignment = MINIMUM_ALIGNMENT;
    if ((alignment & (alignment - 1)) != 0)
        return nullptr;
    bytes = AlignUp(bytes == 0 ? 1 : bytes, MINIMUM_ALIGNMENT);
    Heap &heap = TheHeap();
    std::lock_guard guard(heap.lock);
    CollectLocked(heap);
    try {
        return AllocateLocked(heap, bytes, alignment);
    } catch (const std::bad_alloc &) {
        return nullptr;
    }
}

void FreeMemory(void *memory)
{
    if (memory == nullptr)
        return;
    // A buffer's spare tile goes back first (outside the heap's lock: the wait for the GPU collects freed memory).
    ReleaseSpareTile(memory, 0);
    Heap &heap = TheHeap();
    std::lock_guard guard(heap.lock);
    auto allocation = heap.allocations.find(reinterpret_cast<uintptr_t>(memory));
    if (allocation == heap.allocations.end())
        return;
    heap.usedBytes -= allocation->second.bytes;
    FreeAllocation(heap, allocation);
}

void FreeMemoryAfter(void *memory, uint32_t fence)
{
    if (memory == nullptr)
        return;
    if (HasPassed(fence) || ReleaseSpareTile(memory, fence)) {
        FreeMemory(memory);
        return;
    }
    Heap &heap = TheHeap();
    std::lock_guard guard(heap.lock);
    auto allocation = heap.allocations.find(reinterpret_cast<uintptr_t>(memory));
    if (allocation == heap.allocations.end())
        return;
    heap.usedBytes -= allocation->second.bytes;
    heap.pendingBytes += allocation->second.bytes;
    heap.pending.push_back(PendingFree{allocation->first, fence});
}

void CollectFreedMemory()
{
    Heap &heap = TheHeap();
    std::lock_guard guard(heap.lock);
    CollectLocked(heap);
}

// At shutdown the GPU has stopped: everything waiting for a fence is free.
void ReleaseDeferredMemory()
{
    Heap &heap = TheHeap();
    std::lock_guard guard(heap.lock);
    for (const PendingFree &entry : heap.pending)
        FreeAllocation(heap, heap.allocations.find(entry.address));
    heap.pending.clear();
    heap.pendingBytes = 0;
}

MemoryStatistics GetMemoryStatistics()
{
    Heap &heap = TheHeap();
    std::lock_guard guard(heap.lock);
    // Memory whose fence has passed is free: the statistics say so.
    CollectLocked(heap);
    MemoryStatistics statistics{};
    statistics.reservedBytes = heap.reservedBytes;
    statistics.usedBytes = heap.usedBytes;
    statistics.pendingFreeBytes = heap.pendingBytes;
    if (!heap.freeBySize.empty())
        statistics.largestFreeBlock = std::prev(heap.freeBySize.end())->first;
    statistics.allocationCount = static_cast<uint32_t>(heap.allocations.size());
    statistics.regionCount = static_cast<uint32_t>(heap.regions.size());
    statistics.freeBlockCount = static_cast<uint32_t>(heap.freeBySize.size());
    for (const auto &[bytes, address] : heap.freeBySize) {
        static_cast<void>(address);
        statistics.freeBlockHistogram[profile::detail::MemoryBucket(bytes)]++;
    }
    return statistics;
}

uint32_t PhysicalAddressOf(const void *memory)
{
    return static_cast<uint32_t>(runtime::memory::GetPhysicalAddress(memory));
}

}  // namespace xodk::graphics::gpu
