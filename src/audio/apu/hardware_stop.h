// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Stopping the APU's processors and the AC97 bus masters at the register level, with no memory, interrupt or driver
// state behind it: the driver's start and stop use it (engine.cpp), and so does the title's start-up
// (src/runtime/c/start_up.cpp) for what the title before left running.

#pragma once

#include "audio/apu/ac97.h"
#include "audio/apu/registers.h"

#include <cstdint>
#include "runtime/kernel/kernel.h"

namespace xodk::audio::apu {

inline Ac97BusMaster &BusMaster()
{
    return *reinterpret_cast<Ac97BusMaster *>(AC97_REGISTERS + AC97_BUS_MASTER);
}

// Waits until done() holds, checking every step microseconds for at most timeout; returns whether it held.
template <typename Condition>
bool WaitFor(Condition done, uint32_t timeout, uint32_t step)
{
    for (uint32_t waited = 0; waited < timeout; waited += step) {
        if (done())
            return true;
        KeStallExecutionProcessor(step);
    }
    return done();
}

// The front-end traps a start released by polling: how many, and the last one's registers.
struct TrapReport {
    uint32_t released;
    uint32_t control;    // FRONT_END_CONTROL as found, with the trap's reason
    uint32_t method;     // FRONT_END_TRAPPED_METHOD
    uint32_t parameter;  // FRONT_END_TRAPPED_PARAMETER
};

// Whether the front end waits at a trap. It takes no PIO method while it does, so the FIFO fills and stays full.
[[nodiscard]] bool IsFrontEndTrapped();

// Records the trap the front end waits at in report, acknowledges its interrupt and releases the front end as the
// interrupt routine does: halted, then free running. Only for a caller with no interrupt routine connected.
void ReleaseFrontEndTrap(TrapReport &report);

// Takes the voice processor, the front end and both DSPs to the state every start begins from: voice processing off,
// the front end halted, the setup engine off, the voice lists empty, the DSPs in reset.
void ResetProcessors();

// Resets a bus master (its control register) and waits, bounded, for the reset to finish; returns whether it did.
[[nodiscard]] bool ResetBusMaster(volatile uint8_t &control);

// Stops what a title that left without stopping its audio still has running, before this title's first allocation can
// be handed the memory it uses: each AC97 bus master whose run bit is set is paused, waited for (bounded) and reset, and
// the APU's processors are reset while the setup engine or the front end still runs. A few register reads when
// nothing runs. For the start-up only: no thread but the entry thread exists and no driver is started.
void StopInheritedHardware();

}  // namespace xodk::audio::apu
