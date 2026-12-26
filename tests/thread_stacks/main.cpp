// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The thread stacks test: what <xodk/runtime/threads.hpp> says of the threads' stacks, against threads that use a
// known amount of theirs, and the state lines of <xodk/debug/output.hpp>. It also writes what it observes of the
// console's stacks, as INFO lines: where the main thread's stack, stack pointer and TLS block lie, and on which stack a
// DPC runs (queued from a thread, and from a timer while the main thread works and while it sleeps). Each check
// prints PASS or FAIL to the debug output ("thread_stacks: PASS ...") and the run ends with
// "thread_stacks: done, N passed, M failed".

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <thread>
#include <xodk.hpp>
#include <xodk/console/kernel.h>
#include <xodk/debug/output.h>
#include <xodk/runtime/threads.h>

#include "test_status.hpp"

namespace status = tests::status;
namespace threads = xodk::runtime::threads;

namespace tests::thread_stacks {

namespace {

int passed = 0;
int failed = 0;

void Check(bool good, const char *check, const char *format, ...) __attribute__((format(printf, 3, 4)));

void Check(bool good, const char *check, const char *format, ...)
{
    char detail[320];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(detail, sizeof(detail), format, arguments);
    va_end(arguments);
    if (good)
        passed++;
    else
        failed++;
    status::Report(good ? status::Verdict::PASS : status::Verdict::FAIL, "thread_stacks: %s %s (%s)\n", good ? "PASS" : "FAIL", check, detail);
}

void Info(const char *format, ...) __attribute__((format(printf, 1, 2)));

void Info(const char *format, ...)
{
    char text[384];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    status::Report(status::Verdict::INFO, "thread_stacks: INFO %s\n", text);
}

constexpr size_t WORKER_BLOCK_BYTES = 20 * 1024;

// Writes to a block of 20 KB of the calling thread's stack, a byte in every word of it, and returns a sum of them, so
// that the block is really the stack's.
__attribute__((noinline)) int UseStack()
{
    volatile uint8_t block[WORKER_BLOCK_BYTES];
    for (size_t index = 0; index < sizeof(block); index += 4)
        block[index] = static_cast<uint8_t>(index / 4 + 1);
    int sum = 0;
    for (size_t index = 0; index < sizeof(block); index += 1024)
        sum += block[index];
    return sum;
}

// XODK_THREAD_STACK_SIZE, which this title leaves as it is.
constexpr size_t THREAD_STACK_BYTES = 128 * 1024;

std::atomic<bool> isWorkerMeasured{false};
std::atomic<bool> mayWorkerEnd{false};
threads::StackUse workerBefore{};
threads::StackUse workerAfter{};
std::atomic<int> sink{0};

void RunWorker()
{
    threads::NameCurrentThread("stack worker");
    workerBefore = threads::GetCurrentStackUse();
    sink = UseStack();
    workerAfter = threads::GetCurrentStackUse();
    isWorkerMeasured = true;
    while (!mayWorkerEnd)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

void CheckStacks()
{
    status::Begin("the threads' stacks");
    threads::StackUse own = threads::GetCurrentStackUse();
    Check(own.stackBytes >= 64 * 1024 && own.usedBytes > 0 && own.usedBytes < own.stackBytes && own.isWholeLife &&
              std::string_view(own.name.data()) == "main",
          "the main thread's stack has a size, a use below it and its name", "\"%s\": %u bytes used of %u, %s", own.name.data(),
          static_cast<unsigned>(own.usedBytes), static_cast<unsigned>(own.stackBytes), own.isWholeLife ? "from its start" : "since first seen");

    std::thread worker(RunWorker);
    while (!isWorkerMeasured)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    size_t grown = workerAfter.usedBytes - workerBefore.usedBytes;
    Check(workerAfter.usedBytes > workerBefore.usedBytes && grown >= WORKER_BLOCK_BYTES - 1024 && grown <= WORKER_BLOCK_BYTES + 2048 &&
              workerAfter.isWholeLife,
          "a thread that used 20 KB of its stack shows 20 KB more", "%u bytes before, %u after, of %u",
          static_cast<unsigned>(workerBefore.usedBytes), static_cast<unsigned>(workerAfter.usedBytes), static_cast<unsigned>(workerAfter.stackBytes));

    std::array<threads::StackUse, threads::MAX_TRACKED_THREADS> uses;
    size_t count = threads::GetStackUses(uses);
    bool hasMain = false;
    bool hasWorker = false;
    for (size_t index = 0; index < count; index++) {
        hasMain = hasMain || (uses[index].threadId == own.threadId && std::string_view(uses[index].name.data()) == "main");
        hasWorker = hasWorker || (uses[index].threadId == workerAfter.threadId && std::string_view(uses[index].name.data()) == "stack worker" &&
                                  uses[index].usedBytes >= workerAfter.usedBytes);
        Info("thread %08X \"%s\": %u bytes used of %u", static_cast<unsigned>(uses[index].threadId), uses[index].name.data(),
             static_cast<unsigned>(uses[index].usedBytes), static_cast<unsigned>(uses[index].stackBytes));
    }
    Check(hasMain && hasWorker, "the list of threads has the main thread and the worker, by name", "%u threads", static_cast<unsigned>(count));
    const threads::StackUse &last = uses[count - 1];
    Check(std::string_view(last.name.data()) == threads::DPC_STACK_NAME && last.threadId == 0 && last.stackBytes >= 8192 &&
              last.stackBytes % 4096 == 0 && last.usedBytes < last.stackBytes,
          "the list ends with the DPC stack", "\"%s\": %u bytes used of %u", last.name.data(), static_cast<unsigned>(last.usedBytes),
          static_cast<unsigned>(last.stackBytes));
    mayWorkerEnd = true;
    worker.join();
    size_t afterJoin = threads::GetStackUses(uses);
    Check(afterJoin + 1 == count, "a thread that ended has left the list", "%u threads, then %u", static_cast<unsigned>(count),
          static_cast<unsigned>(afterJoin));

    Check(workerAfter.stackBytes == THREAD_STACK_BYTES, "a thread made without a size has the title's thread stack size", "%u bytes",
          static_cast<unsigned>(workerAfter.stackBytes));

    xodk_runtime_stack_use fromC{};
    xodk_runtime_get_current_stack_use(&fromC);
    Check(fromC.stack_bytes == own.stackBytes && fromC.thread_id == own.threadId && std::strcmp(fromC.name, "main") == 0, "the C API says the same",
          "%u bytes used of %u", static_cast<unsigned>(fromC.used_bytes), static_cast<unsigned>(fromC.stack_bytes));
}

// --- Where a DPC runs

// What a DPC saw: a frame of its own, and the thread that was current.
struct DpcRecord {
    std::atomic<bool> hasRun{false};
    uintptr_t frame = 0;
    uintptr_t threadBase = 0;
    uintptr_t threadLimit = 0;
    PKTHREAD thread = nullptr;
};

VOID NTAPI RecordDpc(PKDPC, PVOID context, PVOID, PVOID)
{
    auto *record = static_cast<DpcRecord *>(context);
    volatile char marker = 0;
    PKTHREAD thread = KeGetCurrentThread();
    record->frame = reinterpret_cast<uintptr_t>(&marker);
    record->thread = thread;
    record->threadBase = reinterpret_cast<uintptr_t>(thread->StackBase);
    record->threadLimit = reinterpret_cast<uintptr_t>(thread->StackLimit);
    record->hasRun = true;
}

void DescribeDpc(const char *what, const DpcRecord &record)
{
    bool onThread = record.frame >= record.threadLimit && record.frame < record.threadBase;
    Info("a DPC %s ran with its frame at %08X; the thread current then (%s) has its stack at %08X..%08X: %s, %u bytes below that stack's base",
         what, static_cast<unsigned>(record.frame), record.thread == KeGetCurrentThread() ? "the main thread" : "another thread",
         static_cast<unsigned>(record.threadLimit), static_cast<unsigned>(record.threadBase),
         onThread ? "the DPC ran on that thread's stack" : "the DPC ran on another stack", static_cast<unsigned>(record.threadBase - record.frame));
}

void ObserveStacks()
{
    status::Begin("where the stacks lie");
    PKTHREAD thread = KeGetCurrentThread();
    volatile char marker = 0;
    Info("the main thread: stack limit %08X, base %08X (%u bytes), a frame of main at %08X, the TLS block at %08X, the kernel's saved stack "
         "pointer %08X",
         static_cast<unsigned>(reinterpret_cast<uintptr_t>(thread->StackLimit)), static_cast<unsigned>(reinterpret_cast<uintptr_t>(thread->StackBase)),
         static_cast<unsigned>(static_cast<char *>(thread->StackBase) - static_cast<char *>(thread->StackLimit)),
         static_cast<unsigned>(reinterpret_cast<uintptr_t>(&marker)), static_cast<unsigned>(reinterpret_cast<uintptr_t>(thread->TlsData)),
         static_cast<unsigned>(reinterpret_cast<uintptr_t>(thread->KernelStack)));

    // A DPC queued by the thread itself runs as soon as the thread's IRQL allows it.
    static DpcRecord queued;
    static KDPC dpc;
    KeInitializeDpc(&dpc, RecordDpc, &queued);
    KeInsertQueueDpc(&dpc, nullptr, nullptr);
    for (int tries = 0; tries < 100 && !queued.hasRun; tries++)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    Check(queued.hasRun, "a DPC queued by the main thread runs", "%s", queued.hasRun ? "ran" : "did not run");
    if (queued.hasRun)
        DescribeDpc("queued by the main thread", queued);

    // A timer's DPC comes from the clock interrupt: once while the main thread works, once while it sleeps.
    static DpcRecord whileWorking;
    static DpcRecord whileSleeping;
    static KTIMER timer;
    static KDPC timerDpc;
    KeInitializeTimerEx(&timer, NotificationTimer);
    LARGE_INTEGER due;
    due.QuadPart = -20 * 10000;
    KeInitializeDpc(&timerDpc, RecordDpc, &whileWorking);
    KeSetTimer(&timer, due, &timerDpc);
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
    while (!whileWorking.hasRun && std::chrono::steady_clock::now() < end)
        sink = sink + 1;
    Check(whileWorking.hasRun, "a timer's DPC runs while the main thread works", "%s", whileWorking.hasRun ? "ran" : "did not run");
    if (whileWorking.hasRun)
        DescribeDpc("of a timer, while the main thread worked,", whileWorking);
    KeInitializeDpc(&timerDpc, RecordDpc, &whileSleeping);
    KeSetTimer(&timer, due, &timerDpc);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    Check(whileSleeping.hasRun, "a timer's DPC runs while the main thread sleeps", "%s", whileSleeping.hasRun ? "ran" : "did not run");
    if (whileSleeping.hasRun)
        DescribeDpc("of a timer, while the main thread slept,", whileSleeping);

    // The three DPCs above ran on the DPC stack, which the list has shown since CheckStacks first asked.
    std::array<threads::StackUse, threads::MAX_TRACKED_THREADS> uses;
    size_t count = threads::GetStackUses(uses);
    const threads::StackUse &dpcStack = uses[count - 1];
    Check(count > 0 && std::string_view(dpcStack.name.data()) == threads::DPC_STACK_NAME && dpcStack.usedBytes > 0,
          "the DPC stack shows the use of the DPCs that ran", "%u bytes used of %u", static_cast<unsigned>(dpcStack.usedBytes),
          static_cast<unsigned>(dpcStack.stackBytes));
}

void CheckStateLines()
{
    status::Begin("the state lines");
    xodk::debug::output::PrintState();
    xodk::debug::output::StartStateLines(1);
    std::this_thread::sleep_for(std::chrono::milliseconds(2500));
    std::array<threads::StackUse, threads::MAX_TRACKED_THREADS> uses;
    size_t count = threads::GetStackUses(uses);
    bool hasWriter = false;
    for (size_t index = 0; index < count; index++)
        hasWriter = hasWriter || std::string_view(uses[index].name.data()) == "state lines";
    Check(hasWriter, "started, the state lines have a thread of their own in the list", "%u threads", static_cast<unsigned>(count));
    xodk::debug::output::StopStateLines();
    size_t afterStop = threads::GetStackUses(uses);
    Check(afterStop + 1 == count, "stopped, that thread is gone", "%u threads, then %u", static_cast<unsigned>(count), static_cast<unsigned>(afterStop));
    xodk_debug_output_start_state_lines(0);
}

}  // namespace

}  // namespace tests::thread_stacks

int main()
{
    using namespace tests::thread_stacks;
    status::Start("thread_stacks", 0);
    CheckStacks();
    ObserveStacks();
    CheckStateLines();
    std::printf("thread_stacks: done, %d passed, %d failed\n", passed, failed);
    status::Finish();
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
