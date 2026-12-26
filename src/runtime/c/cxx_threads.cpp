// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// libc++'s threading functions (make/libcxx/__external_threading declares them): mutexes and condition variables on
// the Win32 subset's wait queue (system/win32/wait_queue.h), threads on its CreateThread, thread-local keys on its
// fiber-local storage. A mutex hands itself to the first waiter when it is unlocked.

#include "runtime/win32/wait_queue.h"
#include <xodk/profile/profile.hpp>

#include <__external_threading>
#include <chrono>
#include "runtime/kernel/kernel.h"
#include <windows.h>

_LIBCPP_BEGIN_NAMESPACE_STD

// --- The wait queue (system/win32/wait_queue.h)

namespace {

using xodk::runtime::win32::Dequeue;
using xodk::runtime::win32::Enqueue;
using xodk::runtime::win32::LockQueue;
using xodk::runtime::win32::UnlockQueue;
using xodk::runtime::win32::WaitBlock;
using xodk::runtime::win32::WaitFor;
using xodk::runtime::win32::WaitQueue;

static_assert(sizeof(WaitQueue) == sizeof(__libcpp_condvar_t));

}  // namespace

// --- Mutexes

namespace {

// A mutex: 0 free, 1 held; its waiters queue behind it.
struct Mutex {
    LONG held;
    WaitQueue queue;
};
static_assert(sizeof(Mutex) == sizeof(__libcpp_mutex_t));

Mutex *MutexOf(__libcpp_mutex_t *mutex)
{
    return reinterpret_cast<Mutex *>(mutex);
}

}  // namespace

int __libcpp_mutex_lock(__libcpp_mutex_t *mutex)
{
    Mutex *self = MutexOf(mutex);
    LONG free = 0;
    if (__atomic_compare_exchange_n(&self->held, &free, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return 0;
    LockQueue(&self->queue);
    if (self->held == 0) {
        self->held = 1;
        UnlockQueue(&self->queue);
        return 0;
    }
    WaitBlock block;
    Enqueue(&self->queue, &block);
    UnlockQueue(&self->queue);
    // The unlocking thread hands the mutex over: held stays 1 and this thread owns it when the event comes.
    WaitFor(&block, nullptr);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return 0;
}

bool __libcpp_mutex_trylock(__libcpp_mutex_t *mutex)
{
    LONG free = 0;
    return __atomic_compare_exchange_n(&MutexOf(mutex)->held, &free, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

int __libcpp_mutex_unlock(__libcpp_mutex_t *mutex)
{
    Mutex *self = MutexOf(mutex);
    LockQueue(&self->queue);
    WaitBlock *next = Dequeue(&self->queue);
    if (next == nullptr)
        __atomic_store_n(&self->held, 0, __ATOMIC_RELEASE);
    UnlockQueue(&self->queue);
    if (next != nullptr)
        KeSetEvent(&next->event, 0, FALSE);
    return 0;
}

int __libcpp_mutex_destroy(__libcpp_mutex_t *)
{
    // Nothing to release: the mutex owns no kernel object.
    return 0;
}

// --- Recursive mutexes

namespace {

struct RecursiveMutex {
    __libcpp_mutex_t mutex;
    DWORD owner;
    ULONG depth;
};
static_assert(sizeof(RecursiveMutex) == sizeof(__libcpp_recursive_mutex_t));

RecursiveMutex *RecursiveMutexOf(__libcpp_recursive_mutex_t *mutex)
{
    return reinterpret_cast<RecursiveMutex *>(mutex);
}

}  // namespace

int __libcpp_recursive_mutex_init(__libcpp_recursive_mutex_t *mutex)
{
    *mutex = {};
    return 0;
}

int __libcpp_recursive_mutex_lock(__libcpp_recursive_mutex_t *mutex)
{
    RecursiveMutex *self = RecursiveMutexOf(mutex);
    DWORD current = GetCurrentThreadId();
    if (__atomic_load_n(&self->owner, __ATOMIC_RELAXED) == current) {
        self->depth++;
        return 0;
    }
    __libcpp_mutex_lock(&self->mutex);
    __atomic_store_n(&self->owner, current, __ATOMIC_RELAXED);
    self->depth = 1;
    return 0;
}

bool __libcpp_recursive_mutex_trylock(__libcpp_recursive_mutex_t *mutex)
{
    RecursiveMutex *self = RecursiveMutexOf(mutex);
    DWORD current = GetCurrentThreadId();
    if (__atomic_load_n(&self->owner, __ATOMIC_RELAXED) == current) {
        self->depth++;
        return true;
    }
    if (!__libcpp_mutex_trylock(&self->mutex))
        return false;
    __atomic_store_n(&self->owner, current, __ATOMIC_RELAXED);
    self->depth = 1;
    return true;
}

int __libcpp_recursive_mutex_unlock(__libcpp_recursive_mutex_t *mutex)
{
    RecursiveMutex *self = RecursiveMutexOf(mutex);
    if (--self->depth != 0)
        return 0;
    __atomic_store_n(&self->owner, 0, __ATOMIC_RELAXED);
    return __libcpp_mutex_unlock(&self->mutex);
}

int __libcpp_recursive_mutex_destroy(__libcpp_recursive_mutex_t *)
{
    // Nothing to release: the mutex owns no kernel object.
    return 0;
}

// --- Condition variables

namespace {

WaitQueue *QueueOf(__libcpp_condvar_t *condition)
{
    return reinterpret_cast<WaitQueue *>(condition);
}

void UnlockMutex(void *mutex)
{
    __libcpp_mutex_unlock(static_cast<__libcpp_mutex_t *>(mutex));
}

void LockMutex(void *mutex)
{
    __libcpp_mutex_lock(static_cast<__libcpp_mutex_t *>(mutex));
}

// Waits on condition with mutex held (timeout null: no limit). Returns whether a signal woke it.
bool WaitOnCondition(__libcpp_condvar_t *condition, __libcpp_mutex_t *mutex, PLARGE_INTEGER timeout)
{
    return xodk::runtime::win32::WaitInQueue(QueueOf(condition), timeout, UnlockMutex, LockMutex, mutex);
}

}  // namespace

int __libcpp_condvar_signal(__libcpp_condvar_t *condition)
{
    xodk::runtime::win32::WakeFirst(QueueOf(condition));
    return 0;
}

int __libcpp_condvar_broadcast(__libcpp_condvar_t *condition)
{
    xodk::runtime::win32::WakeAll(QueueOf(condition));
    return 0;
}

int __libcpp_condvar_wait(__libcpp_condvar_t *condition, __libcpp_mutex_t *mutex)
{
    WaitOnCondition(condition, mutex, nullptr);
    return 0;
}

// Waits until the TIME_UTC deadline at the latest. Returns ETIMEDOUT when it passed without a signal.
int __libcpp_condvar_timedwait(__libcpp_condvar_t *condition, __libcpp_mutex_t *mutex, __libcpp_timespec_t *deadline)
{
    // The kernel's clock counts 100 ns units since 1601; the deadline counts from 1970. The kernel's clock moves in 1 ms
    // ticks that are not in step with steady_clock (the processor's time stamp counter), so the wait gets one tick more:
    // it never ends before the deadline as steady_clock sees it.
    constexpr long long TICKS_TO_1970 = 116'444'736'000'000'000LL;
    constexpr long long ONE_CLOCK_TICK = 10'000;
    LARGE_INTEGER timeout;
    timeout.QuadPart = TICKS_TO_1970 + static_cast<long long>(deadline->tv_sec) * 10'000'000 + deadline->tv_nsec / 100 + ONE_CLOCK_TICK;
    return WaitOnCondition(condition, mutex, &timeout) ? 0 : ETIMEDOUT;
}

int __libcpp_condvar_destroy(__libcpp_condvar_t *)
{
    // Nothing to release: waiters' blocks live on their own stacks.
    return 0;
}

// --- Once

int __libcpp_execute_once(__libcpp_exec_once_flag *flag, void (*routine)())
{
    constexpr long NOT_RUN = 0;
    constexpr long RUNNING = 1;
    constexpr long DONE = 2;
    if (__atomic_load_n(flag, __ATOMIC_ACQUIRE) == DONE)
        return 0;
    long expected = NOT_RUN;
    if (__atomic_compare_exchange_n(flag, &expected, RUNNING, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        routine();
        __atomic_store_n(flag, DONE, __ATOMIC_RELEASE);
        return 0;
    }
    while (__atomic_load_n(flag, __ATOMIC_ACQUIRE) != DONE) {
        // Another thread runs the routine; let it.
        Sleep(1);
    }
    return 0;
}

// --- Threads

namespace {

struct ThreadStart {
    void *(*function)(void *);
    void *argument;
};

DWORD WINAPI StartThread(LPVOID parameter)
{
    ThreadStart start = *static_cast<ThreadStart *>(parameter);
    delete static_cast<ThreadStart *>(parameter);
    start.function(start.argument);
    return 0;
}

}  // namespace

bool __libcpp_thread_id_equal(__libcpp_thread_id first, __libcpp_thread_id second)
{
    return first == second;
}

bool __libcpp_thread_id_less(__libcpp_thread_id first, __libcpp_thread_id second)
{
    return first < second;
}

bool __libcpp_thread_isnull(const __libcpp_thread_t *thread)
{
    return *thread == nullptr;
}

int __libcpp_thread_create(__libcpp_thread_t *thread, void *(*function)(void *), void *argument)
{
    auto *start = new ThreadStart{function, argument};
    *thread = CreateThread(nullptr, 0, StartThread, start, 0, nullptr);
    if (*thread == nullptr) {
        delete start;
        return static_cast<int>(GetLastError());
    }
    return 0;
}

__libcpp_thread_id __libcpp_thread_get_current_id()
{
    return GetCurrentThreadId();
}

__libcpp_thread_id __libcpp_thread_get_id(const __libcpp_thread_t *thread)
{
    return GetThreadId(*thread);
}

int __libcpp_thread_join(__libcpp_thread_t *thread)
{
    if (WaitForSingleObject(*thread, INFINITE) == WAIT_FAILED)
        return static_cast<int>(GetLastError());
    if (!CloseHandle(*thread))
        return static_cast<int>(GetLastError());
    return 0;
}

int __libcpp_thread_detach(__libcpp_thread_t *thread)
{
    if (!CloseHandle(*thread))
        return static_cast<int>(GetLastError());
    return 0;
}

void __libcpp_thread_yield()
{
    SwitchToThread();
}

void __libcpp_thread_sleep_for(const chrono::nanoseconds &duration)
{
    // A negative interval is relative, in 100 ns units; at least one unit, so a short sleep still yields.
    long long ticks = (duration.count() + 99) / 100;
    LARGE_INTEGER interval;
    interval.QuadPart = -(ticks > 0 ? ticks : 1);
    xodk::profile::BlockScope block(xodk::profile::BlockKind::SLEEP, nullptr);
    KeDelayExecutionThread(UserMode, FALSE, &interval);
}

// --- Thread-local keys

namespace {

// The most keys libc++ uses at once (one for std::thread, one for thread_local destructors, a few for ports).
constexpr unsigned long KEY_COUNT = 64;

// Each key's destructor, and whether the key is taken.
void (*keyDestructors[KEY_COUNT])(void *);
bool keyTaken[KEY_COUNT];
LONG keysLock;

// The calling thread's value for each key.
thread_local void *keyValues[KEY_COUNT];

// One fiber-local slot whose callback runs the destructors of a thread's keys when it ends; a thread sets it (to any
// non-null value) the first time it sets a key.
DWORD exitSlot = FLS_OUT_OF_INDEXES;

// Runs the calling thread's key destructors, a few rounds while destructors set keys again (as POSIX does).
VOID WINAPI RunKeyDestructors(PVOID)
{
    constexpr int ROUNDS = 4;
    for (int round = 0; round < ROUNDS; round++) {
        bool ranAny = false;
        for (unsigned long key = 0; key < KEY_COUNT; key++) {
            void *value = keyValues[key];
            if (value == nullptr || keyDestructors[key] == nullptr)
                continue;
            keyValues[key] = nullptr;
            keyDestructors[key](value);
            ranAny = true;
        }
        if (!ranAny)
            return;
    }
}

void LockKeys()
{
    while (__atomic_exchange_n(&keysLock, 1, __ATOMIC_ACQUIRE) != 0) {
        // The holder only takes a key.
        NtYieldExecution();
    }
}

void UnlockKeys()
{
    __atomic_store_n(&keysLock, 0, __ATOMIC_RELEASE);
}

}  // namespace

int __libcpp_tls_create(__libcpp_tls_key *key, void (*destructor)(void *))
{
    LockKeys();
    if (exitSlot == FLS_OUT_OF_INDEXES) {
        exitSlot = FlsAlloc(RunKeyDestructors);
        if (exitSlot == FLS_OUT_OF_INDEXES) {
            UnlockKeys();
            return EAGAIN;
        }
    }
    for (unsigned long index = 0; index < KEY_COUNT; index++) {
        if (!keyTaken[index]) {
            keyTaken[index] = true;
            keyDestructors[index] = destructor;
            UnlockKeys();
            *key = index;
            return 0;
        }
    }
    UnlockKeys();
    return EAGAIN;
}

void *__libcpp_tls_get(__libcpp_tls_key key)
{
    return keyValues[key];
}

int __libcpp_tls_set(__libcpp_tls_key key, void *value)
{
    keyValues[key] = value;
    if (value != nullptr && FlsGetValue(exitSlot) == nullptr)
        FlsSetValue(exitSlot, reinterpret_cast<PVOID>(1));
    return 0;
}

_LIBCPP_END_NAMESPACE_STD
