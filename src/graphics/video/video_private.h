// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the GPU driver shares with the video output, beside the public API (<xodk/graphics/video.hpp>).

#pragma once

#include <cstdint>

namespace xodk::graphics::video {

// Copies the picture at pixels (lines of pitch bytes, the current mode's size and depth) into a block the kernel keeps
// across the reboot into the next title, which shows it until its own first frame. Any block left before is freed.
// The display then shows the copy (at a pitch of the width's bytes rounded up to 64). Returns the copy's pixels; null
// when there is no mode or no memory for it.
[[nodiscard]] const uint8_t *SavePictureForNextTitle(const uint8_t *pixels, uint32_t pitch);

}  // namespace xodk::graphics::video
