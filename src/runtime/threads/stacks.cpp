// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// How much of its stack each thread has used (<xodk/runtime/threads.hpp>). A thread's stack is a kernel stack: all of
// it is memory from the thread's creation, it does not grow, and nothing guards its end with a bug check; interrupts
// and DPCs run on the stack of the thread they interrupt. A stack that overflows stops the console without a word, so
// the margin is something to watch.
//
// The unused part of a stack is filled with a pattern when its thread starts (runtime/threads/stacks.h; a thread
// that did not start through the SDK is filled below its frame when it first asks). The deepest use is where the
// pattern ends, read from the stack's limit upwards. The table of threads is guarded by DISPATCH_LEVEL (the console
// has one processor), held for one thread's stack at a time.

#include "runtime/threads/stacks.h"

#include <array>
#include <cstring>
#include <xodk/runtime/threads.hpp>
#include "runtime/kernel/kernel.h"

namespace xodk::runtime::threads {

namespace {

constexpr uint32_t FILL_PATTERN = 0x5AC3A53C;
// The filling stops this far below the frame that does it: that frame's callees use the rest.
constexpr uintptr_t FILL_MARGIN_BYTES = 256;

struct Entry {
    PKTHREAD thread = nullptr;  // null: free
    bool isFilledAtStart = false;
    std::array<char, MAX_THREAD_NAME_BYTES> name{};
};

std::array<Entry, MAX_TRACKED_THREADS> entries;

// Holds DISPATCH_LEVEL: the table's lock.
class TableLock {
public:
    TableLock()
        : previous(KeRaiseIrqlToDpcLevel())
    {
    }

    TableLock(const TableLock &) = delete;
    TableLock &operator=(const TableLock &) = delete;

    ~TableLock()
    {
        KfLowerIrql(previous);
    }

private:
    KIRQL previous;
};

// Called with the lock.
Entry *Find(PKTHREAD thread)
{
    for (Entry &entry : entries) {
        if (entry.thread == thread)
            return &entry;
    }
    return nullptr;
}

// Fills the calling thread's stack from its limit to below frame. The thread's TLS block lies above its first frame;
// were it below, nothing is filled.
bool FillBelow(const void *frame)
{
    PKTHREAD thread = KeGetCurrentThread();
    auto limit = reinterpret_cast<uintptr_t>(thread->StackLimit);
    auto end = (reinterpret_cast<uintptr_t>(frame) - FILL_MARGIN_BYTES) & ~uintptr_t{3};
    auto tls = reinterpret_cast<uintptr_t>(thread->TlsData);
    if (end <= limit || (tls >= limit && tls < end))
        return false;
    for (auto *word = reinterpret_cast<uint32_t *>(limit); word < reinterpret_cast<uint32_t *>(end); word++)
        *word = FILL_PATTERN;
    return true;
}

// --- The DPC stack
//
// The kernel runs every DPC on one stack of its own, whatever thread was interrupted, and an interrupt that arrives
// while a DPC runs is served on that stack too. The processor block (at fs:[0x20]) holds the stack's base; its size
// is found by the pages that are mapped below the base. Nothing guards its end.

constexpr uint32_t PROCESSOR_BLOCK_IN_CONTROL_REGION = 0x20;
constexpr uint32_t DPC_STACK_IN_PROCESSOR_BLOCK = 0x34;
constexpr uintptr_t PAGE_BYTES = 4096;
// A DPC stack has a few pages; more than this many mapped pages below the base are not taken for it.
constexpr uintptr_t MOST_DPC_STACK_PAGES = 16;

struct DpcStack {
    uintptr_t base = 0;   // 0: not looked for yet, or not found
    uintptr_t limit = 0;
    bool isSearched = false;
};

DpcStack dpcStack;

// Finds the DPC stack and fills it; false when the processor block does not name one. Called with the lock, which
// keeps DPCs out: on a thread's stack at DISPATCH_LEVEL no DPC is under way, so the whole of their stack is unused.
bool FindDpcStack()
{
    if (dpcStack.isSearched)
        return dpcStack.base != 0;
    uint8_t *processorBlock;
    __asm__ __volatile__("movl %%fs:%c1, %0" : "=r"(processorBlock) : "i"(PROCESSOR_BLOCK_IN_CONTROL_REGION));
    auto base = *reinterpret_cast<const uintptr_t *>(processorBlock + DPC_STACK_IN_PROCESSOR_BLOCK);
    auto frame = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
    if (base == 0 || base % PAGE_BYTES != 0 || MmIsAddressValid(reinterpret_cast<PVOID>(base - PAGE_BYTES)) == FALSE)
        return false;
    uintptr_t limit = base;
    while (base - limit < MOST_DPC_STACK_PAGES * PAGE_BYTES && MmIsAddressValid(reinterpret_cast<PVOID>(limit - PAGE_BYTES)) != FALSE)
        limit -= PAGE_BYTES;
    // A caller that is itself on that stack (a DPC) leaves the search for a later call from a thread.
    if (frame >= limit && frame < base)
        return false;
    dpcStack.isSearched = true;
    if (base - limit >= MOST_DPC_STACK_PAGES * PAGE_BYTES)
        return false;
    for (auto *word = reinterpret_cast<uint32_t *>(limit); word < reinterpret_cast<uint32_t *>(base); word++)
        *word = FILL_PATTERN;
    dpcStack.base = base;
    dpcStack.limit = limit;
    return true;
}

// The DPC stack's use since it was filled. Called with the lock.
StackUse MeasureDpcStack()
{
    StackUse use{};
    auto *word = reinterpret_cast<const uint32_t *>(dpcStack.limit);
    auto *base = reinterpret_cast<const uint32_t *>(dpcStack.base);
    while (word < base && *word == FILL_PATTERN)
        word++;
    use.stackBytes = dpcStack.base - dpcStack.limit;
    use.usedBytes = static_cast<size_t>(reinterpret_cast<const char *>(base) - reinterpret_cast<const char *>(word));
    use.isWholeLife = true;
    std::strncpy(use.name.data(), DPC_STACK_NAME, use.name.size() - 1);
    return use;
}

// Adds the calling thread and fills its stack below frame; null when the table is full or the stack was not filled.
Entry *Add(const void *frame, bool atStart)
{
    if (!FillBelow(frame))
        return nullptr;
    TableLock lock;
    // The first thread to join (the main thread, at the title's start) has the DPC stack filled as well.
    static_cast<void>(FindDpcStack());
    Entry *entry = Find(nullptr);
    if (entry == nullptr)
        return nullptr;
    *entry = Entry{};
    entry->thread = KeGetCurrentThread();
    entry->isFilledAtStart = atStart;
    return entry;
}

// What is known of a thread in the table. Called with the lock.
StackUse Measure(const Entry &entry)
{
    StackUse use{};
    auto *limit = static_cast<const uint32_t *>(entry.thread->StackLimit);
    auto *base = static_cast<const uint32_t *>(entry.thread->StackBase);
    const uint32_t *word = limit;
    while (word < base && *word == FILL_PATTERN)
        word++;
    use.threadId = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(reinterpret_cast<PETHREAD>(entry.thread)->UniqueThread));
    use.stackBytes = static_cast<size_t>(reinterpret_cast<const char *>(base) - reinterpret_cast<const char *>(limit));
    use.usedBytes = static_cast<size_t>(reinterpret_cast<const char *>(base) - reinterpret_cast<const char *>(word));
    use.isWholeLife = entry.isFilledAtStart;
    use.name = entry.name;
    return use;
}

}  // namespace

void AddCurrentThread()
{
    static_cast<void>(Add(__builtin_frame_address(0), true));
}

void RemoveCurrentThread()
{
    TableLock lock;
    Entry *entry = Find(KeGetCurrentThread());
    if (entry != nullptr)
        entry->thread = nullptr;
}

bool GetStackUseOfThread(uint32_t threadId, StackUse *use)
{
    TableLock lock;
    for (const Entry &entry : entries) {
        if (entry.thread != nullptr && static_cast<uint32_t>(reinterpret_cast<uintptr_t>(reinterpret_cast<PETHREAD>(entry.thread)->UniqueThread)) == threadId) {
            *use = Measure(entry);
            return true;
        }
    }
    return false;
}

void NameCurrentThread(const char *name)
{
    if (name == nullptr)
        return;
    const void *frame = __builtin_frame_address(0);
    PKTHREAD thread = KeGetCurrentThread();
    bool known;
    {
        TableLock lock;
        known = Find(thread) != nullptr;
    }
    // A thread the SDK did not start joins when it is first heard of.
    if (!known && Add(frame, false) == nullptr)
        return;
    TableLock lock;
    Entry *entry = Find(thread);
    if (entry == nullptr)
        return;
    entry->name = {};
    std::strncpy(entry->name.data(), name, entry->name.size() - 1);
}

StackUse GetCurrentStackUse()
{
    const void *frame = __builtin_frame_address(0);
    PKTHREAD thread = KeGetCurrentThread();
    bool known;
    {
        TableLock lock;
        known = Find(thread) != nullptr;
    }
    if (!known)
        static_cast<void>(Add(frame, false));
    TableLock lock;
    const Entry *entry = Find(thread);
    if (entry != nullptr)
        return Measure(*entry);
    // No room in the table: the size, and the use as it is now.
    StackUse use{};
    use.threadId = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(reinterpret_cast<PETHREAD>(thread)->UniqueThread));
    use.stackBytes = static_cast<size_t>(static_cast<const char *>(thread->StackBase) - static_cast<const char *>(thread->StackLimit));
    use.usedBytes = static_cast<size_t>(static_cast<const char *>(thread->StackBase) - static_cast<const char *>(frame));
    return use;
}

size_t GetStackUses(std::span<StackUse> uses)
{
    size_t count = 0;
    for (size_t index = 0; index < entries.size() && count < uses.size(); index++) {
        // The lock is held for one thread's stack at a time: reading a deep unused stack takes a fraction of a
        // millisecond.
        TableLock lock;
        if (entries[index].thread != nullptr)
            uses[count++] = Measure(entries[index]);
    }
    if (count < uses.size()) {
        TableLock lock;
        if (FindDpcStack())
            uses[count++] = MeasureDpcStack();
    }
    return count;
}

}  // namespace xodk::runtime::threads
