// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C heap's free-block figures at a snapshot (the profiler's memory map): walking dlmalloc's chunks with
// dlmalloc_inspect_all (the build defines MALLOC_INSPECT_ALL). Slow (it walks every chunk), so only at snapshots.
#pragma once

#include <cstdint>
#include "profile/memory_buckets.hpp"

namespace xodk::runtime::heap {

struct Fragmentation {
    uint32_t freeBytes;
    uint32_t largestFreeBlock;
    uint32_t freeBlocks;
    uint32_t histogram[xodk::profile::detail::MEMORY_BUCKETS];
};

void GetFragmentation(Fragmentation *fragmentation);

}  // namespace xodk::runtime::heap
