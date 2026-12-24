// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The kernel header from C, beside the SDK's own C headers and the socket headers: it must compile as C17 with them
// in either order, and its calls must link.

#include <winsock2.h>
#include <xodk.h>
#include <xodk/console/kernel.h>
#include <stdarg.h>
#include <stdint.h>

unsigned long KernelHeaderTotalPagesFromC(void)
{
    MM_STATISTICS statistics = {0};
    statistics.Length = sizeof(statistics);
    if (!NT_SUCCESS(MmQueryStatistics(&statistics)))
        return 0;
    return statistics.TotalPhysicalPages;
}

unsigned short KernelHeaderNameLengthFromC(const char *name)
{
    ANSI_STRING text;
    RtlInitAnsiString(&text, name);
    return text.Length;
}
