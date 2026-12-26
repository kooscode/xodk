// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2019-2020 Stefan Schmidt
// SPDX-FileCopyrightText: 2020 Jannik Vogel
// SPDX-FileCopyrightText: 2022 Ryan Wendland
// SPDX-FileCopyrightText: 2026 XODK contributors

// Synchronization: critical sections (the kernel's), slim reader/writer locks, one-time initialization, condition
// variables, sleeping and waiting, and the kernel's semaphores, mutants and events under their Win32 names.
//
// A slim reader/writer lock is one word: bit 30 is the writers' lock (held by a writer, or by the readers as a group),
// bit 31 guards the reader count in bits 0-29. A one-time initialization keeps its state in the low two bits of its
// pointer and the context in the rest. A condition variable is a wait queue (system/win32/wait_queue.h).

#include "runtime/win32/wait_queue.h"
#include "runtime/win32/win32.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include "runtime/kernel/kernel.h"
#include <windows.h>
#include <xodk/profile/profile.hpp>

using xodk::runtime::win32::SetLastErrorFromStatus;

namespace {

// --- Slim reader/writer locks

constexpr DWORD_PTR SRW_WRITER_LOCK = 0x40000000;
constexpr DWORD_PTR SRW_READER_GUARD = 0x80000000;
constexpr DWORD_PTR SRW_READER_COUNT = ~(SRW_WRITER_LOCK | SRW_READER_GUARD);

// Sets mask's bit in lock if it is clear; whether it did.
bool TrySetBit(DWORD_PTR *lock, DWORD_PTR mask)
{
    DWORD_PTR clear = *lock & ~mask;
    return __sync_bool_compare_and_swap(lock, clear, clear | mask);
}

void SetBitWaiting(DWORD_PTR *lock, DWORD_PTR mask)
{
    while (!TrySetBit(lock, mask))
        SwitchToThread();
}

void ClearBit(DWORD_PTR *lock, DWORD_PTR mask)
{
    __sync_fetch_and_and(lock, ~mask);
}

// --- One-time initialization

constexpr uintptr_t INIT_ONCE_STATE = (uintptr_t{1} << INIT_ONCE_CTX_RESERVED_BITS) - 1;
constexpr uintptr_t INIT_ONCE_UNINITIALIZED = 0;
constexpr uintptr_t INIT_ONCE_IN_PROGRESS = 1;
constexpr uintptr_t INIT_ONCE_ASYNC_IN_PROGRESS = 2;
constexpr uintptr_t INIT_ONCE_DONE = 3;

uintptr_t BitsOf(const void *pointer)
{
    return reinterpret_cast<uintptr_t>(pointer);
}

PVOID PointerOf(uintptr_t bits)
{
    return reinterpret_cast<PVOID>(bits);
}

// --- Condition variables

using xodk::runtime::win32::WaitQueue;

static_assert(sizeof(CONDITION_VARIABLE) == sizeof(WaitQueue));
static_assert(offsetof(CONDITION_VARIABLE, firstWaiter) == offsetof(WaitQueue, first));
static_assert(offsetof(CONDITION_VARIABLE, lastWaiter) == offsetof(WaitQueue, last));

WaitQueue *QueueOf(PCONDITION_VARIABLE condition)
{
    return reinterpret_cast<WaitQueue *>(condition);
}

// --- Waiting

// A wait of milliseconds as the kernel's relative time (negative, in 100 ns units) in duration, and the timeout to pass
// the kernel: &duration, or null for INFINITE.
PLARGE_INTEGER TimeoutOf(DWORD milliseconds, LARGE_INTEGER &duration)
{
    if (milliseconds == INFINITE)
        return nullptr;
    duration.QuadPart = static_cast<LONGLONG>(milliseconds) * -10000;
    return &duration;
}

// Sleeps on condition, letting go of the caller's lock with release and taking it back with reacquire. A timeout is
// FALSE with the last error ERROR_TIMEOUT, as on Windows.
BOOL SleepOnCondition(PCONDITION_VARIABLE condition, DWORD milliseconds, void (*release)(void *), void (*reacquire)(void *), void *lock)
{
    LARGE_INTEGER duration;
    if (xodk::runtime::win32::WaitInQueue(QueueOf(condition), TimeoutOf(milliseconds, duration), release, reacquire, lock))
        return TRUE;
    SetLastError(ERROR_TIMEOUT);
    return FALSE;
}

void LeaveSection(void *section)
{
    LeaveCriticalSection(static_cast<LPCRITICAL_SECTION>(section));
}

void EnterSection(void *section)
{
    EnterCriticalSection(static_cast<LPCRITICAL_SECTION>(section));
}

void ReleaseShared(void *lock)
{
    ReleaseSRWLockShared(static_cast<PSRWLOCK>(lock));
}

void AcquireShared(void *lock)
{
    AcquireSRWLockShared(static_cast<PSRWLOCK>(lock));
}

void ReleaseExclusive(void *lock)
{
    ReleaseSRWLockExclusive(static_cast<PSRWLOCK>(lock));
}

void AcquireExclusive(void *lock)
{
    AcquireSRWLockExclusive(static_cast<PSRWLOCK>(lock));
}

// A wait's result as Win32 returns it: the kernel's status (WAIT_OBJECT_0 + n, WAIT_TIMEOUT, ...), or WAIT_FAILED with
// the last error set. An alerted wait is repeated.
template <typename Wait>
DWORD WaitRepeatingAlerts(Wait wait)
{
    for (;;) {
        NTSTATUS status = wait();
        if (status == STATUS_ALERTED)
            continue;
        if (!NT_SUCCESS(status)) {
            SetLastErrorFromStatus(status);
            return WAIT_FAILED;
        }
        return static_cast<DWORD>(status);
    }
}

// --- Kernel objects

// TRUE, or FALSE with the last error set.
BOOL ResultOf(NTSTATUS status)
{
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return FALSE;
    }
    return TRUE;
}

// The attributes of a named object (in the Win32 named objects directory, opened if it exists), or null for an
// unnamed one.
POBJECT_ATTRIBUTES AttributesOfName(LPCSTR name, ANSI_STRING &nameString, OBJECT_ATTRIBUTES &attributes)
{
    if (name == nullptr)
        return nullptr;
    RtlInitAnsiString(&nameString, name);
    InitializeObjectAttributes(&attributes, &nameString, OBJ_OPENIF, ObWin32NamedObjectsDirectory(), nullptr);
    return &attributes;
}

// The handle a create call made, with the last error ERROR_ALREADY_EXISTS when it opened an existing named object; null
// with the last error set when it failed.
HANDLE CreatedHandle(NTSTATUS status, HANDLE handle)
{
    if (!NT_SUCCESS(status)) {
        SetLastErrorFromStatus(status);
        return nullptr;
    }
    SetLastError(status == STATUS_OBJECT_NAME_EXISTS ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
    return handle;
}

}  // namespace

// --- Critical sections

extern "C" VOID InitializeCriticalSection(LPCRITICAL_SECTION section)
{
    RtlInitializeCriticalSection(section);
}

// The spin count does nothing on a single processor, as on Windows.
extern "C" BOOL InitializeCriticalSectionAndSpinCount(LPCRITICAL_SECTION section, DWORD)
{
    InitializeCriticalSection(section);
    return TRUE;
}

extern "C" VOID DeleteCriticalSection(LPCRITICAL_SECTION section)
{
    RtlDeleteCriticalSection(section);
}

extern "C" VOID EnterCriticalSection(LPCRITICAL_SECTION section)
{
    // Only a contended enter (the fast try fails) is a block worth recording, with a stack copy.
    if (RtlTryEnterCriticalSection(section) != FALSE)
        return;
    xodk::profile::BlockScope block(xodk::profile::BlockKind::CRITICAL_SECTION, section);
    RtlEnterCriticalSection(section);
}

extern "C" BOOL TryEnterCriticalSection(LPCRITICAL_SECTION section)
{
    return RtlTryEnterCriticalSection(section);
}

extern "C" VOID LeaveCriticalSection(LPCRITICAL_SECTION section)
{
    RtlLeaveCriticalSection(section);
}

// --- Slim reader/writer locks

extern "C" void InitializeSRWLock(PSRWLOCK lock)
{
    __atomic_store_n(&lock->Ptr, 0, __ATOMIC_RELEASE);
}

extern "C" void AcquireSRWLockExclusive(PSRWLOCK lock)
{
    SetBitWaiting(&lock->Ptr, SRW_WRITER_LOCK);
}

extern "C" BOOLEAN TryAcquireSRWLockExclusive(PSRWLOCK lock)
{
    return TrySetBit(&lock->Ptr, SRW_WRITER_LOCK) ? TRUE : FALSE;
}

extern "C" void ReleaseSRWLockExclusive(PSRWLOCK lock)
{
    ClearBit(&lock->Ptr, SRW_WRITER_LOCK);
}

// The first reader takes the writers' lock for all readers.
extern "C" void AcquireSRWLockShared(PSRWLOCK lock)
{
    SetBitWaiting(&lock->Ptr, SRW_READER_GUARD);
    DWORD_PTR previous = __atomic_fetch_add(&lock->Ptr, 1, __ATOMIC_ACQ_REL);
    if ((previous & SRW_READER_COUNT) == 0)
        AcquireSRWLockExclusive(lock);
    ClearBit(&lock->Ptr, SRW_READER_GUARD);
}

extern "C" BOOLEAN TryAcquireSRWLockShared(PSRWLOCK lock)
{
    SetBitWaiting(&lock->Ptr, SRW_READER_GUARD);
    DWORD_PTR previous = __atomic_fetch_add(&lock->Ptr, 1, __ATOMIC_ACQ_REL);
    bool acquired = true;
    if ((previous & SRW_READER_COUNT) == 0)
        acquired = TryAcquireSRWLockExclusive(lock);
    if (!acquired)
        __atomic_fetch_sub(&lock->Ptr, 1, __ATOMIC_ACQ_REL);
    ClearBit(&lock->Ptr, SRW_READER_GUARD);
    return acquired ? TRUE : FALSE;
}

// The last reader releases the writers' lock.
extern "C" void ReleaseSRWLockShared(PSRWLOCK lock)
{
    SetBitWaiting(&lock->Ptr, SRW_READER_GUARD);
    DWORD_PTR previous = __atomic_fetch_sub(&lock->Ptr, 1, __ATOMIC_ACQ_REL);
    assert((previous & SRW_READER_COUNT) != 0);
    if ((previous & SRW_READER_COUNT) == 1)
        ReleaseSRWLockExclusive(lock);
    ClearBit(&lock->Ptr, SRW_READER_GUARD);
}

// --- One-time initialization

extern "C" BOOL InitOnceBeginInitialize(LPINIT_ONCE initOnce, DWORD flags, PBOOL pending, LPVOID *context)
{
    assert(pending != nullptr);
    bool asynchronous = (flags & INIT_ONCE_ASYNC) != 0;
    if ((flags & INIT_ONCE_CHECK_ONLY) != 0) {
        if (asynchronous) {
            *pending = FALSE;
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        uintptr_t value = BitsOf(initOnce->Ptr);
        if ((value & INIT_ONCE_STATE) != INIT_ONCE_DONE) {
            *pending = TRUE;
            SetLastError(ERROR_GEN_FAILURE);
            return FALSE;
        }
        if (context != nullptr)
            *context = PointerOf(value & ~INIT_ONCE_STATE);
        *pending = FALSE;
        return TRUE;
    }

    for (;;) {
        uintptr_t value = BitsOf(__atomic_load_n(&initOnce->Ptr, __ATOMIC_ACQUIRE));
        switch (value & INIT_ONCE_STATE) {
        case INIT_ONCE_UNINITIALIZED: {
            uintptr_t started = asynchronous ? INIT_ONCE_ASYNC_IN_PROGRESS : INIT_ONCE_IN_PROGRESS;
            if (__sync_bool_compare_and_swap(&initOnce->Ptr, PointerOf(INIT_ONCE_UNINITIALIZED), PointerOf(started))) {
                *pending = TRUE;
                return TRUE;
            }
            break;
        }
        case INIT_ONCE_IN_PROGRESS:
            if (asynchronous) {
                SetLastError(ERROR_INVALID_PARAMETER);
                *pending = TRUE;
                return FALSE;
            }
            SwitchToThread();
            break;
        case INIT_ONCE_ASYNC_IN_PROGRESS:
            *pending = TRUE;
            if (!asynchronous) {
                SetLastError(ERROR_INVALID_PARAMETER);
                return FALSE;
            }
            return TRUE;
        default:
            if (context != nullptr)
                *context = PointerOf(value & ~INIT_ONCE_STATE);
            *pending = FALSE;
            return TRUE;
        }
    }
}

extern "C" BOOL InitOnceComplete(LPINIT_ONCE initOnce, DWORD flags, LPVOID context)
{
    if ((BitsOf(context) & INIT_ONCE_STATE) != INIT_ONCE_UNINITIALIZED) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    bool asynchronous = (flags & INIT_ONCE_ASYNC) != 0;
    PVOID finalValue = nullptr;
    if ((flags & INIT_ONCE_INIT_FAILED) != 0) {
        if (context != nullptr || asynchronous) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
    } else {
        finalValue = PointerOf(BitsOf(context) | INIT_ONCE_DONE);
    }

    for (;;) {
        PVOID current = initOnce->Ptr;
        switch (BitsOf(current) & INIT_ONCE_STATE) {
        case INIT_ONCE_IN_PROGRESS:
            // The threads waiting in InitOnceBeginInitialize see the new state and go on.
            if (__sync_val_compare_and_swap(&initOnce->Ptr, current, finalValue) == current)
                return TRUE;
            break;
        case INIT_ONCE_ASYNC_IN_PROGRESS:
            if (!asynchronous) {
                SetLastError(ERROR_INVALID_PARAMETER);
                return FALSE;
            }
            if (__sync_val_compare_and_swap(&initOnce->Ptr, current, finalValue) == current)
                return TRUE;
            break;
        default:
            SetLastError(ERROR_GEN_FAILURE);
            return FALSE;
        }
    }
}

extern "C" BOOL InitOnceExecuteOnce(PINIT_ONCE initOnce, PINIT_ONCE_FN initialize, PVOID parameter, LPVOID *context)
{
    if ((BitsOf(context) & INIT_ONCE_STATE) != INIT_ONCE_UNINITIALIZED) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    BOOL pending;
    BOOL result = InitOnceBeginInitialize(initOnce, 0, &pending, context);
    if (!pending)
        return result;
    if (initialize(initOnce, parameter, context))
        return InitOnceComplete(initOnce, 0, context != nullptr ? *context : nullptr);
    [[maybe_unused]] BOOL reset = InitOnceComplete(initOnce, INIT_ONCE_INIT_FAILED, nullptr);
    assert(reset);
    return FALSE;
}

// --- Condition variables

extern "C" VOID InitializeConditionVariable(PCONDITION_VARIABLE condition)
{
    *condition = CONDITION_VARIABLE_INIT;
}

extern "C" BOOL SleepConditionVariableCS(PCONDITION_VARIABLE condition, PCRITICAL_SECTION section, DWORD milliseconds)
{
    return SleepOnCondition(condition, milliseconds, LeaveSection, EnterSection, section);
}

extern "C" BOOL SleepConditionVariableSRW(PCONDITION_VARIABLE condition, PSRWLOCK lock, DWORD milliseconds, ULONG flags)
{
    if (flags == CONDITION_VARIABLE_LOCKMODE_SHARED)
        return SleepOnCondition(condition, milliseconds, ReleaseShared, AcquireShared, lock);
    return SleepOnCondition(condition, milliseconds, ReleaseExclusive, AcquireExclusive, lock);
}

extern "C" VOID WakeConditionVariable(PCONDITION_VARIABLE condition)
{
    xodk::runtime::win32::WakeFirst(QueueOf(condition));
}

extern "C" VOID WakeAllConditionVariable(PCONDITION_VARIABLE condition)
{
    xodk::runtime::win32::WakeAll(QueueOf(condition));
}

// Not in Windows; a condition variable owns nothing, so there is nothing to free.
extern "C" VOID UninitializeConditionVariable(PCONDITION_VARIABLE)
{
    // Nothing to release.
}

// --- Sleeping and waiting

// Returns WAIT_IO_COMPLETION when an alertable sleep ran an APC, 0 otherwise; a sleep woken by an alert goes on. An
// INFINITE sleep is the longest relative time the kernel takes.
extern "C" DWORD SleepEx(DWORD milliseconds, BOOL alertable)
{
    LARGE_INTEGER duration;
    if (milliseconds == INFINITE)
        duration.QuadPart = INT64_MIN;
    else
        duration.QuadPart = static_cast<LONGLONG>(milliseconds) * -10000;
    auto wait = [&]() -> DWORD {
        for (;;) {
            NTSTATUS status = KeDelayExecutionThread(UserMode, alertable, &duration);
            if (status != STATUS_ALERTED)
                return status == STATUS_USER_APC ? WAIT_IO_COMPLETION : 0;
        }
    };
    if (milliseconds == 0)
        return wait();
    xodk::profile::BlockScope block(xodk::profile::BlockKind::SLEEP, nullptr);
    return wait();
}

extern "C" VOID Sleep(DWORD milliseconds)
{
    SleepEx(milliseconds, FALSE);
}

extern "C" DWORD WaitForSingleObjectEx(HANDLE object, DWORD milliseconds, BOOL alertable)
{
    LARGE_INTEGER duration;
    PLARGE_INTEGER timeout = TimeoutOf(milliseconds, duration);
    auto wait = [&]() {
        return WaitRepeatingAlerts([&] {
            return NtWaitForSingleObjectEx(object, UserMode, alertable, timeout);
        });
    };
    if (milliseconds == 0)
        return wait();
    xodk::profile::BlockScope block(xodk::profile::BlockKind::EVENT, object);
    return wait();
}

extern "C" DWORD WaitForSingleObject(HANDLE object, DWORD milliseconds)
{
    return WaitForSingleObjectEx(object, milliseconds, FALSE);
}

extern "C" DWORD WaitForMultipleObjectsEx(DWORD count, const HANDLE *objects, BOOL waitAll, DWORD milliseconds, BOOL alertable)
{
    LARGE_INTEGER duration;
    PLARGE_INTEGER timeout = TimeoutOf(milliseconds, duration);
    WAIT_TYPE waitType = waitAll ? WaitAll : WaitAny;
    auto wait = [&]() {
        return WaitRepeatingAlerts([&] {
            return NtWaitForMultipleObjectsEx(count, objects, waitType, UserMode, alertable, timeout);
        });
    };
    if (milliseconds == 0)
        return wait();
    const void *object = count == 1 && objects != nullptr ? static_cast<const void *>(objects[0]) : nullptr;
    xodk::profile::BlockScope block(xodk::profile::BlockKind::EVENT, object);
    return wait();
}

extern "C" DWORD WaitForMultipleObjects(DWORD count, const HANDLE *objects, BOOL waitAll, DWORD milliseconds)
{
    return WaitForMultipleObjectsEx(count, objects, waitAll, milliseconds, FALSE);
}

// --- Semaphores, mutexes and events

extern "C" HANDLE CreateSemaphore(LPSECURITY_ATTRIBUTES, LONG initialCount, LONG maximumCount, LPCSTR name)
{
    ANSI_STRING nameString;
    OBJECT_ATTRIBUTES attributes;
    HANDLE handle = nullptr;
    NTSTATUS status = NtCreateSemaphore(&handle, AttributesOfName(name, nameString, attributes), initialCount, maximumCount);
    return CreatedHandle(status, handle);
}

extern "C" BOOL ReleaseSemaphore(HANDLE semaphore, LONG releaseCount, LPLONG previousCount)
{
    return ResultOf(NtReleaseSemaphore(semaphore, releaseCount, previousCount));
}

extern "C" HANDLE CreateMutexA(LPSECURITY_ATTRIBUTES, BOOL initialOwner, LPCSTR name)
{
    ANSI_STRING nameString;
    OBJECT_ATTRIBUTES attributes;
    HANDLE handle = nullptr;
    NTSTATUS status = NtCreateMutant(&handle, AttributesOfName(name, nameString, attributes), initialOwner);
    return CreatedHandle(status, handle);
}

extern "C" BOOL ReleaseMutex(HANDLE mutex)
{
    return ResultOf(NtReleaseMutant(mutex, nullptr));
}

extern "C" HANDLE CreateEventA(LPSECURITY_ATTRIBUTES, BOOL manualReset, BOOL initialState, LPCSTR name)
{
    ANSI_STRING nameString;
    OBJECT_ATTRIBUTES attributes;
    HANDLE handle = nullptr;
    EVENT_TYPE type = manualReset ? NotificationEvent : SynchronizationEvent;
    NTSTATUS status = NtCreateEvent(&handle, AttributesOfName(name, nameString, attributes), type, initialState);
    return CreatedHandle(status, handle);
}

extern "C" BOOL SetEvent(HANDLE event)
{
    return ResultOf(NtSetEvent(event, nullptr));
}

extern "C" BOOL ResetEvent(HANDLE event)
{
    return ResultOf(NtClearEvent(event));
}

extern "C" BOOL PulseEvent(HANDLE event)
{
    return ResultOf(NtPulseEvent(event, nullptr));
}
