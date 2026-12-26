// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2007 Guillaume Lamonoca
// SPDX-FileCopyrightText: 2017 espes
// SPDX-FileCopyrightText: 2017-2020 Jannik Vogel
// SPDX-FileCopyrightText: 2018-2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2019 Lucas Jansson
// SPDX-FileCopyrightText: 2021-2025 Erik Abair
// SPDX-FileCopyrightText: 2026 XODK contributors

// The push buffer: write-combined memory the GPU's DMA pusher reads methods from, used as a ring. A block is reserved at
// put with room for its words (Reserve): when the words do not fit before the tail, a jump method sends the pusher back
// to the head and the block starts there, once the pusher has read far enough past the head. Ending a block flushes
// the processor's write-combining and the GPU's, then moves the pusher's put register (in the channel's user area) to
// the block's end.
//
// Free space: the pusher reads from get up to put. When get is at or before put, the words from put to the tail are
// free (the pusher read them on its previous pass); when get is after put, the pusher is still on its previous pass
// and the words from put up to get are free. GUARD_WORDS stay unused before get, so put never catches up with get
// (equal pointers mean an empty ring).

#include "graphics/gpu/driver.h"

#include <intrin.h>
#include <xodk/debug/output.hpp>
#include <xodk/debug/screen.hpp>
#include <xodk/profile/profile.hpp>
#include <windows.h>

namespace xodk::graphics::gpu {

namespace {

using debug::screen::Print;

// The pusher's registers in the channel's user area, in words.
constexpr size_t USER_PUT = 0x40 / 4;
constexpr size_t USER_GET = 0x44 / 4;

// A get address above this is not in memory: the pusher has gone wrong.
constexpr uint32_t GET_ADDRESS_LIMIT = 0x04000000;

// Words kept free in front of get.
constexpr size_t GUARD_WORDS = 64;

// What BeginPush reserves: more than any block XODK writes without Reserve.
constexpr size_t DEFAULT_BLOCK_WORDS = 16384;

// How long Reserve waits for the pusher to free space before it reports a stuck GPU, in kernel ticks (ms).
constexpr uint32_t SPACE_TIMEOUT_TICKS = 2000;

// Contiguous memory is mapped at 0x80000000 and up; the pusher's get register holds the physical address.
constexpr uintptr_t CONTIGUOUS_MEMORY_BASE = 0x80000000;

// A push buffer word that makes the pusher jump to an address.
uint32_t JumpTo(const uint32_t *target)
{
    return (reinterpret_cast<uintptr_t>(target) & 0x0FFFFFFF) | 1;
}

void FlushWriteCombining()
{
    __asm__ __volatile__("sfence" ::: "memory");
    Register32(NV_PFB_WC_CACHE) |= NV_PFB_WC_CACHE_FLUSH_TRIGGER;
    while ((Register32(NV_PFB_WC_CACHE) & NV_PFB_WC_CACHE_FLUSH_IN_PROGRESS) != 0) {
        // Waits for the GPU's write-combining cache to drain.
    }
}

// Stops a thread that reached the push buffer while another thread shuts the GPU down (a title thread still running
// while HalReturnToFirmware's shutdown notification stops the GPU). It never returns: the title is ending.
[[noreturn]] void StopThreadDuringShutdown()
{
    debug::output::Print("GPU: a thread used the GPU while another shut it down; it waits for the title to end\n");
    for (;;)
        Sleep(2000);
}

// Interrupts off around the check and the user area access, so a shutdown on another thread cannot switch the FIFO's
// channel between them (the console has one processor).
uint32_t DisableInterrupts()
{
    uint32_t flags = 0;
    __asm__ __volatile__("pushfl\n\tpopl %0\n\tcli" : "=r"(flags) : : "memory");
    return flags;
}

void RestoreInterrupts(uint32_t flags)
{
    __asm__ __volatile__("pushl %0\n\tpopfl" : : "r"(flags) : "memory", "cc");
}

bool ShutdownOnAnotherThread()
{
    return driver.stoppingThread != nullptr && driver.stoppingThread != KeGetCurrentThread();
}

// Where the pusher reads next.
uint32_t *PusherPosition()
{
    uint32_t get = ReadPusherGet();
    driver.lastGet = reinterpret_cast<uint32_t *>(CONTIGUOUS_MEMORY_BASE | (get & 0x0FFFFFFF));
    return driver.lastGet;
}

// Whether words fit from put on with the pusher at get (as MakeRoom works it out, without moving put to the head).
bool FitsBeforePusher(const uint32_t *get, size_t words)
{
    if (get <= driver.put)
        return driver.put + words + 1 <= driver.tail;
    return static_cast<size_t>(get - driver.put) > words + GUARD_WORDS;
}

// Shows a stuck push buffer on the debug screen and stops: the GPU has hung, and the title cannot go on.
[[noreturn]] void ReportStuckPushBuffer(const char *what, size_t words)
{
    ShowDebugScreen();
    Print("GPU: %s: no room for %u words for %u ms\nput %08lx  get %08lx  head %08lx  tail %08lx\nSystem halted\n", what,
          static_cast<unsigned>(words), static_cast<unsigned>(SPACE_TIMEOUT_TICKS), static_cast<unsigned long>(reinterpret_cast<uintptr_t>(driver.put)),
          static_cast<unsigned long>(ReadPusherGet()), static_cast<unsigned long>(reinterpret_cast<uintptr_t>(driver.head)),
          static_cast<unsigned long>(reinterpret_cast<uintptr_t>(driver.tail)));
    debug::output::Print("GPU: %s: no room for %u words; put %08lx get %08lx; system halted\n", what, static_cast<unsigned>(words),
                         static_cast<unsigned long>(reinterpret_cast<uintptr_t>(driver.put)), static_cast<unsigned long>(ReadPusherGet()));
    for (;;)
        Sleep(2000);
}

// Shows a block that wrote past its reservation, and stops: the words after it may have been overwritten.
[[noreturn]] void ReportOverrun(const uint32_t *cursor)
{
    ShowDebugScreen();
    Print("GPU: a push buffer block wrote %u words past what it reserved\nSystem halted\n",
          static_cast<unsigned>(cursor - driver.reservedEnd));
    debug::output::Print("GPU: a push buffer block wrote %u words past its reservation; system halted\n",
                         static_cast<unsigned>(cursor - driver.reservedEnd));
    for (;;)
        Sleep(2000);
}

// Adds a wait for room that started at waitStarted (a time stamp; 0: there was room at once) to the statistics.
void CountWait(uint64_t waitStarted)
{
    if (waitStarted == 0)
        return;
    profile::EndWait("push buffer room");
    driver.pushStatistics.waits++;
    driver.pushStatistics.waitCycles += __rdtsc() - waitStarted;
}

// Waits until the pusher has read far enough that words fit from put on, sending put back to the head first when
// they do not fit before the tail.
void MakeRoom(size_t words)
{
    // The room the pusher's last known position leaves is still there: no register read (unless the GPU is being shut
    // down, which the read checks for).
    if (driver.lastGet != nullptr && driver.stoppingThread == nullptr && FitsBeforePusher(driver.lastGet, words))
        return;
    // The pusher reads only what it was told about: blocks left waiting go first.
    StartPendingBlocks();
    uint32_t started = KeTickCount;
    bool wrapped = false;
    // When the first look finds no room: the wait is counted from there (GetPushBufferStatistics).
    uint64_t waitStarted = 0;
    for (;;) {
        uint32_t *get = PusherPosition();
        if (get <= driver.put) {
            // The pusher is behind put on this pass: everything from put to the tail is free.
            if (driver.put + words + 1 <= driver.tail) {
                CountWait(waitStarted);
                return;
            }
            // Back to the head, once the pusher is far enough past it (or done) that the block fits there.
            bool done = get == driver.put;
            if (!wrapped && (done || get > driver.head + words + GUARD_WORDS)) {
                *driver.put = JumpTo(driver.head);
                driver.put = driver.head;
                StartPushBuffer();
                wrapped = true;
                continue;
            }
        } else if (static_cast<size_t>(get - driver.put) > words + GUARD_WORDS) {
            // The pusher is still on its previous pass, far enough ahead.
            CountWait(waitStarted);
            return;
        }
        if (waitStarted == 0) {
            waitStarted = __rdtsc();
            profile::BeginWait("push buffer room");
        }
        if (KeTickCount - started > SPACE_TIMEOUT_TICKS)
            ReportStuckPushBuffer("the push buffer stays full", words);
    }
}

}  // namespace

void StartPushBuffer()
{
    FlushWriteCombining();
    uint32_t flags = DisableInterrupts();
    if (ShutdownOnAnotherThread()) {
        RestoreInterrupts(flags);
        StopThreadDuringShutdown();
    }
    if (driver.userArea != nullptr)
        driver.userArea[USER_PUT] = PhysicalAddressOf(driver.put);
    driver.startedPut = driver.put;
    driver.pushStarts++;
    RestoreInterrupts(flags);
}

uint32_t detail::CountPushStarts()
{
    return driver.pushStarts;
}

void StartPendingBlocks()
{
    if (driver.startedPut != driver.put)
        StartPushBuffer();
}

uint32_t ReadPusherGet()
{
    uint32_t flags = DisableInterrupts();
    if (ShutdownOnAnotherThread()) {
        RestoreInterrupts(flags);
        StopThreadDuringShutdown();
    }
    uint32_t get = driver.userArea != nullptr ? driver.userArea[USER_GET] : PhysicalAddressOf(driver.put);
    RestoreInterrupts(flags);
    return get;
}

PushBuffer Reserve(size_t words)
{
    size_t capacity = static_cast<size_t>(driver.tail - driver.head);
    if (words + 1 + GUARD_WORDS > capacity / 2)
        ReportStuckPushBuffer("a block larger than half the push buffer", words);
    MakeRoom(words);
    driver.reservedEnd = driver.put + words;
    driver.blockStart = driver.put;
    return PushBuffer(driver.put);
}

PushBuffer BeginPush()
{
    return Reserve(DEFAULT_BLOCK_WORDS);
}

void EndPush(const PushBuffer &push)
{
    if (push.Cursor() > driver.reservedEnd)
        ReportOverrun(push.Cursor());
    driver.pushStatistics.blocks++;
    driver.pushStatistics.words += static_cast<uint64_t>(push.Cursor() - driver.blockStart);
    driver.put = push.Cursor();
    StartPushBuffer();
    if (!driver.traceMode)
        return;
    // Trace mode: waits until the GPU has read the block, so that an error points at it.
    uint32_t started = KeTickCount;
    while (IsBusy()) {
        if (KeTickCount - started > ENGINE_TIMEOUT_TICKS) {
            debug::screen::Print("GPU: busy for too long (%lu bytes into the push buffer, get %08lx)\n",
                                        static_cast<unsigned long>(reinterpret_cast<uintptr_t>(driver.put) - reinterpret_cast<uintptr_t>(driver.head)),
                                        static_cast<unsigned long>(Register32(NV_PFIFO_CACHE1_DMA_GET)));
            break;
        }
    }
}

void EndPushBatched(const PushBuffer &push)
{
    // Words the GPU waits for before EndPushBatched starts it.
    constexpr ptrdiff_t BATCH_WORDS = 1024;
    uint32_t *end = push.Cursor();
    // end behind the last start: the ring wrapped since (MakeRoom started the GPU on the jump then).
    if (driver.traceMode || driver.startedPut == nullptr || end < driver.startedPut || end - driver.startedPut >= BATCH_WORDS) {
        EndPush(push);
        return;
    }
    if (end > driver.reservedEnd)
        ReportOverrun(end);
    driver.pushStatistics.blocks++;
    driver.pushStatistics.words += static_cast<uint64_t>(end - driver.blockStart);
    driver.put = end;
}

PushBufferStatistics GetPushBufferStatistics()
{
    return driver.pushStatistics;
}

uint32_t GetPushBufferBase()
{
    return driver.head != nullptr ? PhysicalAddressOf(driver.head) : 0;
}

uint32_t GetPushBufferSize()
{
    return driver.head != nullptr ? static_cast<uint32_t>(driver.pushBufferBytes) : 0;
}

uint32_t GetPushBufferOffset()
{
    if (driver.head == nullptr || driver.put == nullptr)
        return 0;
    return static_cast<uint32_t>(driver.put - driver.head) * 4;
}

uint32_t GetPushBufferBlockOffset()
{
    if (driver.head == nullptr || driver.blockStart == nullptr)
        return 0;
    return static_cast<uint32_t>(driver.blockStart - driver.head) * 4;
}

// The ring makes this unnecessary; it stays for titles that rewind each frame (it also drains the push buffer).
void RewindPushBuffer()
{
    *driver.put = JumpTo(driver.head);
    driver.put = driver.head;
    driver.lastGet = nullptr;
    StartPushBuffer();
    uint32_t started = KeTickCount;
    for (;;) {
        uint32_t get = ReadPusherGet();
        if (get > GET_ADDRESS_LIMIT)
            return;
        if ((get | CONTIGUOUS_MEMORY_BASE) == reinterpret_cast<uintptr_t>(driver.head))
            return;
        if (KeTickCount - started > ENGINE_TIMEOUT_TICKS) {
            Print("GPU: rewinding the push buffer took too long\n");
            return;
        }
    }
}

bool HasReadPushBuffer()
{
    StartPendingBlocks();
    uint32_t get = ReadPusherGet();
    uint32_t put = reinterpret_cast<uintptr_t>(driver.put);
    return ((get ^ put) & 0x0FFFFFFF) == 0;
}

bool IsBusy()
{
    if (!HasReadPushBuffer())
        return true;
    return Register32(NV_PGRAPH_STATUS) != 0;
}

PushBuffer &PushRegisterWrite(PushBuffer &push, uint32_t offset, uint32_t value)
{
    return push.Method(NV20_TCL_PRIMITIVE_3D_PARAMETER_A, {offset, value}).Method(NV20_TCL_PRIMITIVE_3D_FIRE_INTERRUPT, SOFTWARE_SET_REGISTER);
}

void SetDmaAddress(const DmaObject &object, const void *address, uint32_t limit)
{
    uint32_t start = PhysicalAddressOf(address) | 3;
    uint32_t flags = DMA_CLASS_3D | 0x0000B000;
    PushBuffer push = BeginPush();
    push.Method(NV20_TCL_PRIMITIVE_3D_WAIT_MAKESPACE, 0);
    PushRegisterWrite(push, NV_PRAMIN + (object.instance << 4) + 0x08, start);
    PushRegisterWrite(push, NV_PRAMIN + (object.instance << 4) + 0x0C, start);
    PushRegisterWrite(push, NV_PRAMIN + (object.instance << 4) + 0x00, flags);
    PushRegisterWrite(push, NV_PRAMIN + (object.instance << 4) + 0x04, limit);
    EndPush(push);
}

void BindSubchannel(Subchannel subchannel, const DmaObject &object)
{
    PushBuffer push = BeginPush();
    push.MethodOn(subchannel, NV20_TCL_PRIMITIVE_SET_MAIN_OBJECT, object.handle);
    EndPush(push);
}

}  // namespace xodk::graphics::gpu
