// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2007 Guillaume Lamonoca
// SPDX-FileCopyrightText: 2017 espes
// SPDX-FileCopyrightText: 2017-2020 Jannik Vogel
// SPDX-FileCopyrightText: 2018-2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2019 Lucas Jansson
// SPDX-FileCopyrightText: 2021-2025 Erik Abair
// SPDX-FileCopyrightText: 2026 XODK contributors

// The GPU's interrupt: the service routine flips to a queued frame at the vertical blank at once and leaves the rest to
// a DPC, which handles the vertical blank (waking waiters), the graphics engine (context switches, software methods,
// errors) and the FIFO (cache errors, invalid push buffer data). The same handlers run when the driver polls while it
// waits for the GPU.

#include "graphics/gpu/driver.h"

#include <xodk/graphics/video.hpp>
#include <xodk/debug/output.hpp>
#include <xodk/debug/screen.hpp>
#include <xodk/profile/profile.hpp>
#include <windows.h>

namespace xodk::graphics::gpu {

namespace {

using debug::screen::Print;

// The NV2A's interrupt line.
constexpr ULONG GPU_INTERRUPT_LINE = 3;

// The method whose trap is a software method.
constexpr uint32_t SOFTWARE_METHOD_TRAP = 0x0100;

// An RDI (PGRAPH's internal register file) index: select in bits 16-23, address in bits 0-11.
constexpr uint32_t RdiIndex(uint32_t select, uint32_t address)
{
    return ((select << 16) & NV_PGRAPH_RDI_INDEX_SELECT) | (address & NV_PGRAPH_RDI_INDEX_ADDRESS);
}

bool FifoLowMarkEmpty()
{
    return (Register8(NV_PFIFO_CACHE1_STATUS) & NV_PFIFO_CACHE1_STATUS_LOW_MARK_EMPTY) != 0;
}

void RunSoftwareMethod(uint32_t method, uint32_t parameterA, uint32_t parameterB)
{
    switch (method) {
    case SOFTWARE_SET_REGISTER:
        Register32(parameterA) = parameterB;
        break;
    case SOFTWARE_SET_DXT1_NOISE:
        Register32(NV_PGRAPH_RDI_INDEX) = RdiIndex(0xE0, 0x50);
        Register32(NV_PGRAPH_RDI_DATA) = parameterA;
        Register32(NV_PGRAPH_RDI_INDEX) = RdiIndex(0xDF, 0x08);
        Register32(NV_PGRAPH_RDI_DATA) = parameterA;
        break;
    case SOFTWARE_FRAME_FINISHED: {
        int slot = driver.nextQueued;
        driver.queuedIndex[slot] = static_cast<int>(parameterA);
        driver.queuedReady[slot] = 1;
        driver.nextQueued = (slot + 1) % MAX_FRAMEBUFFERS;
        break;
    }
    default:
        Print("GPU: unknown software method %x (A=%x B=%x)\n", method, parameterA, parameterB);
        break;
    }
}

// Shows the GPU error the graphics engine trapped on the debug screen, and stops: the title cannot go on.
[[noreturn]] void ReportGraphicsError(uint32_t source, int channel, uint32_t method, uint32_t data)
{
    struct SourceText {
        uint32_t flag;
        const char *text;
    };
    static constexpr SourceText SOURCES[] = {
        {NV_PGRAPH_NSOURCE_DATA_ERROR_PENDING, "invalid data"},
        {NV_PGRAPH_NSOURCE_PROTECTION_ERROR_PENDING, "protection"},
        {NV_PGRAPH_NSOURCE_RANGE_EXCEPTION_PENDING, "range exception"},
        {NV_PGRAPH_NSOURCE_LIMIT_COLOR_PENDING, "color buffer limit"},
        {NV_PGRAPH_NSOURCE_LIMIT_ZETA_PENDING, "zeta buffer limit"},
        {NV_PGRAPH_NSOURCE_DMA_R_PROTECTION_PENDING, "DMA read protection"},
        {NV_PGRAPH_NSOURCE_DMA_W_PROTECTION_PENDING, "DMA write protection"},
        {NV_PGRAPH_NSOURCE_FORMAT_EXCEPTION_PENDING, "format exception"},
        {NV_PGRAPH_NSOURCE_PATCH_EXCEPTION_PENDING, "patch exception"},
        {NV_PGRAPH_NSOURCE_STATE_INVALID_PENDING, "object state invalid"},
        {NV_PGRAPH_NSOURCE_DOUBLE_NOTIFY_PENDING, "double notify"},
        {NV_PGRAPH_NSOURCE_NOTIFY_IN_USE_PENDING, "notify in use"},
        {NV_PGRAPH_NSOURCE_METHOD_CNT_PENDING, "method count"},
        {NV_PGRAPH_NSOURCE_BFR_NOTIFICATION_PENDING, "buffer notification"},
        {NV_PGRAPH_NSOURCE_DMA_VTX_PROTECTION_PENDING, "DMA vertex protection"},
        {NV_PGRAPH_NSOURCE_IDX_INLINE_REUSE_PENDING, "index inline reuse"},
        {NV_PGRAPH_NSOURCE_INVALID_OPERATION_PENDING, "invalid operation"},
        {NV_PGRAPH_NSOURCE_FD_INVALID_OPERATION_PENDING, "FD invalid operation"},
        {NV_PGRAPH_NSOURCE_TEX_A_PROTECTION_PENDING, "texture A protection"},
        {NV_PGRAPH_NSOURCE_TEX_B_PROTECTION_PENDING, "texture B protection"},
    };
    ShowDebugScreen();
    Print("\n");
    for (const SourceText &entry : SOURCES) {
        if ((source & entry.flag) == 0)
            continue;
        bool limit = entry.flag == NV_PGRAPH_NSOURCE_LIMIT_COLOR_PENDING || entry.flag == NV_PGRAPH_NSOURCE_LIMIT_ZETA_PENDING;
        if (limit) {
            Print("GPU error: %s 0x%X\n", entry.text, Register32(0x00400800));
            debug::output::Print("GPU error: %s 0x%X\n", entry.text, Register32(0x00400800));
        } else {
            Print("GPU error: %s\n", entry.text);
            debug::output::Print("GPU error: %s\n", entry.text);
        }
    }
    debug::output::Print("GPU error flags %08x, channel %d, class %x, method %04x, data %08x %08x, parameters %08x %08x\n", source,
                         channel, Register32(NV_PGRAPH_CTX_SWITCH1) & NV_PGRAPH_CTX_SWITCH1_GRCLASS, method, data,
                         Register32(NV_PGRAPH_TRAPPED_DATA_HIGH), Register32(NV_PGRAPH_PARAMETER_A), Register32(NV_PGRAPH_PARAMETER_B));
    Print("Error flags: %08x\nChannel: %d (0 = 3D)\nClass: %x\nMethod: %04x\nData (low): %08x\nData (high): %08x\n"
          "Parameter A [0x1D8C]: %08x\nParameter B [0x1D90]: %08x\n\n",
          source, channel, Register32(NV_PGRAPH_CTX_SWITCH1) & NV_PGRAPH_CTX_SWITCH1_GRCLASS, method, data, Register32(NV_PGRAPH_TRAPPED_DATA_HIGH),
          Register32(NV_PGRAPH_PARAMETER_A), Register32(NV_PGRAPH_PARAMETER_B));
    if (!driver.traceMode)
        Print("The report names the right block only in trace mode (slower)\n");
    Print("System halted\n");
    debug::output::Print("GPU error: system halted\n");
    // This runs in the GPU interrupt's DPC, where waiting is not allowed (a Sleep here stops the kernel with bug check
    // 0xB8, which hides this report): the title stops here with interrupts off, the report on screen and on the debug
    // output.
    for (;;)
        __asm__ __volatile__("cli\n\thlt" ::: "memory");
}

// The DPC: everything the GPU's interrupt needs beyond the flip, repeated while the timer or the graphics or FIFO
// handlers report more.
void __stdcall RunDeferredWork(PKDPC, PVOID, PVOID, PVOID)
{
    uint32_t more;
    do {
        more = 0;
        uint32_t status = Register32(NV_PMC_INTR_0);
        if ((status & NV_PMC_INTR_0_PTIMER_PENDING) != 0) {
            Register32(NV_PTIMER_INTR_0) = NV_PTIMER_INTR_0_ALARM_RESET;
            more = Register32(NV_PTIMER_INTR_0);
        }
        if ((status & NV_PMC_INTR_0_PCRTC_PENDING) != 0)
            HandleVerticalBlank();
        if ((status & NV_PMC_INTR_0_PGRAPH_PENDING) != 0)
            more |= HandleGraphicsInterrupt();
        if ((Register8(NV_PFIFO_DEBUG_0) & NV_PFIFO_DEBUG_0_CACHE_ERROR0_PENDING) != 0 || (status & NV_PMC_INTR_0_PFIFO_PENDING) != 0)
            more |= HandleFifoInterrupt();
        if ((Register8(NV_PVIDEO_INTR) & NV_PVIDEO_INTR_BUFFER_0_PENDING) != 0 || (status & NV_PMC_INTR_0_PVIDEO_PENDING) != 0)
            Register32(NV_PVIDEO_INTR) = NV_PVIDEO_INTR_BUFFER_0_RESET;
    } while (more != 0);
    Register32(NV_PMC_INTR_EN_0) = NV_PMC_INTR_EN_0_INTA_HARDWARE;
}

// The service routine: at a vertical blank, the queued frame goes on screen now; everything else waits for the DPC,
// with the GPU's interrupt masked until then.
BOOLEAN __stdcall ServiceInterrupt(PKINTERRUPT, PVOID)
{
    if (!driver.running)
        return FALSE;
    if (Register32(NV_PMC_INTR_0) == NV_PMC_INTR_0_NOT_PENDING)
        return FALSE;
    // A kept picture (KeepPictureUntilNextFrame) gives way to the first queued frame, at the framebuffers' pitch.
    if ((Register32(NV_PMC_INTR_0) & NV_PMC_INTR_0_PCRTC_PENDING) != 0 && driver.keepingPicture && driver.queuedReady[driver.nextShown] == 1) {
        if (driver.keptPicturePitch != driver.pitch) {
            uint8_t savedCrtcIndex = Register8(NV_PRMCIO_CRX__COLOR);
            SetScanoutPitch(driver.pitch);
            Register8(NV_PRMCIO_CRX__COLOR) = savedCrtcIndex;
        }
        driver.keepingPicture = false;
        driver.showingOtherScreen = false;
    }
    if ((Register32(NV_PMC_INTR_0) & NV_PMC_INTR_0_PCRTC_PENDING) != 0 && !driver.showingOtherScreen) {
        int slot = driver.nextShown;
        if (driver.queuedReady[slot] == 1)
            Register32(PCRTC_START) = driver.framebuffers[driver.queuedIndex[slot]] & PHYSICAL_ADDRESS_MASK;
    }
    Register32(NV_PMC_INTR_EN_0) = NV_PMC_INTR_EN_0_INTA_DISABLED;
    KeInsertQueueDpc(&driver.dpc, nullptr, nullptr);
    return TRUE;
}

}  // namespace

void HandleVerticalBlank()
{
    // The interrupt may arrive while a thread is between writing the CRTC index and its data.
    uint8_t savedCrtcIndex = Register8(NV_PRMCIO_CRX__COLOR);
    driver.verticalBlankCount = driver.verticalBlankCount + 1;
    xodk::profile::detail::RecordVerticalBlank();
    int slot = driver.nextShown;
    if (driver.queuedReady[slot] == 1) {
        // The service routine has flipped to it; the GPU's read counter moves on, ending a flip stall on that buffer.
        driver.frontIndex = driver.queuedIndex[slot];
        driver.framesShown = driver.framesShown + 1;
        driver.queuedReady[slot] = 0;
        Register32(NV_PGRAPH_INCREMENT) |= NV_PGRAPH_INCREMENT_READ_3D_TRIGGER;
        driver.nextShown = (slot + 1) % MAX_FRAMEBUFFERS;
    }
    do {
        Register32(PCRTC_INTR) = PCRTC_INTR_VBLANK_RESET;
    } while ((Register32(NV_PMC_INTR_0) & NV_PMC_INTR_0_PCRTC_PENDING) != 0);
    NtPulseEvent(driver.verticalBlankEvent, nullptr);
    Register8(NV_PRMCIO_CRX__COLOR) = savedCrtcIndex;
}

uint32_t HandleGraphicsInterrupt()
{
    Register32(NV_PGRAPH_FIFO) = NV_PGRAPH_FIFO_ACCESS_DISABLE;
    uint32_t status = Register32(NV_PGRAPH_INTR);
    uint32_t trapped = Register32(NV_PGRAPH_TRAPPED_ADDR);
    uint32_t source = Register32(NV_PGRAPH_NSOURCE);
    int trappedChannel = static_cast<int>((trapped & NV_PGRAPH_TRAPPED_ADDR_CHID) >> 20);
    uint32_t trappedMethod = trapped & NV_PGRAPH_TRAPPED_ADDR_MTHD;

    if ((status & NV_PGRAPH_INTR_CONTEXT_SWITCH_PENDING) != 0) {
        Register32(NV_PGRAPH_INTR) = NV_PGRAPH_INTR_CONTEXT_SWITCH_RESET;
        while (Register32(NV_PGRAPH_STATUS) != 0) {
            // Waits for the engine to stop before the switch.
        }
        LoadGraphicsContext(trappedChannel);
    }
    if ((status & NV_PGRAPH_INTR_MISSING_HW_PENDING) != 0)
        Register32(NV_PGRAPH_INTR) = NV_PGRAPH_INTR_MISSING_HW_RESET;
    bool notifyOrError = (status & (NV_PGRAPH_INTR_NOTIFY_PENDING | NV_PGRAPH_INTR_ERROR_PENDING)) != 0;
    if (notifyOrError && (source & NV_PGRAPH_NSOURCE_ILLEGAL_MTHD_PENDING) != 0) {
        if ((status & NV_PGRAPH_INTR_NOTIFY_PENDING) != 0) {
            Register32(NV_PGRAPH_INTR) =
                NV_PGRAPH_INTR_NOTIFY_RESET | NV_PGRAPH_INTR_ERROR_RESET | NV_PGRAPH_INTR_SINGLE_STEP_RESET | NV_PGRAPH_INTR_MORE_RESET;
        } else {
            Register32(NV_PGRAPH_INTR) = NV_PGRAPH_INTR_ERROR_RESET;
        }
    }

    status = Register32(NV_PGRAPH_INTR);
    if (status != 0) {
        Register32(NV_PGRAPH_INTR) = NV_PGRAPH_INTR_CONTEXT_SWITCH_RESET;
        if (status != NV_PGRAPH_INTR_CONTEXT_SWITCH_PENDING && status != NV_PGRAPH_INTR_SINGLE_STEP_PENDING) {
            if ((status & NV_PGRAPH_INTR_MISSING_HW_PENDING) != 0) {
                while (Register32(NV_PGRAPH_STATUS) != 0) {
                    // Waits for the engine to stop.
                }
            }
            notifyOrError = (status & (NV_PGRAPH_INTR_NOTIFY_PENDING | NV_PGRAPH_INTR_ERROR_PENDING)) != 0;
            if (source != 0 && notifyOrError && (source & NV_PGRAPH_NSOURCE_ILLEGAL_MTHD_PENDING) == 0) {
                uint32_t data = Register32(NV_PGRAPH_TRAPPED_DATA_LOW);
                if (trappedMethod != SOFTWARE_METHOD_TRAP)
                    ReportGraphicsError(source, trappedChannel, trappedMethod, data);
                // Without this reset the interrupt fires again and again.
                Register32(NV_PGRAPH_INTR) = NV_PGRAPH_INTR_ERROR_RESET;
                RunSoftwareMethod(data, Register32(NV_PGRAPH_PARAMETER_A), Register32(NV_PGRAPH_PARAMETER_B));
            }
            if ((status & NV_PGRAPH_INTR_BUFFER_NOTIFY_PENDING) != 0) {
                while (Register32(NV_PGRAPH_STATUS) != 0) {
                    // Waits for the engine to stop.
                }
            }
        }
    }
    Register32(NV_PGRAPH_FIFO) = NV_PGRAPH_FIFO_ACCESS_ENABLE;
    return Register32(NV_PGRAPH_INTR);
}

uint32_t HandleFifoInterrupt()
{
    uint32_t status = Register32(NV_PFIFO_INTR_0);
    if ((status & NV_PFIFO_INTR_0_SEMAPHORE_PENDING) != 0)
        Register32(NV_PFIFO_INTR_0) = NV_PFIFO_INTR_0_SEMAPHORE_RESET;
    if ((status & NV_PFIFO_INTR_0_ACQUIRE_TIMEOUT_PENDING) != 0)
        Register32(NV_PFIFO_INTR_0) = NV_PFIFO_INTR_0_ACQUIRE_TIMEOUT_RESET;

    status = Register32(NV_PFIFO_INTR_0);
    if ((status & NV_PFIFO_INTR_0_CACHE_ERROR_PENDING) != 0) {
        uint32_t pull = Register32(NV_PFIFO_CACHE1_PULL0);
        uint32_t getIndex = Register32(NV_PFIFO_CACHE1_GET) >> 2;
        Register32(NV_PFIFO_CACHES) = NV_PFIFO_CACHES_ALL_DISABLE;
        Register32(NV_PFIFO_CACHE1_PULL0) = NV_PFIFO_CACHE1_PULL0_ACCESS_DISABLE;
        Register32(NV_PFIFO_INTR_0) = NV_PFIFO_INTR_0_CACHE_ERROR_RESET;
        for (int attempt = 0; attempt < 65535 && (pull & NV_PFIFO_CACHE1_PULL0_HASH_STATE_BUSY) != 0; attempt++)
            pull = Register32(NV_PFIFO_CACHE1_PULL0);
        // A method for a software object or one not in the hash table is skipped.
        if ((pull & NV_PFIFO_CACHE1_PULL0_DEVICE_SOFTWARE) != 0 || (pull & NV_PFIFO_CACHE1_PULL0_HASH_FAILED) != 0)
            Register32(NV_PFIFO_CACHE1_GET) = ((getIndex + 1) << 2) & NV_PFIFO_CACHE1_GET_ADDRESS;
        Register32(NV_PFIFO_CACHE1_HASH) = 0;
        Register32(NV_PFIFO_CACHE1_PULL0) = NV_PFIFO_CACHE1_PULL0_ACCESS_ENABLE;
        Register32(NV_PFIFO_CACHES) = NV_PFIFO_CACHES_REASSIGN_ENABLED;
    }
    if ((status & NV_PFIFO_INTR_0_DMA_PUSHER_PENDING) != 0) {
        ShowDebugScreen();
        debug::screen::Print("Software put=%08lx\nHardware put=%08lx\nHardware get=%08lx\n"
                                    "The push buffer engine read invalid data at these addresses.\n",
                                    static_cast<unsigned long>(reinterpret_cast<uintptr_t>(driver.put)),
                                    static_cast<unsigned long>(Register32(NV_PFIFO_CACHE1_DMA_PUT)),
                                    static_cast<unsigned long>(Register32(NV_PFIFO_CACHE1_DMA_GET)));
        Register32(NV_PFIFO_INTR_0) = NV_PFIFO_INTR_0_DMA_PUSHER_RESET;
        Register32(NV_PFIFO_CACHE1_DMA_STATE) = NV_PFIFO_CACHE1_DMA_STATE_METHOD_COUNT_0;
        if (Register32(NV_PFIFO_CACHE1_DMA_PUT) != Register32(NV_PFIFO_CACHE1_DMA_GET))
            Register32(NV_PFIFO_CACHE1_DMA_GET) += 1 << 2;
    }
    if ((status & NV_PFIFO_INTR_0_DMA_PT_PENDING) != 0)
        Register32(NV_PFIFO_INTR_0) = NV_PFIFO_INTR_0_DMA_PT_RESET;

    if ((Register32(NV_PFIFO_CACHE1_DMA_PUSH) & NV_PFIFO_CACHE1_DMA_PUSH_STATE_BUSY) != 0) {
        bool skipWaiting = false;
        if (!FifoLowMarkEmpty()) {
            do {
                if (Register32(NV_PFIFO_INTR_0) == NV_PFIFO_INTR_0_NOT_PENDING) {
                    if (Register32(NV_PGRAPH_INTR) != 0)
                        HandleFifoInterrupt();
                    if ((Register32(NV_PMC_INTR_0) & NV_PMC_INTR_0_PCRTC_PENDING) != 0)
                        HandleVerticalBlank();
                    if (!FifoLowMarkEmpty())
                        continue;
                }
                if (!FifoLowMarkEmpty()) {
                    skipWaiting = true;
                    break;
                }
            } while (FifoLowMarkEmpty());
        }
        if (!skipWaiting) {
            while ((Register8(NV_PFIFO_CACHES) & NV_PFIFO_CACHES_DMA_SUSPEND_BUSY) != 0) {
                // Waits for the DMA suspension to finish.
            }
            Register32(NV_PFIFO_CACHE1_DMA_PUSH) &= NV_PFIFO_CACHE1_DMA_PUSH_STATUS_RUNNING;
        }
    }
    if (Register32(NV_PFIFO_INTR_0) == NV_PFIFO_INTR_0_NOT_PENDING) {
        Register32(NV_PFIFO_CACHE1_PULL0) = NV_PFIFO_CACHE1_PULL0_ACCESS_ENABLE;
        Register32(NV_PFIFO_CACHES) = NV_PFIFO_CACHES_REASSIGN_ENABLED;
    }
    return Register32(NV_PFIFO_INTR_0) | (Register32(NV_PFIFO_DEBUG_0) & NV_PFIFO_DEBUG_0_CACHE_ERROR0_PENDING);
}

bool ConnectInterrupt()
{
    KIRQL irql;
    ULONG vector = HalGetInterruptVector(GPU_INTERRUPT_LINE, &irql);
    KeInitializeDpc(&driver.dpc, RunDeferredWork, nullptr);
    KeInitializeInterrupt(&driver.interrupt, ServiceInterrupt, nullptr, vector, irql, LevelSensitive, TRUE);
    return KeConnectInterrupt(&driver.interrupt) != FALSE;
}

void DisconnectInterrupt()
{
    KeDisconnectInterrupt(&driver.interrupt);
}

// The 3D engine idle (what the driver needs before a context switch or a tile change, when the pusher may hold
// methods it cannot hand over yet), handling the interrupts that may hold it up.
void WaitForEngineIdle()
{
    constexpr uint32_t ENGINE_IDLE_TIMEOUT_TICKS = 2000;
    uint32_t started = KeTickCount;
    while (Register32(NV_PGRAPH_STATUS) != NV_PGRAPH_STATUS_NOT_BUSY) {
        if (KeTickCount - started > ENGINE_IDLE_TIMEOUT_TICKS) {
            debug::output::Print("GPU: the 3D engine stayed busy for %u ms (status 0x%08lX)\n", static_cast<unsigned>(ENGINE_IDLE_TIMEOUT_TICKS),
                                 static_cast<unsigned long>(Register32(NV_PGRAPH_STATUS)));
            return;
        }
        uint32_t status = Register32(NV_PMC_INTR_0);
        if ((status & NV_PMC_INTR_0_PGRAPH_PENDING) != 0)
            HandleGraphicsInterrupt();
        if ((status & NV_PMC_INTR_0_PCRTC_PENDING) != 0)
            HandleVerticalBlank();
    }
}

// Until the pusher has read up to put, the FIFO's cache has handed every method to the 3D engine and the engine is idle;
// after IDLE_TIMEOUT_TICKS it reports what is still busy and returns. The cache counts: a flip stall holds the next
// frame's methods there while the engine reads as idle, and the CPU must not write their target before they ran.
void WaitForIdle()
{
    constexpr uint32_t IDLE_TIMEOUT_TICKS = 2000;
    uint32_t started = KeTickCount;
    while (driver.running && driver.userArea != nullptr && !HasReadPushBuffer()) {
        if (KeTickCount - started > IDLE_TIMEOUT_TICKS) {
            debug::output::Print("GPU: the push buffer was not read within %u ms\n", static_cast<unsigned>(IDLE_TIMEOUT_TICKS));
            return;
        }
    }
    while (driver.running && !FifoLowMarkEmpty()) {
        if (KeTickCount - started > IDLE_TIMEOUT_TICKS) {
            debug::output::Print("GPU: the FIFO's cache did not empty within %u ms\n", static_cast<unsigned>(IDLE_TIMEOUT_TICKS));
            return;
        }
        uint32_t status = Register32(NV_PMC_INTR_0);
        if ((status & NV_PMC_INTR_0_PGRAPH_PENDING) != 0)
            HandleGraphicsInterrupt();
        if ((status & NV_PMC_INTR_0_PCRTC_PENDING) != 0)
            HandleVerticalBlank();
    }
    WaitForEngineIdle();
    // Every fence has passed: the memory waiting for one is free.
    CollectFreedMemory();
}

}  // namespace xodk::graphics::gpu
