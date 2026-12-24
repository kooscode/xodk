// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The public kernel header (<xodk/console/kernel.h>) in a title: it compiles in C++ and in C (from_c.c) beside
// xodk.hpp, the standard headers and the socket headers, its functions and data exports link, and they give what the
// SDK's own calls give. Lines: "kernel_header: PASS/FAIL check (detail)", then "kernel_header: done, N passed, M failed".

#include <xodk/console/kernel.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <sys/socket.h>
#include <xodk.hpp>

extern "C" unsigned long KernelHeaderTotalPagesFromC(void);
extern "C" unsigned short KernelHeaderNameLengthFromC(const char *name);

namespace {

int passed = 0;
int failed = 0;

void Check(bool condition, const char *check, const std::string &detail)
{
    std::printf("kernel_header: %s %s (%s)\n", condition ? "PASS" : "FAIL", check, detail.c_str());
    (condition ? passed : failed)++;
}

}  // namespace

int main()
{
    Check(XboxKrnlVersion.Build != 0, "a data export reads", std::to_string(XboxKrnlVersion.Major) + "." + std::to_string(XboxKrnlVersion.Minor) + "." +
                                                                 std::to_string(XboxKrnlVersion.Build));
    LARGE_INTEGER time;
    KeQuerySystemTime(&time);
    Check(time.QuadPart != 0, "a function export runs", std::to_string(time.QuadPart));
    size_t total = xodk::runtime::memory::GetTotalMemoryBytes();
    unsigned long pages = KernelHeaderTotalPagesFromC();
    Check(pages != 0 && static_cast<size_t>(pages) * PAGE_SIZE == total, "the header from C gives the SDK's memory size", std::to_string(pages));
    Check(KernelHeaderNameLengthFromC("\\Device\\Harddisk0") == 17, "a structure filled from C", "ANSI_STRING");
    bool keyNamed = sizeof(XboxHDKey) == 16 && sizeof(XboxEEPROMKey) == 16;
    Check(keyNamed, "the key exports have their sizes", std::to_string(sizeof(XboxHDKey)));
    std::printf("kernel_header: done, %d passed, %d failed\n", passed, failed);
    LARGE_INTEGER second;
    second.QuadPart = -10000000;
    for (;;)
        KeDelayExecutionThread(KernelMode, FALSE, &second);
}
