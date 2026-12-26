// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The wait queue (system/win32/wait_queue.h).

#include "runtime/win32/wait_queue.h"

#include <xodk/profile/profile.hpp>

namespace xodk::runtime::win32 {

namespace {

// Takes block off the queue if it is still on it (the queue's lock held): a waiter that timed out.
void Remove(WaitQueue *queue, WaitBlock *block)
{
    WaitBlock *previous = nullptr;
    for (WaitBlock *current = queue->first; current != nullptr; current = current->next) {
        if (current != block) {
            previous = current;
            continue;
        }
        if (previous != nullptr)
            previous->next = current->next;
        else
            queue->first = current->next;
        if (queue->last == current)
            queue->last = previous;
        return;
    }
}

}  // namespace

void LockQueue(WaitQueue *queue)
{
    while (__atomic_exchange_n(&queue->lock, 1, __ATOMIC_ACQUIRE) != 0) {
        // The holder runs a few instructions and lets go; on one processor it can only finish if this thread yields.
        NtYieldExecution();
    }
}

void UnlockQueue(WaitQueue *queue)
{
    __atomic_store_n(&queue->lock, 0, __ATOMIC_RELEASE);
}

void Enqueue(WaitQueue *queue, WaitBlock *block)
{
    KeInitializeEvent(&block->event, SynchronizationEvent, FALSE);
    block->next = nullptr;
    block->woken = false;
    if (queue->last != nullptr)
        queue->last->next = block;
    else
        queue->first = block;
    queue->last = block;
}

WaitBlock *Dequeue(WaitQueue *queue)
{
    WaitBlock *block = queue->first;
    if (block == nullptr)
        return nullptr;
    queue->first = block->next;
    if (queue->first == nullptr)
        queue->last = nullptr;
    block->woken = true;
    return block;
}

bool WaitFor(WaitBlock *block, PLARGE_INTEGER timeout)
{
    NTSTATUS status = KeWaitForSingleObject(&block->event, Executive, KernelMode, FALSE, timeout);
    return status == STATUS_SUCCESS;
}

void WakeFirst(WaitQueue *queue)
{
    LockQueue(queue);
    WaitBlock *block = Dequeue(queue);
    UnlockQueue(queue);
    if (block != nullptr)
        KeSetEvent(&block->event, 0, FALSE);
}

void WakeAll(WaitQueue *queue)
{
    LockQueue(queue);
    WaitBlock *woken = nullptr;
    WaitBlock *last = nullptr;
    while (WaitBlock *block = Dequeue(queue)) {
        block->next = nullptr;
        if (last != nullptr)
            last->next = block;
        else
            woken = block;
        last = block;
    }
    UnlockQueue(queue);
    // The blocks stay valid until their events are set: each waiter returns only after its own event.
    while (woken != nullptr) {
        WaitBlock *next = woken->next;
        KeSetEvent(&woken->event, 0, FALSE);
        woken = next;
    }
}

bool WaitInQueue(WaitQueue *queue, PLARGE_INTEGER timeout, void (*release)(void *), void (*reacquire)(void *), void *lock)
{
    WaitBlock block;
    LockQueue(queue);
    Enqueue(queue, &block);
    UnlockQueue(queue);
    release(lock);

    xodk::profile::BeginBlock(xodk::profile::BlockKind::EVENT, queue);
    bool eventCame = WaitFor(&block, timeout);
    LockQueue(queue);
    bool woken = block.woken;
    if (!woken)
        Remove(queue, &block);
    UnlockQueue(queue);
    if (woken && !eventCame) {
        // A wake landed between the timeout and the queue's lock: wait for its event, so the waking thread is done
        // with this block before it leaves the stack.
        WaitFor(&block, nullptr);
    }
    xodk::profile::EndBlock(xodk::profile::BlockKind::EVENT, queue);

    reacquire(lock);
    return woken;
}

}  // namespace xodk::runtime::win32
