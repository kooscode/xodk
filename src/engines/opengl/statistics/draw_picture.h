// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profiler's pictures of a frame's draws (<xodk/profile/profile.hpp>, Settings::pictures): after each draw of the
// pictures' frame, the GPU's work is waited for and every Nth pixel of the render target is read into a picture about
// 160 pixels wide, in RGB565, for the PC to step through the frame draw by draw.

#pragma once

#include <cstdint>

namespace xodk::graphics::gl {

struct Context;

// After a draw (its DRAW event): a picture of the render target as the draw left it, when the frame takes pictures.
void TakeDrawPicture(Context &context, uint32_t drawEvent);

}  // namespace xodk::graphics::gl
