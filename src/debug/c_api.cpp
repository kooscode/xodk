// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The debug area's C API (src/debug/*/*.h): each function is one call into its C++ twin, which link-time
// optimisation folds (docs/cpp_style.md section 8). The C enums carry the C++ enums' values, checked here.

#include <cstdarg>
#include <cstddef>
#include <xodk/debug/output.h>
#include <xodk/debug/output.hpp>
#include <xodk/debug/screen.h>
#include <xodk/debug/screen.hpp>

using namespace xodk::debug;

static_assert(XODK_DEBUG_OUTPUT_LINE_BYTES == output::LINE_BYTES);
static_assert(XODK_DEBUG_SCREEN_MAXIMUM_TEXT_SCALE == screen::MAXIMUM_TEXT_SCALE);

// Debug output.

extern "C" void xodk_debug_output_print(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    output::PrintArguments(format, arguments);
    va_end(arguments);
}

extern "C" void xodk_debug_output_print_arguments(const char *format, va_list arguments)
{
    output::PrintArguments(format, arguments);
}

extern "C" void xodk_debug_output_start_state_lines(unsigned int seconds)
{
    output::StartStateLines(seconds);
}

extern "C" void xodk_debug_output_stop_state_lines(void)
{
    output::StopStateLines();
}

extern "C" void xodk_debug_output_print_state(void)
{
    output::PrintState();
}

// The debug screen.

extern "C" void xodk_debug_screen_print(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    screen::PrintArguments(format, arguments);
    va_end(arguments);
}

extern "C" void xodk_debug_screen_print_text(const char *text)
{
    xodk::debug::screen::PrintText(text);
}

extern "C" void xodk_debug_screen_clear(void)
{
    screen::Clear();
}

extern "C" void xodk_debug_screen_move_cursor(int x, int y)
{
    screen::MoveCursor(x, y);
}

extern "C" void xodk_debug_screen_reset_cursor(void)
{
    screen::ResetCursor();
}

extern "C" void xodk_debug_screen_set_text_color(uint32_t red_green_blue)
{
    screen::SetTextColor(red_green_blue);
}

extern "C" void xodk_debug_screen_set_text_scale(int scale)
{
    screen::SetTextScale(scale);
}
