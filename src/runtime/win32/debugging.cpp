// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2019 Jannik Vogel
// SPDX-FileCopyrightText: 2019-2020 Stefan Schmidt
// SPDX-FileCopyrightText: 2026 XODK contributors

// Debugger support: debug output, whether a debugger is attached, and pointer checks.

#include <cstring>
#include "runtime/kernel/kernel.h"
#include <windows.h>
#include <xodk/profile/profile.hpp>

namespace {

// The kernel's debug service call for printing: int 0x2D with the service in eax and the string in ecx, followed by the
// int 3 the kernel skips when no debugger takes it.
constexpr DWORD DEBUG_SERVICE_PRINT = 1;

}  // namespace

// Whether a kernel debugger is attached is not known to a title; it is reported as absent.
extern "C" BOOL IsDebuggerPresent(VOID)
{
    return FALSE;
}

extern "C" void WINAPI OutputDebugStringA(LPCTSTR text)
{
    size_t length = strlen(text);
    xodk::profile::detail::WriteLog(text, length);
    ANSI_STRING string;
    string.Buffer = const_cast<LPSTR>(text);
    string.Length = static_cast<USHORT>(length);
    string.MaximumLength = string.Length + 1;
    __asm__ __volatile__("int $0x2D\n"
                         "int $3\n"
                         :
                         : "a"(DEBUG_SERVICE_PRINT), "c"(&string)
                         : "memory");
}

// Windows probes each page under an exception handler; on the console the range may be device memory, where a probe
// has side effects, so every range is reported as not writable.
extern "C" BOOL IsBadWritePtr(LPVOID, UINT_PTR)
{
    return TRUE;
}
