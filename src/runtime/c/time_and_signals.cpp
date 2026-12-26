// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The clocks and signals picolibc leaves to the platform: gettimeofday (behind time()), clock_gettime, times (behind
// clock()), nanosleep and usleep, and signal/raise. There are no asynchronous signals on the console: raise runs the handler a
// title installed, or ends the title for the signals whose default is to terminate.

#include <errno.h>
#include "runtime/kernel/kernel.h"
#include <signal.h>
#include <stdlib.h>
#include <sys/time.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>
#include <xodk/profile/profile.hpp>

namespace {

// The kernel's clock counts 100 ns units since 1601-01-01; the C clocks count from 1970-01-01.
constexpr long long KERNEL_TICKS_PER_SECOND = 10'000'000;
constexpr long long KERNEL_TICKS_TO_1970 = 116'444'736'000'000'000LL;

long long KernelTimeNow()
{
    LARGE_INTEGER now;
    KeQuerySystemTime(&now);
    return now.QuadPart - KERNEL_TICKS_TO_1970;
}

// Nanoseconds since the console started, from the CPU's time stamp counter (KeQueryPerformanceCounter).
long long MonotonicNanoseconds()
{
    unsigned long long counter = KeQueryPerformanceCounter();
    unsigned long long frequency = KeQueryPerformanceFrequency();
    unsigned long long seconds = counter / frequency;
    unsigned long long rest = counter % frequency;
    return static_cast<long long>(seconds * 1'000'000'000ULL + rest * 1'000'000'000ULL / frequency);
}

}  // namespace

// --- Clocks

extern "C" int gettimeofday(struct timeval *__restrict time, void *__restrict)
{
    long long now = KernelTimeNow();
    time->tv_sec = static_cast<time_t>(now / KERNEL_TICKS_PER_SECOND);
    time->tv_usec = static_cast<suseconds_t>((now % KERNEL_TICKS_PER_SECOND) / 10);
    return 0;
}

extern "C" int clock_gettime(clockid_t clock, struct timespec *time)
{
    if (clock == CLOCK_REALTIME) {
        long long now = KernelTimeNow();
        time->tv_sec = static_cast<time_t>(now / KERNEL_TICKS_PER_SECOND);
        time->tv_nsec = static_cast<long>((now % KERNEL_TICKS_PER_SECOND) * 100);
        return 0;
    }
    if (clock == CLOCK_MONOTONIC) {
        long long now = MonotonicNanoseconds();
        time->tv_sec = static_cast<time_t>(now / 1'000'000'000LL);
        time->tv_nsec = static_cast<long>(now % 1'000'000'000LL);
        return 0;
    }
    errno = EINVAL;
    return -1;
}

// The processor time of the title, which owns the processor: the time since start, in clock ticks.
extern "C" clock_t times(struct tms *buffer)
{
    clock_t elapsed = static_cast<clock_t>(MonotonicNanoseconds() / (1'000'000'000LL / CLOCKS_PER_SEC));
    if (buffer != nullptr) {
        buffer->tms_utime = elapsed;
        buffer->tms_stime = 0;
        buffer->tms_cutime = 0;
        buffer->tms_cstime = 0;
    }
    return elapsed;
}

extern "C" int nanosleep(const struct timespec *duration, struct timespec *remaining)
{
    if (duration->tv_nsec < 0 || duration->tv_nsec >= 1'000'000'000L || duration->tv_sec < 0) {
        errno = EINVAL;
        return -1;
    }
    // A negative interval is relative, in 100 ns units.
    LARGE_INTEGER interval;
    interval.QuadPart = -(static_cast<long long>(duration->tv_sec) * KERNEL_TICKS_PER_SECOND + (duration->tv_nsec + 99) / 100);
    if (duration->tv_sec == 0 && duration->tv_nsec == 0)
        KeDelayExecutionThread(UserMode, FALSE, &interval);
    else {
        xodk::profile::BlockScope block(xodk::profile::BlockKind::SLEEP, nullptr);
        KeDelayExecutionThread(UserMode, FALSE, &interval);
    }
    if (remaining != nullptr) {
        remaining->tv_sec = 0;
        remaining->tv_nsec = 0;
    }
    return 0;
}

// usleep (POSIX.1-2001, withdrawn in 2008 but common in ports): nanosleep in microseconds.
extern "C" int usleep(useconds_t microseconds)
{
    struct timespec duration;
    duration.tv_sec = static_cast<time_t>(microseconds / 1'000'000);
    duration.tv_nsec = static_cast<long>(microseconds % 1'000'000) * 1000;
    return nanosleep(&duration, nullptr);
}

// --- Signals

namespace {

// The handler set for each signal; SIG_DFL until a title sets one.
_sig_func_ptr signalHandlers[_NSIG];

}  // namespace

extern "C" _sig_func_ptr signal(int number, _sig_func_ptr handler)
{
    if (number <= 0 || number >= _NSIG || number == SIGKILL || number == SIGSTOP) {
        errno = EINVAL;
        return SIG_ERR;
    }
    _sig_func_ptr previous = signalHandlers[number] != nullptr ? signalHandlers[number] : SIG_DFL;
    signalHandlers[number] = handler;
    return previous;
}

extern "C" int raise(int number)
{
    if (number <= 0 || number >= _NSIG) {
        errno = EINVAL;
        return -1;
    }
    _sig_func_ptr handler = signalHandlers[number] != nullptr ? signalHandlers[number] : SIG_DFL;
    if (handler == SIG_IGN)
        return 0;
    if (handler == SIG_DFL) {
        // The default action of every signal a title can raise ends it, apart from these.
        if (number == SIGCHLD || number == SIGURG || number == SIGWINCH || number == SIGCONT)
            return 0;
        _exit(128 + number);
    }
    signalHandlers[number] = SIG_DFL;
    handler(number);
    return 0;
}
