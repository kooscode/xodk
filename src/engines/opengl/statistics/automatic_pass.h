// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Automatic passes: when frame statistics are active and the title did not call BeginPass, a pass starts at each
// render target change, named by the target's size and format.
#pragma once

namespace xodk::graphics::gl {

struct Context;

void AutomaticPass(Context &context);

}  // namespace xodk::graphics::gl
