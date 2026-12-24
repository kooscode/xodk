// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 Ryzee119
// SPDX-FileCopyrightText: 2026 XODK contributors

// The APU's processors and the AC97 bus masters stopped at the register level (hardware_stop.h). The bus masters follow
// the register model of the AC '97 controllers ac97.h names its sources for: a control register with a run bit and a
// self-clearing reset bit, to be set only while the bus master is paused, and a status register whose bit 0 reads set
// while the DMA engine is halted.

#include "audio/apu/hardware_stop.h"

#include "audio/apu/driver.h"

#include <initializer_list>

namespace xodk::audio::apu {

// --- The APU's processors

namespace {

// How long the voice processor gets to finish the frame it is in once its processing is turned off.
constexpr uint32_t VOICE_PROCESSOR_IDLE_MICROSECONDS = 667;
constexpr uint32_t PIO_ROOM_TIMEOUT = 10'000;

}  // namespace

bool IsFrontEndTrapped()
{
    return (ReadRegister(FRONT_END_CONTROL) & FRONT_END_METHOD_MODE) == FRONT_END_METHOD_MODE_TRAPPED;
}

void ReleaseFrontEndTrap(TrapReport &report)
{
    uint32_t control = ReadRegister(FRONT_END_CONTROL);
    report.released++;
    report.control = control;
    report.method = ReadRegister(FRONT_END_TRAPPED_METHOD);
    report.parameter = ReadRegister(FRONT_END_TRAPPED_PARAMETER);
    WriteRegister(INTERRUPT_STATUS, INTERRUPT_FRONT_END_TRAP);
    control = (control & ~FRONT_END_METHOD_MODE) | FRONT_END_METHOD_MODE_HALTED;
    WriteRegister(FRONT_END_CONTROL, control);
    control = (control & ~FRONT_END_METHOD_MODE) | FRONT_END_METHOD_MODE_FREE_RUNNING;
    WriteRegister(FRONT_END_CONTROL, control);
}

// The order is the one the stock audio library stops them in: voice processing off while the front end still runs,
// then the global interrupt enable, the front end halted, the setup engine off, the voice lists empty, and only then
// the DSPs into reset. A front end left free-running while the GP DSP went into reset with delay-line effects running
// locked consoles up at the next start: a read of the GP's memory never returned, which stops the processor with no bug
// check (sdk/PERFORMANCE.md, section 10). The interrupt's status is left alone: a connected handler acknowledges what it
// reads.
//
// Voice processing is turned off through the front end only while it runs. One found waiting at a trap (a title that
// left by a quick reboot with a voice playing hands it over so, its interrupt routine gone) is halted as it is: with
// the voice processor's frames stopped, a synchronise method sent through a released front end never completed and
// held every method after it (debug kit, 2026-12-24). The traps it still holds are released by the next start, once
// the voice lists are empty and the tables are that start's own (ClearFrontEnd in engine.cpp).
void ResetProcessors()
{
    bool frontEndRunning = (ReadRegister(FRONT_END_CONTROL) & FRONT_END_METHOD_MODE) == FRONT_END_METHOD_MODE_FREE_RUNNING;
    if (frontEndRunning && (ReadRegister(SOUND_ENGINE_CONTROL) & SOUND_ENGINE_MODE) != 0) {
        auto room = [] {
            return ReadRegister(VOICE_PROCESSOR + PIO_FREE) >= 4;
        };
        static_cast<void>(WaitFor(room, PIO_ROOM_TIMEOUT, 1));
        WriteMethod(PIO_SET_PROCESSING, 0);
        WriteMethod(PIO_SYNCHRONISE, PIO_SYNCHRONISE_REQUEST);
        KeStallExecutionProcessor(VOICE_PROCESSOR_IDLE_MICROSECONDS);
    }
    WriteRegister(INTERRUPT_ENABLE, ReadRegister(INTERRUPT_ENABLE) & ~INTERRUPT_GLOBAL);
    // Writing the front end's registers needs this; it traps otherwise.
    WriteRegister(0x1510, ReadRegister(0x1510) | 1);
    WriteRegister(FRONT_END_CONTROL, (ReadRegister(FRONT_END_CONTROL) & ~FRONT_END_METHOD_MODE) | FRONT_END_METHOD_MODE_HALTED);
    WriteRegister(SOUND_ENGINE_CONTROL, ReadRegister(SOUND_ENGINE_CONTROL) & ~SOUND_ENGINE_MODE);
    for (uint32_t list : {TOP_VOICE_2D, TOP_VOICE_3D, TOP_VOICE_MULTIPASS, CURRENT_VOICE_2D, CURRENT_VOICE_3D, CURRENT_VOICE_MULTIPASS,
                          NEXT_VOICE_2D, NEXT_VOICE_3D, NEXT_VOICE_MULTIPASS})
        WriteRegister(list, NO_VOICE);
    WriteRegister(GLOBAL_PROCESSOR + DSP_RESET, 0);
    // The encode DSP stays out of use: held in reset.
    WriteRegister(ENCODE_PROCESSOR + DSP_RESET, DSP_RESET_RELEASE);
}

// --- The AC97 bus masters

namespace {

// How long a bus master gets, in microseconds, to finish its reset and to halt once its run bit is cleared.
constexpr uint32_t BUS_MASTER_RESET_TIMEOUT = 100'000;
constexpr uint32_t BUS_MASTER_HALT_TIMEOUT = 20'000;

// Stops a bus master whose DMA engine runs: the run bit and the interrupt enables cleared, a bounded wait for the
// halted status, then the reset, which the controller defines only for a paused bus master and which zeroes the
// descriptor base, so the engine no longer points at the leaving title's pages.
void StopBusMaster(volatile uint8_t &control, volatile uint8_t &status)
{
    control = 0;
    auto halted = [&] {
        return (status & AC97_STATUS_HALTED) != 0;
    };
    static_cast<void>(WaitFor(halted, BUS_MASTER_HALT_TIMEOUT, 1));
    static_cast<void>(ResetBusMaster(control));
    status = AC97_STATUS_CLEAR_ALL;
}

}  // namespace

bool ResetBusMaster(volatile uint8_t &control)
{
    control = AC97_BUS_MASTER_RESET;
    auto resetDone = [&] {
        return (control & AC97_BUS_MASTER_RESET) == 0;
    };
    return WaitFor(resetDone, BUS_MASTER_RESET_TIMEOUT, 1);
}

// --- What the title before left running

void StopInheritedHardware()
{
    Ac97BusMaster &busMaster = BusMaster();
    // A bus master's DMA engine runs while its run bit is set: the outputs, and the inputs, which no XODK driver starts.
    if ((busMaster.pcmOutControl & AC97_BUS_MASTER_RUN) != 0)
        StopBusMaster(busMaster.pcmOutControl, busMaster.pcmOutStatus);
    if ((busMaster.spdifControl & AC97_BUS_MASTER_RUN) != 0)
        StopBusMaster(busMaster.spdifControl, busMaster.spdifStatus);
    if ((busMaster.pcmInControl & AC97_BUS_MASTER_RUN) != 0)
        StopBusMaster(busMaster.pcmInControl, busMaster.pcmInStatus);
    if ((busMaster.microphoneControl & AC97_BUS_MASTER_RUN) != 0)
        StopBusMaster(busMaster.microphoneControl, busMaster.microphoneStatus);

    // The voice processor reads voices and buffers and the GP DSP writes its output FIFO while the setup engine runs; a
    // front end left free-running still takes methods.
    bool setupEngineRunning = (ReadRegister(SOUND_ENGINE_CONTROL) & SOUND_ENGINE_MODE) != 0;
    bool frontEndRunning = (ReadRegister(FRONT_END_CONTROL) & FRONT_END_METHOD_MODE) == FRONT_END_METHOD_MODE_FREE_RUNNING;
    if (setupEngineRunning || frontEndRunning)
        ResetProcessors();
}

}  // namespace xodk::audio::apu
