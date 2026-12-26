// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Rounding for state the draws send every time it changes (texture stages, combiner and fog colours, point sizes).

#pragma once

#include <cstdint>

namespace xodk::graphics::gl {

// std::lround of a float within the int32_t range, inline: half away from zero, the same result for every input. The
// difference from the truncated value is exact in single precision, so one compare decides. picolibc's lroundf is a
// library call, and the draws round several values a state change (0.16 ms a frame of the Quake3 port's CPU samples
// on a 1.6).
inline int32_t RoundToInteger(float value)
{
    auto truncated = static_cast<int32_t>(value);
    float rest = value - static_cast<float>(truncated);
    if (rest >= 0.5f)
        return truncated + 1;
    if (rest <= -0.5f)
        return truncated - 1;
    return truncated;
}

}  // namespace xodk::graphics::gl
