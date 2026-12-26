// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/debug/screen.hpp>: text on the screen without a renderer.

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void xodk_debug_screen_print(const char *format, ...) __attribute__((format(printf, 1, 2)));
// Text as it is, without formatting: usable at any IRQL (xodk::debug::screen::PrintText).
void xodk_debug_screen_print_text(const char *text);
void xodk_debug_screen_clear(void);
void xodk_debug_screen_move_cursor(int x, int y);
void xodk_debug_screen_reset_cursor(void);
void xodk_debug_screen_set_text_color(uint32_t red_green_blue);
void xodk_debug_screen_set_text_scale(int scale);

#define XODK_DEBUG_SCREEN_MAXIMUM_TEXT_SCALE 8

#ifdef __cplusplus
}
#endif
