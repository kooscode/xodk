// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Equality of small blocks of words (matrices, vertex formats, constants, current values) compared inline. Draws compare
// such blocks every time to skip state the GPU already holds, and each call to memcmp for them cost more than the
// comparison itself: 1.4% of the Quake3 port's CPU samples on a 1.6 for the vertex setup alone, and 96 calls a draw for
// a vertex program's constants.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace xodk::graphics::gl {

// Whether first and second hold the same bytes, compared a word at a time (Block's size is a multiple of 4).
template <typename Block>
[[nodiscard]] inline bool SameWords(const Block &first, const Block &second)
{
    static_assert(sizeof(Block) % sizeof(uint32_t) == 0);
    constexpr size_t WORDS = sizeof(Block) / sizeof(uint32_t);
    const auto *left = reinterpret_cast<const unsigned char *>(&first);
    const auto *right = reinterpret_cast<const unsigned char *>(&second);
    for (size_t index = 0; index < WORDS; index++) {
        uint32_t leftWord;
        uint32_t rightWord;
        std::memcpy(&leftWord, left + index * sizeof(uint32_t), sizeof(uint32_t));
        std::memcpy(&rightWord, right + index * sizeof(uint32_t), sizeof(uint32_t));
        if (leftWord != rightWord)
            return false;
    }
    return true;
}

}  // namespace xodk::graphics::gl
