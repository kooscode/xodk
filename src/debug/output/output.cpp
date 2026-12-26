// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Text for the debugger: formatted on the stack by the kernel's own formatter and handed to its DbgPrint as one string.
// The C library's vsnprintf is not used: it reaches thread-local state (errno, the locale), which a DPC, running on
// whatever thread it interrupted, does not have.

#include <xodk/debug/output.hpp>
#include "runtime/kernel/kernel.h"
#include <cstddef>
#include <cstring>
#include <xodk/profile/profile.hpp>

namespace xodk::debug::output {

// The most text one DbgPrint passes on whole: OXOS's formats into a 256-byte line, a stock kernel's into more.
constexpr size_t KERNEL_PIECE_BYTES = 255;

void PrintArguments(const char *format, va_list arguments)
{
    char line[LINE_BYTES];
    RtlVsnprintf(line, sizeof(line), format, arguments);
    xodk::profile::detail::WriteLog(line, std::strlen(line));
    // A longer line goes out in pieces, so none is cut off by the kernel.
    char piece[KERNEL_PIECE_BYTES + 1];
    for (const char *rest = line; *rest != '\0';) {
        size_t length = 0;
        while (length < KERNEL_PIECE_BYTES && rest[length] != '\0') {
            piece[length] = rest[length];
            length++;
        }
        piece[length] = '\0';
        DbgPrint("%s", piece);
        rest += length;
    }
}

void Print(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    PrintArguments(format, arguments);
    va_end(arguments);
}

}  // namespace xodk::debug::output
