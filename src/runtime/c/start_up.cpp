// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A title's start and end: the image's entry point (xodk_entry, named by make/toolchain.mk's link flags), the TLS
// slot index, the devices the title before left running stopped, the C and C++ initializers, main() on its own thread,
// and _exit().
//
// main runs on a thread of its own so that its stack size is the title's choice (the unwinder of C++ exceptions needs
// more than a small first thread has): a title sets it by defining xodk_main_thread_stack_size.

#include "audio/apu/hardware_stop.h"
#include "console/storage/storage_private.h"
#include "graphics/gpu/engine_stop.h"

#include "runtime/kernel/kernel.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <xodk/profile/profile.hpp>

// main is never name-mangled, so the title's C or C++ main is found under this declaration.
int main(int argumentCount, char **arguments);

// The image's TLS directory (thread_local_storage.cpp).
extern "C" const IMAGE_TLS_DIRECTORY_32 _tls_used;

// The initializer tables; the linker sorts each one's entries between its A and Z markers below.
//   .CRT$XX*  early initializers: run on the entry thread before any other thread exists, in the order of their
//             sections' names: .CRT$XXD stops the devices the title before left running (below), .CRT$XXT holds the
//             Win32 subset's own locks and clocks, which CreateThread already uses
//   .CRT$XI*  C initializers, on main's thread
using GlobalFunction = void (*)();
using CheckedFunction = int (*)();
extern "C" {
__attribute__((section(".CRT$XXA"), used)) GlobalFunction __xx_a[] = {nullptr};
__attribute__((section(".CRT$XXZ"), used)) GlobalFunction __xx_z[] = {nullptr};
__attribute__((section(".CRT$XIA"), used)) CheckedFunction __xi_a[] = {nullptr};
__attribute__((section(".CRT$XIZ"), used)) CheckedFunction __xi_z[] = {nullptr};
}

// The C++ static constructors and destructors, in the tables lld builds in MinGW mode from .ctors and .dtors: a -1
// (or a count), the functions, then a 0.
extern "C" GlobalFunction __CTOR_LIST__[];
extern "C" GlobalFunction __DTOR_LIST__[];

// The first thread's word for emulated thread-local variables (emulated_tls.cpp).
extern "C" void xodk_clear_emulated_tls_table();

// The stack main() gets, in bytes. A title overrides it by defining the same name:
//     extern "C" const unsigned long xodk_main_thread_stack_size = 1024 * 1024;
extern "C" __attribute__((weak)) const unsigned long xodk_main_thread_stack_size = 256 * 1024;

// Whether the start-up stops the devices the title before left running (StopInheritedHardware below). A title turns
// it off by defining the same name, to see the hardware as the kernel handed it over:
//     extern "C" int xodk_stop_inherited_hardware = 0;
extern "C" __attribute__((weak)) int xodk_stop_inherited_hardware = 1;

// The environment (empty: the console has none; setenv adds to it).
extern "C" {
char *xodk_empty_environment[] = {nullptr};
char **environ = xodk_empty_environment;
}

// --- Unwind tables

// libunwind's registration of an image's .eh_frame (C++ exceptions); weak, so a title without libunwind links without it.
extern "C" __attribute__((weak)) void __unw_add_dynamic_eh_frame_section(uintptr_t start);

namespace {

// The XBE header the kernel loads at the image's base: the number of sections at 0x11C, their headers' address at 0x120,
// each header 56 bytes with its virtual address at 4 and its name's address at 20 (as tools/cxbe/Xbe.h describes).
constexpr uintptr_t XBE_BASE = 0x10000;
constexpr uintptr_t XBE_SECTION_COUNT = 0x11C;
constexpr uintptr_t XBE_SECTION_HEADERS = 0x120;
constexpr uintptr_t SECTION_HEADER_SIZE = 56;
constexpr uintptr_t SECTION_ADDRESS = 4;
constexpr uintptr_t SECTION_NAME = 20;

uint32_t ReadWord(uintptr_t address)
{
    return *reinterpret_cast<const uint32_t *>(address);
}

// Hands the image's unwind tables to libunwind, which on a Windows target looks for them in PE headers an XBE does not
// keep in memory. The section's PE name is cut to 8 characters: ".eh_fram". Its zero terminator follows the tables
// (thread_local_storage.s).
void RegisterUnwindTables()
{
    if (__unw_add_dynamic_eh_frame_section == nullptr)
        return;
    uint32_t count = ReadWord(XBE_BASE + XBE_SECTION_COUNT);
    uintptr_t headers = ReadWord(XBE_BASE + XBE_SECTION_HEADERS);
    for (uint32_t index = 0; index < count; index++) {
        uintptr_t header = headers + index * SECTION_HEADER_SIZE;
        const char *name = reinterpret_cast<const char *>(ReadWord(header + SECTION_NAME));
        if (strncmp(name, ".eh_fram", 8) == 0) {
            __unw_add_dynamic_eh_frame_section(ReadWord(header + SECTION_ADDRESS));
            return;
        }
    }
}

}  // namespace

// --- The devices the title before left running

namespace {

// A quick reboot (HalReturnToFirmware) starts the next title without resetting the MCPX or the NV2A. A title that left
// that way with its audio, a video overlay or the GPU still running hands them over running: the AC97 bus masters and
// the APU keep writing into its pages, the overlay keeps scanning them out and the 3D engine keeps drawing into them,
// and those pages are free memory this title is handed next. So they stop here, on the entry thread, before the heap's
// first page and before any other thread; each driver's own start still resets its device as before.
void StopInheritedHardware()
{
    if (xodk_stop_inherited_hardware == 0)
        return;
    xodk::audio::apu::StopInheritedHardware();
    xodk::graphics::gpu::StopInheritedEngines();
}

__attribute__((section(".CRT$XXD"), used)) const GlobalFunction stopInheritedHardware = StopInheritedHardware;

}  // namespace

// --- Initializers

namespace {

// Runs the early initializers, in link order.
void RunEarlyInitializers()
{
    for (GlobalFunction *function = __xx_a; function < __xx_z; function++) {
        if (*function != nullptr)
            (*function)();
    }
}

// Runs the static destructors, in the reverse order of construction; registered with atexit.
void RunDestructors()
{
    for (GlobalFunction *function = __DTOR_LIST__ + 1; *function != nullptr; function++)
        (*function)();
}

// Runs the C initializers in link order (one that fails ends the title), then the C++ static constructors, which the
// table lists last first (as MinGW's runtime runs them).
void RunInitializers()
{
    for (CheckedFunction *function = __xi_a; function < __xi_z; function++) {
        if (*function != nullptr && (*function)() != 0)
            abort();
    }
    size_t count = reinterpret_cast<size_t>(__CTOR_LIST__[0]);
    if (count == static_cast<size_t>(-1)) {
        count = 0;
        while (__CTOR_LIST__[count + 1] != nullptr)
            count++;
    }
    for (size_t index = count; index >= 1; index--)
        __CTOR_LIST__[index]();
    atexit(RunDestructors);
}

}  // namespace

// --- main

// GCC-style code calls __main at the start of main to run the static constructors; XODK's start-up has already run
// them (RunInitializers).
extern "C" void __main()
{
    // Nothing left to do.
}

namespace {

// main's thread: D: mapped to the title's folder, the initializers (they may use thread-local variables), then main,
// then exit with its result.
DWORD WINAPI RunMain(LPVOID)
{
    xodk::profile::NameThread("main");
    xodk::console::storage::MountTitleDrive();
    RunInitializers();
    char *noArguments[] = {nullptr};
    exit(main(0, noArguments));
}

}  // namespace

// --- Entry and exit

// The entry point. It prepares the TLS index every thread uses and runs the early initializers, then starts main's
// thread and returns, which ends the kernel's first thread.
extern "C" void xodk_entry()
{
    // The kernel places a thread's TLS block below its stack; the index is the block's offset in 4-byte units, below the
    // 4-byte self-reference, for a block rounded up to 16 bytes.
    ULONG size = (_tls_used.EndAddressOfRawData - _tls_used.StartAddressOfRawData) + _tls_used.SizeOfZeroFill;
    size = ((size + 15) & ~15UL) + 4;
    *reinterpret_cast<LONG *>(_tls_used.AddressOfIndex) = static_cast<LONG>(size) / -4;

    xodk_clear_emulated_tls_table();
    RunEarlyInitializers();
    RegisterUnwindTables();

    HANDLE thread = CreateThread(nullptr, xodk_main_thread_stack_size, RunMain, nullptr, 0, nullptr);
    if (thread == nullptr)
        HalReturnToFirmware(HalQuickRebootRoutine);
    CloseHandle(thread);
}

// The end of every title (exit, abort, return from main): back to the dashboard.
extern "C" void _exit(int)
{
    HalReturnToFirmware(HalQuickRebootRoutine);
}
