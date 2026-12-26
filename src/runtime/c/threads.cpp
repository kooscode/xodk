// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// C11 threads (<threads.h>) on XODK's Win32 subset: critical sections, condition variables, InitOnceExecuteOnce and
// TLS slots. Each thread has a control block (struct xodk_thread) that thrd_current returns; thrd_create's threads run
// the thread-specific storage destructors when they end.

#include <cstddef>
#include <errno.h>
#include <stdlib.h>
#include <threads.h>
#include "runtime/kernel/kernel.h"
#include <windows.h>
#include <xodk/profile/profile.hpp>

// <threads.h> holds the Win32 objects in types of the same size and layout, so it needs no Win32 header.
static_assert(sizeof(mtx_t::section) == sizeof(CRITICAL_SECTION) && alignof(decltype(mtx_t::section)) >= alignof(CRITICAL_SECTION));
static_assert(sizeof(cnd_t) == sizeof(CONDITION_VARIABLE) && offsetof(cnd_t, lastWaiter) == offsetof(CONDITION_VARIABLE, lastWaiter));
static_assert(sizeof(once_flag) == sizeof(INIT_ONCE));
static_assert(sizeof(tss_t) == sizeof(DWORD));

namespace {

CRITICAL_SECTION *SectionOf(mtx_t *mutex)
{
    return reinterpret_cast<CRITICAL_SECTION *>(&mutex->section);
}

CONDITION_VARIABLE *ConditionOf(cnd_t *condition)
{
    return reinterpret_cast<CONDITION_VARIABLE *>(condition);
}

}  // namespace

// --- Thread control blocks

// One per thread. A thread made by thrd_create frees its block when it ends detached, or thrd_join frees it.
struct xodk_thread {
    HANDLE handle;
    thrd_start_t function;
    void *argument;
    int result;
    LONG detached;
};

namespace {

// The calling thread's control block; null until thrd_current makes one for a thread thrd_create did not start.
thread_local xodk_thread *currentThread = nullptr;

// Each slot's destructor; the slots themselves are Win32 TLS indexes.
constexpr size_t SLOT_COUNT = 64;
tss_dtor_t slotDestructors[SLOT_COUNT];

// Runs the destructors of the calling thread's non-null slots, up to TSS_DTOR_ITERATIONS rounds.
void RunSlotDestructors()
{
    for (int round = 0; round < TSS_DTOR_ITERATIONS; round++) {
        bool ranAny = false;
        for (DWORD slot = 0; slot < SLOT_COUNT; slot++) {
            tss_dtor_t destructor = slotDestructors[slot];
            if (destructor == nullptr)
                continue;
            void *value = TlsGetValue(slot);
            if (value == nullptr)
                continue;
            TlsSetValue(slot, nullptr);
            destructor(value);
            ranAny = true;
        }
        if (!ranAny)
            return;
    }
}

// Ends the calling thread with result: its slot destructors run, and a detached thread frees its own block.
[[noreturn]] void EndThread(int result)
{
    xodk_thread *thread = currentThread;
    RunSlotDestructors();
    if (thread != nullptr) {
        thread->result = result;
        if (InterlockedExchange(&thread->detached, 2) == 1) {
            CloseHandle(thread->handle);
            free(thread);
        }
    }
    ExitThread(static_cast<DWORD>(result));
}

DWORD WINAPI StartThread(LPVOID parameter)
{
    auto *thread = static_cast<xodk_thread *>(parameter);
    currentThread = thread;
    EndThread(thread->function(thread->argument));
}

// Milliseconds from now until deadline (a TIME_UTC time), 0 when it has passed.
DWORD MillisecondsUntil(const struct timespec *deadline)
{
    struct timespec now;
    timespec_get(&now, TIME_UTC);
    long long milliseconds = (static_cast<long long>(deadline->tv_sec) - now.tv_sec) * 1000 + (deadline->tv_nsec - now.tv_nsec) / 1'000'000;
    if (milliseconds <= 0)
        return 0;
    if (milliseconds >= INFINITE)
        return INFINITE - 1;
    return static_cast<DWORD>(milliseconds);
}

}  // namespace

// --- Threads

extern "C" int thrd_create(thrd_t *thread, thrd_start_t function, void *argument)
{
    auto *created = static_cast<xodk_thread *>(calloc(1, sizeof(xodk_thread)));
    if (created == nullptr)
        return thrd_nomem;
    created->function = function;
    created->argument = argument;
    created->handle = CreateThread(nullptr, 0, StartThread, created, CREATE_SUSPENDED, nullptr);
    if (created->handle == nullptr) {
        free(created);
        return thrd_error;
    }
    *thread = created;
    ResumeThread(created->handle);
    return thrd_success;
}

extern "C" thrd_t thrd_current(void)
{
    if (currentThread == nullptr) {
        // A thread thrd_create did not start (main's, or one made with CreateThread): it gets a block that lives as
        // long as it does, marked detached.
        auto *thread = static_cast<xodk_thread *>(calloc(1, sizeof(xodk_thread)));
        if (thread == nullptr)
            abort();
        thread->detached = 1;
        currentThread = thread;
    }
    return currentThread;
}

extern "C" int thrd_detach(thrd_t thread)
{
    // 0 running, 1 detached, 2 ended. A thread that has already ended is freed here.
    if (InterlockedExchange(&thread->detached, 1) == 2) {
        CloseHandle(thread->handle);
        free(thread);
    }
    return thrd_success;
}

extern "C" int thrd_equal(thrd_t first, thrd_t second)
{
    return first == second;
}

extern "C" void thrd_exit(int result)
{
    EndThread(result);
}

extern "C" int thrd_join(thrd_t thread, int *result)
{
    NTSTATUS status;
    {
        xodk::profile::BlockScope block(xodk::profile::BlockKind::THREAD_JOIN, thread->handle);
        status = NtWaitForSingleObjectEx(thread->handle, UserMode, FALSE, nullptr);
    }
    if (!NT_SUCCESS(status))
        return thrd_error;
    if (result != nullptr)
        *result = thread->result;
    CloseHandle(thread->handle);
    free(thread);
    return thrd_success;
}

extern "C" int thrd_sleep(const struct timespec *duration, struct timespec *remaining)
{
    if (nanosleep(duration, remaining) == 0)
        return 0;
    return errno == EINTR ? -1 : -2;
}

extern "C" void thrd_yield(void)
{
    SwitchToThread();
}

// --- Mutexes

extern "C" int mtx_init(mtx_t *mutex, int type)
{
    InitializeCriticalSection(SectionOf(mutex));
    mutex->type = type;
    return thrd_success;
}

extern "C" void mtx_destroy(mtx_t *mutex)
{
    DeleteCriticalSection(SectionOf(mutex));
}

extern "C" int mtx_lock(mtx_t *mutex)
{
    CRITICAL_SECTION *section = SectionOf(mutex);
    if (RtlTryEnterCriticalSection(section) == FALSE) {
        xodk::profile::BlockScope block(xodk::profile::BlockKind::MUTEX, mutex);
        RtlEnterCriticalSection(section);
    }
    return thrd_success;
}

extern "C" int mtx_trylock(mtx_t *mutex)
{
    return TryEnterCriticalSection(SectionOf(mutex)) ? thrd_success : thrd_busy;
}

// Waits by trying again each millisecond until the deadline.
extern "C" int mtx_timedlock(mtx_t *__restrict mutex, const struct timespec *__restrict deadline)
{
    CRITICAL_SECTION *section = SectionOf(mutex);
    if (RtlTryEnterCriticalSection(section) != FALSE)
        return thrd_success;
    xodk::profile::BlockScope block(xodk::profile::BlockKind::MUTEX, mutex);
    LARGE_INTEGER millisecond;
    millisecond.QuadPart = -10000;
    for (;;) {
        if (MillisecondsUntil(deadline) == 0)
            return thrd_timedout;
        KeDelayExecutionThread(UserMode, FALSE, &millisecond);
        if (RtlTryEnterCriticalSection(section) != FALSE)
            return thrd_success;
    }
}

extern "C" int mtx_unlock(mtx_t *mutex)
{
    LeaveCriticalSection(SectionOf(mutex));
    return thrd_success;
}

// --- Condition variables

extern "C" int cnd_init(cnd_t *condition)
{
    InitializeConditionVariable(ConditionOf(condition));
    return thrd_success;
}

extern "C" void cnd_destroy(cnd_t *condition)
{
    UninitializeConditionVariable(ConditionOf(condition));
}

extern "C" int cnd_signal(cnd_t *condition)
{
    WakeConditionVariable(ConditionOf(condition));
    return thrd_success;
}

extern "C" int cnd_broadcast(cnd_t *condition)
{
    WakeAllConditionVariable(ConditionOf(condition));
    return thrd_success;
}

extern "C" int cnd_wait(cnd_t *condition, mtx_t *mutex)
{
    return SleepConditionVariableCS(ConditionOf(condition), SectionOf(mutex), INFINITE) ? thrd_success : thrd_error;
}

extern "C" int cnd_timedwait(cnd_t *__restrict condition, mtx_t *__restrict mutex, const struct timespec *__restrict deadline)
{
    if (SleepConditionVariableCS(ConditionOf(condition), SectionOf(mutex), MillisecondsUntil(deadline)))
        return thrd_success;
    return GetLastError() == ERROR_TIMEOUT ? thrd_timedout : thrd_error;
}

// --- Once

namespace {

BOOL CALLBACK RunOnce(PINIT_ONCE, PVOID function, PVOID *)
{
    reinterpret_cast<void (*)()>(function)();
    return TRUE;
}

}  // namespace

extern "C" void call_once(once_flag *flag, void (*function)(void))
{
    InitOnceExecuteOnce(reinterpret_cast<INIT_ONCE *>(flag), RunOnce, reinterpret_cast<PVOID>(function), nullptr);
}

// --- Thread-specific storage

extern "C" int tss_create(tss_t *key, tss_dtor_t destructor)
{
    DWORD slot = TlsAlloc();
    if (slot == TLS_OUT_OF_INDEXES || slot >= SLOT_COUNT)
        return thrd_error;
    slotDestructors[slot] = destructor;
    *key = slot;
    return thrd_success;
}

extern "C" void tss_delete(tss_t key)
{
    slotDestructors[key] = nullptr;
    TlsFree(key);
}

extern "C" void *tss_get(tss_t key)
{
    return TlsGetValue(key);
}

extern "C" int tss_set(tss_t key, void *value)
{
    return TlsSetValue(key, value) ? thrd_success : thrd_error;
}
