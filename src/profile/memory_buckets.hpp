// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The free-block size buckets of the profiler's memory snapshots: the heap's free blocks and the GPU heap's use
// the same eight buckets. Bounds in bytes; the last bucket holds everything above the seventh bound.
#pragma once

#include <cstddef>
#include <cstdint>

namespace xodk::profile::detail {

inline constexpr uint32_t MEMORY_BUCKETS = 8;
inline constexpr size_t MEMORY_BUCKET_BOUNDS[MEMORY_BUCKETS - 1] = {256, 1024, 4096, 16384, 65536, 262144, 1048576};

inline uint32_t MemoryBucket(size_t bytes)
{
    for (uint32_t bucket = 0; bucket < MEMORY_BUCKETS - 1; bucket++) {
        if (bytes <= MEMORY_BUCKET_BOUNDS[bucket])
            return bucket;
    }
    return MEMORY_BUCKETS - 1;
}

}  // namespace xodk::profile::detail
