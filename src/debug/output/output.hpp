// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Text for the developer: printed to the debugger (and a serial port, where the BIOS has one), never on screen. Safe to
// call anywhere, an audio or GPU callback included. Text on screen is <xodk/debug/screen.hpp>. The C API is
// <xodk/debug/output.h>.

#pragma once

#include <cstdarg>

namespace xodk::debug::output {

// The longest text one call prints, in bytes; longer text is cut there.
inline constexpr unsigned int LINE_BYTES = 512;

// Prints format with printf's integer, character, string and pointer conversions (the kernel's formatter: no floating
// point, which a DPC must not touch anyway). Floats are formatted with snprintf first and printed as text ("%s").
void Print(const char *format, ...) __attribute__((format(printf, 1, 2)));
void PrintArguments(const char *format, va_list arguments) __attribute__((format(printf, 1, 0)));

// --- State lines
//
// For a title that stands still without a word: every seconds, a thread of the SDK's own (16 KB of stack, nothing
// else) prints the console's free memory, the C heap's use, and for every thread its name and how much of its stack
// it has used (<xodk/runtime/threads.hpp>), each line starting "state: ". The last lines before the freeze then say
// whether memory or a stack had run out. Off until started; 0 seconds stops them, as StopStateLines does.
void StartStateLines(unsigned int seconds);
void StopStateLines();

// Prints the same lines once, now, on the calling thread.
void PrintState();

}  // namespace xodk::debug::output
