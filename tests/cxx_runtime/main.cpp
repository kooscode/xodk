// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// C++ runtime test (the former hello++ sample): the C++ runtime on the console. Each check prints PASS or FAIL on
// screen and to the debug output: exceptions, RTTI, threads with a mutex and a condition variable, thread_local, C11
// condition variables with timed waits, system_clock's date, steady_clock past 12.6 s (where a 32-bit tick product
// would overflow), floating-point formatting, std::format and iostreams. The debug output ends with
// "cxx_runtime: done, N passed, M failed"; the screen then counts steady_clock's seconds.

#include <cfenv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <exception>
#include <format>
#include <iostream>
#include <mutex>
#include <xodk.hpp>
#include <stdexcept>
#include <string>
#include <thread>
#include <threads.h>
#include <typeinfo>
#include <vector>

namespace {

int passes = 0;
int failures = 0;

void Report(const char *check, bool passed, const std::string &detail = {})
{
    if (passed)
        passes++;
    else
        failures++;
    xodk::debug::screen::Print("%s %s %s\n", passed ? "PASS" : "FAIL", check, detail.c_str());
    std::printf("cxx_runtime: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail.c_str());
}

// --- Exceptions and RTTI

struct TitleError : std::runtime_error {
    explicit TitleError(int code) : std::runtime_error("title error"), code(code) {}
    int code;
};

struct Shape {
    virtual ~Shape() = default;
};

struct Circle : Shape {};

void Thrower(int depth)
{
    std::vector<std::string> onTheWay(depth, "unwound");
    if (depth == 0)
        throw TitleError(42);
    Thrower(depth - 1);
}

void CheckExceptions()
{
    try {
        Thrower(5);
        Report("exceptions", false, "nothing thrown");
    } catch (const TitleError &error) {
        Report("exceptions", error.code == 42, std::format("code {} through 5 frames", error.code));
    }

    try {
        std::string text = "short";
        static_cast<void>(text.at(100));
        Report("std::out_of_range", false);
    } catch (const std::out_of_range &) {
        Report("std::out_of_range", true);
    }

    std::exception_ptr pending = std::make_exception_ptr(TitleError(7));
    try {
        std::rethrow_exception(pending);
    } catch (const TitleError &error) {
        Report("exception_ptr", error.code == 7);
    }

    Circle circle;
    Shape &shape = circle;
    Report("dynamic_cast", dynamic_cast<Circle *>(&shape) != nullptr);
    Report("typeid", typeid(shape) == typeid(Circle), typeid(shape).name());
}

// --- Threads

thread_local int threadValue = 1;

void CheckThreads()
{
    std::mutex mutex;
    std::condition_variable ready;
    int finished = 0;
    std::vector<std::thread> workers;
    for (int index = 0; index < 4; index++) {
        workers.emplace_back([&, index] {
            threadValue = 100 + index;
            std::this_thread::sleep_for(std::chrono::milliseconds(10 * index));
            std::lock_guard lock(mutex);
            finished += threadValue == 100 + index ? 1 : 0;
            ready.notify_one();
        });
    }
    {
        std::unique_lock lock(mutex);
        bool allDone = ready.wait_for(lock, std::chrono::seconds(5), [&] {
            return finished == 4;
        });
        Report("threads and condition_variable", allDone, std::format("{} of 4", finished));
    }
    for (auto &worker : workers)
        worker.join();
    Report("thread_local", threadValue == 1);

    std::unique_lock lock(mutex);
    auto start = std::chrono::steady_clock::now();
    bool timedOut = ready.wait_for(lock, std::chrono::milliseconds(50)) == std::cv_status::timeout;
    auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    Report("timed wait", timedOut && waited >= 45 && waited < 500, std::format("{} ms", waited));
}

// --- C11 condition variables (timed waits, wakes with no waiter, wakes before a waiter runs)

// Milliseconds since start on steady_clock.
long long MillisecondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}

// The C11 deadline milliseconds from now.
timespec DeadlineIn(long milliseconds)
{
    timespec deadline;
    timespec_get(&deadline, TIME_UTC);
    deadline.tv_nsec += milliseconds * 1'000'000;
    deadline.tv_sec += deadline.tv_nsec / 1'000'000'000;
    deadline.tv_nsec %= 1'000'000'000;
    return deadline;
}

struct Waiters {
    mtx_t mutex;
    cnd_t condition;
    int woken = 0;
    bool go = false;
};

int WaitForGo(void *parameter)
{
    auto *waiters = static_cast<Waiters *>(parameter);
    mtx_lock(&waiters->mutex);
    while (!waiters->go)
        cnd_wait(&waiters->condition, &waiters->mutex);
    waiters->woken++;
    mtx_unlock(&waiters->mutex);
    return 0;
}

void CheckConditionVariables()
{
    Waiters waiters;
    mtx_init(&waiters.mutex, mtx_plain);
    cnd_init(&waiters.condition);

    // A timed wait times out at its deadline, even after a broadcast and a signal with no waiter.
    cnd_broadcast(&waiters.condition);
    cnd_signal(&waiters.condition);
    mtx_lock(&waiters.mutex);
    timespec deadline = DeadlineIn(50);
    auto start = std::chrono::steady_clock::now();
    int status = cnd_timedwait(&waiters.condition, &waiters.mutex, &deadline);
    long long waited = MillisecondsSince(start);
    mtx_unlock(&waiters.mutex);
    Report("cnd_timedwait", status == thrd_timedout && waited >= 40 && waited < 500, std::format("{} ms, status {}", waited, status));

    // Three waiters, all woken by one broadcast.
    thrd_t threads[3];
    for (thrd_t &thread : threads)
        thrd_create(&thread, WaitForGo, &waiters);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    mtx_lock(&waiters.mutex);
    waiters.go = true;
    cnd_broadcast(&waiters.condition);
    mtx_unlock(&waiters.mutex);
    for (thrd_t thread : threads)
        thrd_join(thread, nullptr);
    Report("cnd_broadcast", waiters.woken == 3, std::format("{} of 3", waiters.woken));

    cnd_destroy(&waiters.condition);
    mtx_destroy(&waiters.mutex);
}

// --- Clocks

// system_clock gives the console's date and time (a console whose clock was never set says 2001 or so).
void CheckClocks()
{
    auto today = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
    std::chrono::year_month_day date{today};
    Report("system_clock", date.year() >= std::chrono::year(2001), std::format("{}", date));
}

// --- Numbers and text

void CheckRoundingModes()
{
    std::fenv_t original;
    if (std::fegetenv(&original) != 0) {
        Report("fegetenv", false);
        return;
    }
    const int originalMode = std::fegetround();
    for (int mode : {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO}) {
        Report("rounding mode", std::fesetround(mode) == 0 && std::fegetround() == mode, std::format("mode {}", mode));
    }
    Report("fesetenv restores rounding", std::fesetenv(&original) == 0 && std::fegetround() == originalMode);
}

void CheckFormatting()
{
    std::string pi = std::to_string(3.14159);
    Report("to_string(double)", pi == "3.141590", pi);
    double parsed = std::stod("2.5e3");
    Report("stod", parsed == 2500.0, std::format("{}", parsed));
    std::string formatted = std::format("{:.3f} {:>5} {:#x}", 1.0 / 3.0, "ok", 255);
    Report("std::format", formatted == "0.333    ok 0xff", formatted);
    std::cout << "cxx_runtime: iostream works" << std::endl;
}

}  // namespace

int main()
{
    if (!xodk::graphics::video::SetMode(640, 480, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ))
        return 1;
    xodk::debug::screen::Print("C++ runtime test\n\n");

    auto started = std::chrono::steady_clock::now();
    CheckExceptions();
    CheckThreads();
    CheckConditionVariables();
    CheckClocks();
    CheckRoundingModes();
    CheckFormatting();
    xodk::debug::screen::Print("\n%d failed\n", failures);
    std::printf("cxx_runtime: done, %d passed, %d failed\n", passes, failures);

    while (true) {
        std::this_thread::sleep_for(std::chrono::seconds(5));
        auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count();
        xodk::debug::screen::Print("steady_clock: %lld s\n", static_cast<long long>(seconds));
    }
}
