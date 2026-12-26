// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2019-2021 Stefan Schmidt
// SPDX-FileCopyrightText: 2026 XODK contributors

// Win32 threads on the kernel's system threads: creating one with the image's thread-local storage, ending it, its exit
// code, identifier, priority, suspending and resuming, and yielding.
//
// A thread's TLS block is set up by the thread itself before its start routine runs: the kernel reserves the block below
// the thread's stack and points KTHREAD::TlsData at it; its first word points at the data after it, which the image's TLS
// template (_tls_used) fills.

#include "runtime/win32/win32.h"

#include <cassert>
#include <cerrno>
#include <cstring>
#include "runtime/kernel/kernel.h"
#include "runtime/threads/stacks.h"
#include <process.h>
#include <windows.h>

// The image's TLS directory (thread_local_storage.s).
extern "C" const IMAGE_TLS_DIRECTORY_32 _tls_used;

using namespace xodk::runtime::win32;

namespace {

// The pseudo-handle of the calling thread, as Windows returns it.
const HANDLE CURRENT_THREAD_HANDLE = reinterpret_cast<HANDLE>(-2);

// The bytes of the TLS template's initialized data.
DWORD TlsTemplateBytes()
{
    return _tls_used.EndAddressOfRawData - _tls_used.StartAddressOfRawData;
}

// The kernel calls this first on each new thread: the TLS block is filled, the thread joins fiber-local storage, then
// its start routine runs and the thread ends with the routine's result.
VOID NTAPI StartThread(PKSTART_ROUTINE startRoutine, PVOID startContext)
{
    // Before anything else uses the stack: its unused part is filled for the stack diagnostics.
    xodk::runtime::threads::AddCurrentThread();
    auto *block = static_cast<DWORD *>(KeGetCurrentThread()->TlsData);
    assert(block != nullptr);
    DWORD *data = block + 1;
    block[0] = reinterpret_cast<DWORD>(data);
    assert((reinterpret_cast<DWORD>(data) & 15) == 0);
    DWORD initializedBytes = TlsTemplateBytes();
    memcpy(data, reinterpret_cast<const void *>(_tls_used.StartAddressOfRawData), initializedBytes);
    memset(reinterpret_cast<uint8_t *>(data) + initializedBytes, 0, _tls_used.SizeOfZeroFill);

    RegisterFiberStorageThread();
    // The thread's errno and last error, which the heap's calls (mmap, munmap, dlmalloc's own failure) write while they
    // hold the heap's lock: made now, since a thread-local variable's first use allocates (src/runtime/c/emulated_tls.cpp)
    // and would wait for the lock its own thread holds.
    errno = 0;
    SetLastError(ERROR_SUCCESS);
    auto routine = reinterpret_cast<LPTHREAD_START_ROUTINE>(startRoutine);
    ExitThread(routine(startContext));
}

// The kernel thread behind handle, referenced, or null with the last error set. The caller dereferences it.
PETHREAD ReferenceThread(HANDLE handle, POBJECT_TYPE type)
{
    PETHREAD thread = nullptr;
    NTSTATUS status = ObReferenceObjectByHandle(handle, type, reinterpret_cast<PVOID *>(&thread));
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return nullptr;
    }
    return thread;
}

}  // namespace

// --- Creating and ending threads

// Security attributes do not exist on the console and are ignored. A stack size of 0 takes the image's.
extern "C" HANDLE CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T stackSize, LPTHREAD_START_ROUTINE startRoutine, LPVOID parameter, DWORD creationFlags,
                               LPDWORD threadId)
{
    if (stackSize == 0)
        stackSize = CURRENT_XBE_HEADER->SizeOfStack;
    // The template's data and zero fill, rounded up to 16 bytes, after the word that points at it.
    ULONG tlsBytes = TlsTemplateBytes() + _tls_used.SizeOfZeroFill;
    tlsBytes = ((tlsBytes + 15) & ~15u) + sizeof(DWORD);
    BOOLEAN suspended = (creationFlags & CREATE_SUSPENDED) != 0 ? TRUE : FALSE;
    HANDLE handle;
    NTSTATUS status = PsCreateSystemThreadEx(&handle, 0, stackSize, tlsBytes, reinterpret_cast<PHANDLE>(threadId),
                                             reinterpret_cast<PKSTART_ROUTINE>(startRoutine), parameter, suspended, FALSE, StartThread);
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return nullptr;
    }
    return handle;
}

extern "C" VOID ExitThread(DWORD exitCode)
{
    UnregisterFiberStorageThread();
    xodk::runtime::threads::RemoveCurrentThread();
    PsTerminateSystemThread(exitCode);
}

extern "C" uintptr_t __cdecl _beginthreadex(void *security, unsigned stackSize, _beginthreadex_proc_type startRoutine, void *argument,
                                            unsigned creationFlags, unsigned *threadId)
{
    HANDLE thread = CreateThread(static_cast<LPSECURITY_ATTRIBUTES>(security), stackSize, reinterpret_cast<LPTHREAD_START_ROUTINE>(startRoutine),
                                 argument, creationFlags, reinterpret_cast<LPDWORD>(threadId));
    if (thread == nullptr)
        errno = EINVAL;
    return reinterpret_cast<uintptr_t>(thread);
}

extern "C" void __cdecl _endthreadex(unsigned exitCode)
{
    ExitThread(exitCode);
}

// --- Thread state

extern "C" BOOL GetExitCodeThread(HANDLE handle, LPDWORD exitCode)
{
    PETHREAD thread = ReferenceThread(handle, nullptr);
    if (thread == nullptr)
        return FALSE;
    *exitCode = thread->Tcb.HasTerminated ? thread->ExitStatus : STILL_ACTIVE;
    ObfDereferenceObject(thread);
    return TRUE;
}

extern "C" HANDLE GetCurrentThread(VOID)
{
    return CURRENT_THREAD_HANDLE;
}

extern "C" DWORD GetCurrentThreadId(VOID)
{
    auto *thread = reinterpret_cast<PETHREAD>(KeGetCurrentThread());
    return reinterpret_cast<DWORD>(thread->UniqueThread);
}

extern "C" DWORD GetThreadId(HANDLE handle)
{
    PETHREAD thread = ReferenceThread(handle, nullptr);
    if (thread == nullptr)
        return 0;
    auto id = reinterpret_cast<DWORD>(thread->UniqueThread);
    ObfDereferenceObject(thread);
    return id;
}

// --- Scheduling

extern "C" BOOL SwitchToThread(VOID)
{
    return NtYieldExecution() != STATUS_NO_YIELD_PERFORMED ? TRUE : FALSE;
}

// The two extreme Win32 priorities map to half the kernel's range; the others are increments the kernel takes as they are.
extern "C" BOOL SetThreadPriority(HANDLE handle, int priority)
{
    PETHREAD thread = ReferenceThread(handle, &PsThreadObjectType);
    if (thread == nullptr)
        return FALSE;
    LONG increment = priority;
    if (priority == THREAD_PRIORITY_TIME_CRITICAL)
        increment = (HIGH_PRIORITY + 1) / 2;
    else if (priority == THREAD_PRIORITY_IDLE)
        increment = -((HIGH_PRIORITY + 1) / 2);
    KeSetBasePriorityThread(&thread->Tcb, increment);
    ObfDereferenceObject(thread);
    return TRUE;
}

extern "C" DWORD SuspendThread(HANDLE handle)
{
    ULONG previousCount;
    NTSTATUS status = NtSuspendThread(handle, &previousCount);
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return static_cast<DWORD>(-1);
    }
    return previousCount;
}

extern "C" DWORD ResumeThread(HANDLE handle)
{
    ULONG previousCount;
    NTSTATUS status = NtResumeThread(handle, &previousCount);
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return static_cast<DWORD>(-1);
    }
    return previousCount;
}
