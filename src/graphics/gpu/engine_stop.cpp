// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The GPU's FIFO and video overlay stopped at the register level (engine_stop.h). The FIFO's registers are as the
// nouveau driver documents them for the NV04 to NV40 families (its nv04 FIFO's pause: the caches off, the puller off,
// a wait for the puller's hash look-up); the overlay's as its NV10 overlay does.

#include "graphics/gpu/engine_stop.h"

#include "graphics/gpu/driver.h"

namespace xodk::graphics::gpu {

namespace {

// How long each engine gets to finish what it is in, in microseconds, checked every WAIT_STEP.
constexpr uint32_t PUSHER_TIMEOUT = 20'000;
constexpr uint32_t PULLER_TIMEOUT = 20'000;
// How long the leaving title's last methods get to finish, and how long the pusher may stand still before a flip stall
// is taken to hold it.
constexpr uint32_t DRAIN_TIMEOUT = 100'000;
constexpr uint32_t PROGRESS_STEP = 1'000;
constexpr uint32_t ENGINE_TIMEOUT = 50'000;
constexpr uint32_t WAIT_STEP = 10;

// Waits until done() holds, for at most timeout microseconds; returns whether it held. It stalls instead of sleeping:
// the start-up calls this before the title has a clock or a second thread.
template <typename Condition>
bool WaitFor(Condition done, uint32_t timeout)
{
    for (uint32_t waited = 0; waited < timeout; waited += WAIT_STEP) {
        if (done())
            return true;
        KeStallExecutionProcessor(WAIT_STEP);
    }
    return done();
}

}  // namespace

bool StopFifo()
{
    // Reassignment off first, so the FIFO switches to no other channel while it stops.
    Register32(NV_PFIFO_CACHES) = NV_PFIFO_CACHES_ALL_DISABLE;
    Register32(NV_PFIFO_CACHE0_PUSH0) = NV_PFIFO_CACHE0_PUSH0_ACCESS_DISABLE;
    Register32(NV_PFIFO_CACHE0_PULL0) = NV_PFIFO_CACHE0_PULL0_ACCESS_DISABLE;
    Register32(NV_PFIFO_CACHE1_PUSH0) = NV_PFIFO_CACHE1_PUSH0_ACCESS_DISABLE;
    Register32(NV_PFIFO_CACHE1_PULL0) = NV_PFIFO_CACHE1_PULL0_ACCESS_DISABLE;
    Register32(NV_PFIFO_CACHE1_DMA_PUSH) = NV_PFIFO_CACHE1_DMA_PUSH_ACCESS_DISABLE;
    // The DMA pusher finishes the fetch it is in: it reads the push buffer until its state is no longer busy.
    auto pusherIdle = [] {
        return (Register32(NV_PFIFO_CACHE1_DMA_PUSH) & NV_PFIFO_CACHE1_DMA_PUSH_STATE_BUSY) == 0;
    };
    bool pusherStopped = WaitFor(pusherIdle, PUSHER_TIMEOUT);
    // A puller stopped while it looks a handle up is left in an inconsistent state: its look-up finishes first.
    auto pullerIdle = [] {
        return (Register32(NV_PFIFO_CACHE1_PULL0) & NV_PFIFO_CACHE1_PULL0_HASH_STATE_BUSY) == 0;
    };
    bool pullerStopped = WaitFor(pullerIdle, PULLER_TIMEOUT);
    return pusherStopped && pullerStopped;
}

void StopInheritedEngines()
{
    // An overlay left showing scans out pages the leaving title owned: it stays over the picture and shows whatever the
    // pages are given to next. The framebuffer under it stays on screen.
    if ((Register32(NV_PVIDEO_BUFFER) & (NV_PVIDEO_BUFFER_0_USE | NV_PVIDEO_BUFFER_1_USE)) != 0)
        Register32(NV_PVIDEO_STOP) = NV_PVIDEO_STOP_OVERLAY;

    // A DMA pusher left on reads the leaving title's push buffer and the 3D engine draws into its render targets, all
    // of them pages this title may be handed.
    bool pusherOn = (Register32(NV_PFIFO_CACHE1_DMA_PUSH) & (NV_PFIFO_CACHE1_DMA_PUSH_ACCESS_ENABLE | NV_PFIFO_CACHE1_DMA_PUSH_STATE_BUSY)) != 0;
    bool cacheHoldsMethods = (Register32(NV_PFIFO_CACHE1_STATUS) & NV_PFIFO_CACHE1_STATUS_LOW_MARK_EMPTY) == 0;
    bool engineBusy = Register32(NV_PGRAPH_STATUS) != NV_PGRAPH_STATUS_NOT_BUSY;
    if (!pusherOn && !cacheHoldsMethods && !engineBusy)
        return;
    // What the leaving title had already sent is finished first, into its own buffers, which nothing else owns yet: a
    // FIFO stopped with methods in its cache starts the next driver with them. The title's last flip stall holds the
    // puller until the engine's read counter moves on, which the title's vertical blank handler did; when the pusher
    // makes no progress the counter is moved on here in its place.
    auto drained = [] {
        uint32_t pusher = Register32(NV_PFIFO_CACHE1_DMA_PUSH);
        bool pusherDone = (pusher & NV_PFIFO_CACHE1_DMA_PUSH_ACCESS_ENABLE) == 0
                          || Register32(NV_PFIFO_CACHE1_DMA_GET) == Register32(NV_PFIFO_CACHE1_DMA_PUT);
        bool cacheEmpty = (Register32(NV_PFIFO_CACHE1_STATUS) & NV_PFIFO_CACHE1_STATUS_LOW_MARK_EMPTY) != 0;
        return pusherDone && cacheEmpty && (pusher & NV_PFIFO_CACHE1_DMA_PUSH_STATE_BUSY) == 0;
    };
    bool pullerOn = (Register32(NV_PFIFO_CACHE1_PULL0) & NV_PFIFO_CACHE1_PULL0_ACCESS_ENABLE) != 0;
    uint32_t lastGet = Register32(NV_PFIFO_CACHE1_DMA_GET);
    for (uint32_t waited = 0; pullerOn && waited < DRAIN_TIMEOUT; waited += PROGRESS_STEP) {
        if (WaitFor(drained, PROGRESS_STEP))
            break;
        uint32_t get = Register32(NV_PFIFO_CACHE1_DMA_GET);
        if (get == lastGet)
            Register32(NV_PGRAPH_INCREMENT) |= NV_PGRAPH_INCREMENT_READ_3D_TRIGGER;
        lastGet = get;
    }
    static_cast<void>(StopFifo());
    // The 3D engine finishes the method it is in; one that waits for an interrupt nobody serves any more stays busy
    // until the driver's start resets it.
    auto engineIdle = [] {
        return Register32(NV_PGRAPH_STATUS) == NV_PGRAPH_STATUS_NOT_BUSY;
    };
    static_cast<void>(WaitFor(engineIdle, ENGINE_TIMEOUT));
}

}  // namespace xodk::graphics::gpu
