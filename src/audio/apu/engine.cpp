// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 Ryzee119
// SPDX-FileCopyrightText: 2026 XODK contributors

// The APU engine: starting it (the voice processor's memory, the GP DSP and its program, the AC97 output), stopping
// it, and its interrupt. The voice processor mixes the voices into mixbins; the GP DSP (src/audio/dsp/effects.a56)
// mixes those, through its effect chains, into its output FIFO, which is the AC97 bus master's buffer.
//
// When a voice goes idle the voice processor traps to the front end; the service routine takes the voice off the
// hardware's voice list there (with the processor stopped, so nothing races it), and the DPC marks it stopped and runs
// the stream callbacks of the buffers that have played.

#include "audio/apu/ac97.h"
#include "audio/apu/driver.h"
#include "audio/apu/effects.hpp"
#include "audio/apu/hardware_stop.h"

#include <array>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <xodk/debug/output.hpp>
#include <xodk/debug/screen.hpp>
#include <xodk/profile/profile.hpp>
#include <thread>

namespace xodk::audio::apu {

volatile HardwareVoice *hardwareVoices = nullptr;
volatile Notifier *notifiers = nullptr;
Voice *startedVoices[MAX_VOICES];
uint32_t freeVoices[MAX_VOICES / 32];

namespace {

// The GP DSP's output FIFO and the AC97 buffer it is (0x2000 bytes, as the dashboard has them), and the words of
// program memory the GP's boot loader reads from scratch offset 0 (two pages).
constexpr uint32_t OUTPUT_BYTES = 0x2000;
// How far into the output buffer the GP starts writing. Both AC97 outputs start reading at the buffer's start, the
// S/PDIF one 16 frames behind the PCM one, so with the GP starting there too the S/PDIF output read the frame the GP
// was writing: its sound was distorted on a console (an HDMI adapter that takes S/PDIF) while the analogue output was
// clean. The stock audio library starts its writer 0x600 bytes ahead of the two outputs in the same way.
constexpr uint32_t OUTPUT_WRITE_LEAD_BYTES = 0x600;
constexpr uint32_t DSP_PROGRAM_WORDS = 0x800;

// The GP DSP's program, as dsp56300-asm's LOD text ("P address opcode" lines for program memory).
constexpr char DSP_PROGRAM_TEXT[] = {
#embed "effects.out"
    , '\0'};

// The memory the APU reads, allocated by Initialize.
volatile PrdEntry *streamSegments = nullptr;
volatile PrdEntry *bufferEntries = nullptr;
volatile PrdEntry *gpFifoEntries = nullptr;
void *outputBuffer = nullptr;
void *hrtfTargets = nullptr;
void *hrtfCurrents = nullptr;

KINTERRUPT interrupt;
KDPC dpc;
bool interruptConnected = false;
// Stops the APU when the title exits or launches another (HalReturnToFirmware), while it runs.
HAL_SHUTDOWN_REGISTRATION shutdownRegistration;
bool shutdownRegistered = false;
// The callers holding the APU (Acquire, Initialize); it runs while there is one.
uint32_t users = 0;
// How long WaitForPio gives the front end to take methods, in microseconds, and how often it looks. The front end
// takes a method in microseconds; a FIFO still full after this long means it is halted or waits at a trap.
constexpr uint32_t PIO_ROOM_TIMEOUT = 50'000;
constexpr uint32_t PIO_ROOM_POLL = 2;
// The waits for room that ran out since the last start, and how many of them are printed: a front end that stays stuck
// fails every wait after the first.
constexpr uint32_t MAX_STUCK_PIO_REPORTS = 4;
uint32_t stuckPioReports = 0;
// The PCM and S/PDIF outputs' descriptor lists, one after the other in a page of contiguous memory, every entry the
// output buffer. The bus masters read them by physical address, and the kernel may move a page of the title's image
// (a static array's) when it makes a contiguous allocation; contiguous memory never moves.
Ac97Descriptor *descriptorLists = nullptr;

// The voices gone idle, from the service routine to the DPC, in interlocked lists of preallocated entries.
struct IdleVoice {
    SINGLE_LIST_ENTRY link;
    uint32_t voiceIndex;
};

constexpr uint32_t IDLE_VOICE_ENTRIES = 256;
IdleVoice idleVoiceEntries[IDLE_VOICE_ENTRIES];
SLIST_HEADER freeIdleEntries;
SLIST_HEADER idleVoices;

Ac97Mixer &Mixer()
{
    return *reinterpret_cast<Ac97Mixer *>(AC97_REGISTERS + AC97_MIXER);
}

uint32_t PhysicalAddressOf(const volatile void *pointer)
{
    return static_cast<uint32_t>(MmGetPhysicalAddress(const_cast<void *>(pointer)));
}

// Reads the "P" lines of the LOD text into opcodes (24-bit words in 32, at their addresses; the gaps stay as they are);
// returns how many words it read.
size_t ParseDspProgram(const char *text, uint32_t *opcodes, size_t capacity)
{
    size_t count = 0;
    const char *cursor = text;
    while (*cursor != '\0') {
        const char *end = strchr(cursor, '\n');
        size_t length = end != nullptr ? static_cast<size_t>(end - cursor) : strlen(cursor);
        char line[128];
        if (length < sizeof(line)) {
            memcpy(line, cursor, length);
            line[length] = '\0';
            unsigned address;
            unsigned opcode;
            if (line[0] == 'P' && line[1] == ' ' && sscanf(line, "P %x %x", &address, &opcode) == 2 && address < capacity) {
                opcodes[address] = opcode;
                count++;
            }
        }
        if (end == nullptr)
            break;
        cursor = end + 1;
    }
    return count;
}

// Takes voice idleVoice off its hardware voice list (2D or 3D), mends the list's top, current and next pointers, and
// marks its notifiers done; a voice that persists (a stream) stays on.
void UnlinkIdleVoice(uint32_t idleVoice)
{
    // The voice processor's cache can be stale when the trap fires; the driver's copy has the current persist bit.
    uint32_t format = startedVoices[idleVoice] != nullptr ? startedVoices[idleVoice]->formatWord : hardwareVoices[idleVoice].format;
    if ((format & FORMAT_PERSIST) != 0)
        return;
    bool threeD = idleVoice < MAX_3D_VOICES;
    uint32_t topRegister = threeD ? TOP_VOICE_3D : TOP_VOICE_2D;
    uint32_t currentRegister = threeD ? CURRENT_VOICE_3D : CURRENT_VOICE_2D;
    uint32_t nextRegister = threeD ? NEXT_VOICE_3D : NEXT_VOICE_2D;
    uint32_t top = ReadRegister(topRegister);
    uint32_t current = ReadRegister(currentRegister);
    uint32_t next = ReadRegister(nextRegister);

    uint32_t following = hardwareVoices[idleVoice].pitch & PITCH_NEXT_VOICE;
    if (following == idleVoice)
        following = NO_VOICE;
    uint32_t previous = NO_VOICE;
    uint32_t walker = top;
    while (walker != NO_VOICE && walker != idleVoice) {
        previous = walker;
        walker = hardwareVoices[walker].pitch & PITCH_NEXT_VOICE;
    }
    if (walker != NO_VOICE) {
        if (previous != NO_VOICE) {
            hardwareVoices[previous].pitch = (hardwareVoices[previous].pitch & ~PITCH_NEXT_VOICE) | following;
        } else if (top == idleVoice) {
            top = following;
            WriteRegister(topRegister, top);
        }
    }
    // An unlinked voice links to itself.
    hardwareVoices[idleVoice].pitch = (hardwareVoices[idleVoice].pitch & ~PITCH_NEXT_VOICE) | idleVoice;
    if (current == idleVoice) {
        if (following != NO_VOICE) {
            WriteRegister(currentRegister, following);
            uint32_t afterFollowing = hardwareVoices[following].pitch & PITCH_NEXT_VOICE;
            WriteRegister(nextRegister, afterFollowing == NO_VOICE ? top : afterFollowing);
        } else {
            WriteRegister(currentRegister, NO_VOICE);
            WriteRegister(nextRegister, top);
        }
    }
    if (next == idleVoice)
        WriteRegister(nextRegister, following != NO_VOICE ? following : top);
    notifiers[NotifierOf(idleVoice, 0)].status = NOTIFICATION_DONE;
    notifiers[NotifierOf(idleVoice, 1)].status = NOTIFICATION_DONE;

    // The DPC marks it stopped and frees its buffers (FRONT_END_VOICE does not fire for a voice stopped by hand).
    auto *entry = reinterpret_cast<IdleVoice *>(InterlockedPopEntrySList(&freeIdleEntries));
    if (entry != nullptr) {
        entry->voiceIndex = idleVoice;
        InterlockedPushEntrySList(&idleVoices, &entry->link);
        KeInsertQueueDpc(&dpc, nullptr, nullptr);
    }
}

// A front-end trap the driver did not ask for: a bad method. Shown and stopped at, for debugging. It runs in the
// interrupt service routine, so it formats with the kernel's RtlSnprintf: the C library's snprintf reaches thread-local
// state, which bug checked (0xA at IRQL 21) where the interrupted context had none.
[[noreturn]] void ReportFrontEndTrap(uint32_t reason, uint32_t control, uint32_t method, uint32_t parameter)
{
    char report[200];
    RtlSnprintf(report, sizeof(report),
             "\n=== APU FRONT-END TRAP ===\nReason      : 0x%08x\nFECTL       : 0x%08x\nFailed METH : 0x%08x\nFailed PARAM: 0x%08x\n"
             "==========================\n",
             static_cast<unsigned>(reason), static_cast<unsigned>(control), static_cast<unsigned>(method), static_cast<unsigned>(parameter));
    debug::screen::PrintText(report);
    DbgPrint("%s", report);
    for (;;) {
        // Stops here: the APU cannot go on.
    }
}

BOOLEAN NTAPI ServiceInterrupt(PKINTERRUPT, PVOID)
{
    uint32_t status = ReadRegister(INTERRUPT_STATUS);
    WriteRegister(INTERRUPT_STATUS, status);
    // Reading it back makes the write reach the APU.
    [[maybe_unused]] uint32_t flushed = ReadRegister(INTERRUPT_STATUS);
    if (status == 0)
        return FALSE;

    if ((status & INTERRUPT_FRONT_END_TRAP) != 0) {
        uint32_t control = ReadRegister(FRONT_END_CONTROL);
        uint32_t method = ReadRegister(FRONT_END_TRAPPED_METHOD) & 0xFFFF;
        uint32_t parameter = ReadRegister(FRONT_END_TRAPPED_PARAMETER);
        uint32_t reason = control & FRONT_END_TRAP_REASON;
        if (reason != 0 && reason != FRONT_END_TRAP_REASON_REQUESTED)
            ReportFrontEndTrap(reason, control, method, parameter);
        if (reason == FRONT_END_TRAP_REASON_REQUESTED && method == IDLE_VOICE_METHOD)
            UnlinkIdleVoice(parameter);
        // The front end goes on after a trap when halted and set free running again.
        control = (control & ~FRONT_END_METHOD_MODE) | FRONT_END_METHOD_MODE_HALTED;
        WriteRegister(FRONT_END_CONTROL, control);
        control = (control & ~FRONT_END_METHOD_MODE) | FRONT_END_METHOD_MODE_FREE_RUNNING;
        WriteRegister(FRONT_END_CONTROL, control);
    }
    if ((status & INTERRUPT_FRONT_END_VOICE) != 0)
        KeInsertQueueDpc(&dpc, nullptr, nullptr);
    return TRUE;
}

// The x87 control word and MXCSR a thread starts with: rounding to nearest, 53-bit x87 precision, every exception masked.
constexpr uint16_t THREAD_X87_CONTROL_WORD = 0x027F;
constexpr uint32_t THREAD_MXCSR = 0x1F80;

// The float state of the thread the DPC interrupted, saved before the first stream callback runs and put back when the
// DPC ends. A DPC runs on whichever thread it interrupts and the kernel saves no float state for it, while a callback is
// title code that clang compiles to SSE and x87 instructions even without float variables (64-bit atomics and copies go
// through XMM registers on the Pentium III): unsaved, a callback changed the interrupted thread's results (NaN pixels
// in a title, tests/float_state). Each callback starts with a new thread's float state.
class CallbackFloatState {
public:
    CallbackFloatState() = default;
    CallbackFloatState(const CallbackFloatState &) = delete;
    CallbackFloatState &operator=(const CallbackFloatState &) = delete;

    ~CallbackFloatState()
    {
        if (saved)
            KeRestoreFloatingPointState(&save);
    }

    // Before each callback: saves the interrupted thread's state the first time, and sets a new thread's state.
    void PrepareCallback()
    {
        if (!saved)
            saved = NT_SUCCESS(KeSaveFloatingPointState(&save));
        // Without a saved state (the kernel is out of memory), the interrupted thread's control words are left alone.
        if (!saved)
            return;
        __asm__ volatile("fninit\n\t"
                         "fldcw %0\n\t"
                         "ldmxcsr %1"
                         :
                         : "m"(THREAD_X87_CONTROL_WORD), "m"(THREAD_MXCSR));
    }

private:
    // Not zeroed: clang zeroes a structure this size through an XMM register, before anything is saved.
    KFLOATING_SAVE save;
    bool saved = false;
};

// Unlocks the played buffers of the started streams and runs their callbacks, then marks the idle voices stopped.
void NTAPI RunDeferredWork(PKDPC, PVOID, PVOID, PVOID)
{
    CallbackFloatState floatState;
    for (uint32_t word = 0; word < MAX_VOICES / 32; word++) {
        uint32_t taken = ~freeVoices[word];
        while (taken != 0) {
            uint32_t bit = __builtin_ctz(taken);
            taken &= ~(1u << bit);
            uint32_t voiceIndex = word * 32 + bit;
            Voice *voice = startedVoices[voiceIndex];
            if (voice == nullptr)
                continue;
            for (uint32_t list = 0; list < 2; list++) {
                if (notifiers[NotifierOf(voiceIndex, list)].status != NOTIFICATION_DONE)
                    continue;
                // A static buffer stays locked for replays until it is replaced or its voice destroyed.
                const Buffer *buffer = voice->queuedBuffers[list];
                if (buffer == nullptr || !voice->streaming)
                    continue;
                UnlockBuffer(*buffer);
                voice->queuedBuffers[list] = nullptr;
                if (voice->callback != nullptr) {
                    floatState.PrepareCallback();
                    voice->callback(voice, voice->callbackContext);
                }
            }
        }
    }
    while (PSINGLE_LIST_ENTRY link = InterlockedPopEntrySList(&idleVoices)) {
        uint32_t voiceIndex = reinterpret_cast<IdleVoice *>(link)->voiceIndex;
        Voice *voice = startedVoices[voiceIndex];
        if (voice != nullptr) {
            startedVoices[voiceIndex] = nullptr;
            voice->state = VoiceState::STOPPED;
        }
        InterlockedPushEntrySList(&freeIdleEntries, link);
    }
}

// Contiguous, zeroed memory for the APU; false when there is none.
template <typename Pointer>
bool Allocate(Pointer &pointer, size_t bytes, size_t alignment)
{
    void *memory = MmAllocateContiguousMemoryEx(bytes, 0, 0xFFFFFFFF, alignment, PAGE_READWRITE);
    if (memory == nullptr)
        return false;
    memset(memory, 0, bytes);
    pointer = static_cast<Pointer>(memory);
    return true;
}

template <typename Pointer>
void Free(Pointer &pointer)
{
    if (pointer == nullptr)
        return;
    MmFreeContiguousMemory(const_cast<void *>(static_cast<const volatile void *>(pointer)));
    pointer = nullptr;
}

bool AllocateApuMemory()
{
    return Allocate(hardwareVoices, MAX_VOICES * sizeof(HardwareVoice), 0x8000)
           && Allocate(streamSegments, MAX_VOICES * SEGMENTS_PER_VOICE * sizeof(PrdEntry), 0x4000)
           && Allocate(notifiers, NOTIFIER_COUNT * sizeof(Notifier), 0x4000)
           && Allocate(bufferEntries, MAX_BUFFER_ENTRIES * sizeof(PrdEntry), 0x4000) && Allocate(gpFifoEntries, OUTPUT_BYTES, 0x4000)
           && Allocate(outputBuffer, OUTPUT_BYTES, 0x4000)
           && Allocate(hrtfTargets, MAX_3D_VOICES * HRTF_TARGETS_PER_VOICE * HRTF_TARGET_BYTES, 0x4000)
           && Allocate(hrtfCurrents, MAX_3D_VOICES * HRTF_CURRENT_BYTES, 0x4000) && Allocate(descriptorLists, PAGE_SIZE, PAGE_SIZE);
}

// The interrupts the driver takes, without the global enable.
constexpr uint32_t INTERRUPT_SOURCES = INTERRUPT_FRONT_END_TRAP | INTERRUPT_FRONT_END_NOTIFY | INTERRUPT_FRONT_END_VOICE;
// How long the GP DSP gets after its release before anything reads its memory.
constexpr uint32_t DSP_SETTLE_MICROSECONDS = 10'000;

// The global registers the voice processor needs before it runs: the idle-voice trap, the sample counters and the
// memory addresses, written with the front end halted; it runs from the end of this on, with the setup engine off.
void SetUpVoiceProcessor()
{
    WriteRegister(INTERRUPT_ENABLE, INTERRUPT_SOURCES);
    WriteRegister(FRONT_END_CONTROL, FRONT_END_SET_UP);
    WriteRegister(SOUND_ENGINE_CONTROL, 0);
    WriteRegister(FRONT_END_TRAP_FORCE0, 0);
    WriteRegister(FRONT_END_TRAP_FORCE1, FRONT_END_TRAP_IDLE_VOICE);
    WriteRegister(0x1508, 0x00800040);
    WriteRegister(0x150C, 0x00000000);

    // Counters and front-end settings, with the values the hardware runs with under the dashboard (their meaning is not
    // known).
    struct RegisterValue {
        uint32_t offset;
        uint32_t value;
    };
    static constexpr RegisterValue SETTINGS[] = {
        {0x2008, 0x00000800}, {GLOBAL_SAMPLE_COUNT, 0}, {0x2010, 0x00000800}, {0x2014, 0x00000400}, {0x2018, 0x000007FF},
        {0x201C, 0x00000000}, {0x2020, 0x00000600},     {0x2024, 0x00000100}, {0x2028, 0x00000100}, {0x1104, 0x000000FF},
        {0x1108, 0x0000003F}, {0x111C, 0x0000007F},     {0x1124, 0x00001FFF}, {0x1138, 0x000007FF}, {0x1158, 0x00000020},
        {0x112C, 0x00000000}, {0x1130, 0x08000000},     {0x1140, 0x00000000}, {0x1144, 0x08000000}, {0x1150, 0x00000000},
        {0x1154, 0x08000000},
    };
    for (const RegisterValue &setting : SETTINGS)
        WriteRegister(setting.offset, setting.value);
    WriteRegister(0x1510, 0x00000000);
    WriteRegister(FRONT_END_CONTROL, ReadRegister(FRONT_END_CONTROL) & ~FRONT_END_METHOD_MODE);
    WriteRegister(FRONT_END_CONTROL, ReadRegister(FRONT_END_CONTROL) | FRONT_END_TRAP_ENABLES);

    // The voice processor on, not processing yet.
    WriteRegister(SOUND_ENGINE_CONTROL, 0x00000007);
    WriteRegister(VOICE_ARRAY_ADDRESS, PhysicalAddressOf(hardwareVoices));
    WriteRegister(STREAM_SEGMENTS_ADDRESS, PhysicalAddressOf(streamSegments));
    WriteRegister(FRONT_END_NOTIFIER_ADDRESS, PhysicalAddressOf(notifiers));
    WriteRegister(HRTF_TARGETS_ADDRESS, PhysicalAddressOf(hrtfTargets));
    WriteRegister(HRTF_CURRENTS_ADDRESS, PhysicalAddressOf(hrtfCurrents));
    WriteRegister(GP_FIFO_ENTRIES_ADDRESS, PhysicalAddressOf(gpFifoEntries));
    WriteRegister(BUFFER_ENTRIES_ADDRESS, PhysicalAddressOf(bufferEntries));
}

// How long the front end gets to take the methods the title before left in the PIO FIFO, in microseconds, how often
// it is looked at, and how many traps of that title a start releases before it gives up.
constexpr uint32_t FRONT_END_READY_TIMEOUT = 20'000;
constexpr uint32_t FRONT_END_READY_POLL = 10;
constexpr uint32_t MAX_INHERITED_TRAPS = 16;
// The room in the PIO FIFO a start waits for before its first method, in bytes, as the stock audio library does.
constexpr uint32_t FIRST_METHOD_ROOM = 0x20;

// Brings the front end, running since SetUpVoiceProcessor, to where a cold one is before this start's first method:
// taking methods, with the PIO FIFO no longer draining. A title that left by a quick reboot with a voice playing
// hands the front end over waiting at an idle-voice trap, and the voice processor holds more of them: halted and set
// running by a start, the front end trapped again (three times on a debug kit, 2026-12-24) with no interrupt routine
// connected yet, took no method, and the FIFO filled for good. No method of this start is in the FIFO yet, so a trap
// here belongs to the title before; its voice lists are empty and its voices gone, so there is nothing to unlink: each
// is released as the interrupt routine releases one, and counted in traps. False when the front end is still at a
// trap, or the FIFO still full, after FRONT_END_READY_TIMEOUT.
bool ClearFrontEnd(TrapReport &traps)
{
    uint32_t previousFree = 0;
    auto ready = [&] {
        if (IsFrontEndTrapped()) {
            if (traps.released < MAX_INHERITED_TRAPS)
                ReleaseFrontEndTrap(traps);
            previousFree = 0;
            return false;
        }
        uint32_t free = ReadRegister(VOICE_PROCESSOR + PIO_FREE);
        bool settled = free >= FIRST_METHOD_ROOM && free == previousFree;
        previousFree = free;
        return settled;
    };
    return WaitFor(ready, FRONT_END_READY_TIMEOUT, FRONT_END_READY_POLL);
}

// Settings of the voice processor whose meaning is not known, with the values the hardware runs with under the
// dashboard; false when the PIO FIFO has no room for them.
bool WriteVoiceProcessorDefaults()
{
    if (!WaitForPio(5))
        return false;
    for (uint32_t offset = 0x2A0; offset <= 0x2B0; offset += 4)
        WriteMethod(offset, 0x00000FFF);
    return true;
}

// How long the driver waits for the AC97 hardware, in microseconds.
constexpr uint32_t CODEC_READY_TIMEOUT = 500'000;
constexpr uint32_t CODEC_WRITE_TIMEOUT = 20'000;
// After the outputs start, the PCM output's position is read this many times this far apart, to report whether it moves.
constexpr int POSITION_SAMPLES = 10;
constexpr auto POSITION_SAMPLE_INTERVAL = std::chrono::milliseconds(5);

// The codec's state as a start finds it.
enum class CodecFound {
    HELD_IN_RESET,       // since power-on: the cold reset is released
    RELEASED_NOT_READY,  // the AC-link shut off: a warm reset
    RUNNING,             // left running by the previous title: not touched
};

// What a start found and did to the codec, for the line ConfirmOutput prints.
struct CodecReport {
    CodecFound found;
    uint32_t controlFound;  // GLOB_CNT and GLOB_STA as found
    uint32_t statusFound;
    uint32_t controlReleased;  // right after the release or warm reset
    uint32_t statusReleased;
    uint32_t controlReady;  // after the wait for the ready bit
    uint32_t statusReady;
    bool ready;
    uint32_t readyMicroseconds;  // from the release (or the start) to the ready bit
    int firstStuckWrites;        // the register writes that found the codec access semaphore taken, in each pass
    int secondStuckWrites;
};

CodecReport codecReport;

bool CodecReady()
{
    return (BusMaster().globalStatus & AC97_GLOBAL_CODEC_READY) != 0;
}

// Brings the codec out of reset and waits (bounded) until it is ready; returns whether it is, and fills report. As the
// nxdk fork's hal/audio fix does: a running codec is never cold-reset (its ready bit still reads set right after the
// reset, it drops out a few milliseconds later, and the codec register writes made in between are lost, or it stays not
// ready and the next title's audio fails to start). The cold reset is only released when it is still held; a codec
// released but not ready (the AC-link shut off) gets a warm reset.
bool BringUpCodec(CodecReport &report)
{
    Ac97BusMaster &busMaster = BusMaster();
    uint32_t globalControl = busMaster.globalControl;
    report.controlFound = globalControl;
    report.statusFound = busMaster.globalStatus;
    if ((globalControl & AC97_GLOBAL_COLD_RESET_RELEASE) == 0) {
        report.found = CodecFound::HELD_IN_RESET;
        busMaster.globalControl = globalControl | AC97_GLOBAL_COLD_RESET_RELEASE;
    } else if ((report.statusFound & AC97_GLOBAL_CODEC_READY) == 0) {
        report.found = CodecFound::RELEASED_NOT_READY;
        busMaster.globalControl = (globalControl | AC97_GLOBAL_WARM_RESET) & ~AC97_GLOBAL_LINK_SHUT_OFF;
        KeStallExecutionProcessor(10);
        busMaster.globalControl = globalControl & ~(AC97_GLOBAL_WARM_RESET | AC97_GLOBAL_LINK_SHUT_OFF);
    } else {
        report.found = CodecFound::RUNNING;
    }
    auto released = std::chrono::steady_clock::now();
    report.controlReleased = busMaster.globalControl;
    report.statusReleased = busMaster.globalStatus;
    report.ready = WaitFor(CodecReady, CODEC_READY_TIMEOUT, 20);
    auto waited = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - released);
    report.readyMicroseconds = static_cast<uint32_t>(waited.count());
    report.controlReady = busMaster.globalControl;
    report.statusReady = busMaster.globalStatus;
    return report.ready;
}

// Writes a codec (mixer) register through the codec access semaphore (reading it takes it; the write's completion on
// the AC-link frees it); returns whether the semaphore was free within CODEC_WRITE_TIMEOUT. One still taken then was
// taken by a read that no codec access followed, and stays taken until one completes, so the register is written anyway,
// as OXOS's boot video player does, and the write frees it. Only for a ready codec: a codec register access without a
// running AC-link can hang the console.
bool WriteCodecRegister(volatile uint16_t &codecRegister, uint16_t value)
{
    auto accessTaken = [] {
        return (BusMaster().codecAccess & AC97_CODEC_ACCESS_TAKEN) == 0;
    };
    bool semaphoreFree = WaitFor(accessTaken, CODEC_WRITE_TIMEOUT, 20);
    codecRegister = value;
    return semaphoreFree;
}

// Powers the codec up and sets the master and PCM out volumes to 0 dB, always: after a cold reset, codecs that implement
// these registers start muted. Returns how many of the writes found the semaphore taken. Only for a ready codec.
int WriteCodecSettings()
{
    Ac97Mixer &mixer = Mixer();
    int stuckWrites = 0;
    if (!WriteCodecRegister(mixer.powerDownControl, AC97_POWER_ALL_ON))
        stuckWrites++;
    if (!WriteCodecRegister(mixer.masterVolume, 0x0000))
        stuckWrites++;
    if (!WriteCodecRegister(mixer.pcmOutVolume, 0x0808))
        stuckWrites++;
    return stuckWrites;
}

// Brings up the codec and writes its settings, and points the PCM and S/PDIF outputs at the output buffer. A codec that
// never gets ready is reported and left alone: the APU runs without sound.
void SetUpAc97()
{
    Ac97BusMaster &busMaster = BusMaster();
    for (uint32_t entry = 0; entry < 2 * AC97_DESCRIPTORS; entry++) {
        descriptorLists[entry].physicalAddress = PhysicalAddressOf(outputBuffer);
        descriptorLists[entry].sampleCount = OUTPUT_BYTES / 2;
        descriptorLists[entry].control = 0;
    }
    codecReport = CodecReport{};
    if (BringUpCodec(codecReport)) {
        codecReport.firstStuckWrites = WriteCodecSettings();
    } else {
        debug::output::Print("APU: the AC97 codec did not get ready in %u ms; running without sound\n",
                             static_cast<unsigned>(CODEC_READY_TIMEOUT / 1000));
    }
    if (!ResetBusMaster(busMaster.pcmOutControl) || !ResetBusMaster(busMaster.spdifControl))
        debug::output::Print("APU: an AC97 bus master reset did not finish\n");
    busMaster.pcmOutDescriptors = PhysicalAddressOf(descriptorLists);
    busMaster.pcmOutCurrentIndex = 0;
    busMaster.pcmOutLastValidIndex = 0;
    busMaster.spdifDescriptors = PhysicalAddressOf(descriptorLists + AC97_DESCRIPTORS);
    busMaster.spdifCurrentIndex = 0;
    busMaster.spdifLastValidIndex = 0;
    busMaster.mcpxControl = AC97_MCPX_OUTPUT;
}

const char *DescribeCodecFound(CodecFound found)
{
    switch (found) {
    case CodecFound::HELD_IN_RESET:
        return "cold";
    case CodecFound::RELEASED_NOT_READY:
        return "released but not ready (warm reset)";
    case CodecFound::RUNNING:
        return "running";
    }
    return "unknown";
}

// Called once the outputs run: watches the PCM output's position for a while (bus master registers only), writes the
// codec's settings a second time when it is ready (as the stock kernel's titles write them again long after the boot
// animation's first writes), and prints what the start found and did, for a console's serial log:
// "APU: codec cold|running|..., ready in N us, writes ok|..., PCM DMA moving yes|no (registers)".
void ConfirmOutput()
{
    Ac97BusMaster &busMaster = BusMaster();
    const uint8_t firstIndex = busMaster.pcmOutCurrentIndex;
    const uint16_t firstSamplesLeft = busMaster.pcmOutSamplesLeft;
    uint8_t index = firstIndex;
    uint16_t samplesLeft = firstSamplesLeft;
    bool moving = false;
    for (int sample = 0; sample < POSITION_SAMPLES; sample++) {
        std::this_thread::sleep_for(POSITION_SAMPLE_INTERVAL);
        index = busMaster.pcmOutCurrentIndex;
        samplesLeft = busMaster.pcmOutSamplesLeft;
        if (index != firstIndex || samplesLeft != firstSamplesLeft)
            moving = true;
    }
    const bool readyNow = CodecReady();
    if (readyNow)
        codecReport.secondStuckWrites = WriteCodecSettings();
    const CodecReport &report = codecReport;
    const char *writes = "ok";
    if (!report.ready && !readyNow)
        writes = "none (never ready)";
    else if (!report.ready)
        writes = "only the second pass (ready late)";
    else if (report.firstStuckWrites + report.secondStuckWrites > 0)
        writes = "made with the semaphore taken (written anyway)";
    // Two lines: the kernel's debug print cuts long ones.
    debug::output::Print("APU: codec %s, ready in %u us, writes %s, PCM DMA moving %s\n", DescribeCodecFound(report.found),
                         static_cast<unsigned>(report.readyMicroseconds), writes, moving ? "yes" : "no");
    debug::output::Print("APU: GLOB_CNT/GLOB_STA found %08x/%08x, released %08x/%08x, ready %08x/%08x, now %08x/%08x\n",
                         static_cast<unsigned>(report.controlFound), static_cast<unsigned>(report.statusFound),
                         static_cast<unsigned>(report.controlReleased), static_cast<unsigned>(report.statusReleased),
                         static_cast<unsigned>(report.controlReady), static_cast<unsigned>(report.statusReady),
                         static_cast<unsigned>(busMaster.globalControl), static_cast<unsigned>(busMaster.globalStatus));
    debug::output::Print("APU: semaphore taken %d+%d of 3+3 writes; PCM index %u -> %u, samples left %u -> %u over %d ms\n", report.firstStuckWrites,
                         report.secondStuckWrites, static_cast<unsigned>(firstIndex), static_cast<unsigned>(index),
                         static_cast<unsigned>(firstSamplesLeft), static_cast<unsigned>(samplesLeft),
                         static_cast<int>(POSITION_SAMPLES * POSITION_SAMPLE_INTERVAL.count()));
}

// The GP's output FIFO 0 is the AC97 output buffer, a page an entry. False when the PIO FIFO has no room.
bool SetUpGpOutput()
{
    WriteRegister(GP_FIFO_ENTRY_LIMIT, OUTPUT_BYTES / PAGE_SIZE - 1);
    WriteRegister(0x1148, OUTPUT_BYTES / PAGE_SIZE - 1);
    WriteRegister(GP_OUTPUT_FIFO0_BASE, 0);
    WriteRegister(GP_OUTPUT_FIFO0_END, OUTPUT_BYTES);
    for (uint32_t page = 0; page < OUTPUT_BYTES / PAGE_SIZE; page++) {
        gpFifoEntries[page].physicalAddress = PhysicalAddressOf(outputBuffer) + page * PAGE_SIZE;
        gpFifoEntries[page].lengthAndFormat = PAGE_SIZE;
        if (!WaitForPio(2))
            return false;
        WriteMethod(PIO_SET_CURRENT_OUTPUT_ENTRY, page);
        WriteMethod(PIO_SET_OUTPUT_ENTRY_ADDRESS, gpFifoEntries[page].physicalAddress);
    }
    if (!WaitForPio(2))
        return false;
    WriteMethod(PIO_SET_OUTPUT_BUFFER_BASE, 0);
    WriteMethod(PIO_SET_OUTPUT_BUFFER_LENGTH, OUTPUT_BYTES);
    // FIFO 0's positions reset by writing them back.
    for (uint32_t offset = 0x2000; offset <= 0x200C; offset += 4)
        WriteRegister(offset, ReadRegister(offset));
    return true;
}

// The HRTF submixes: left to mixbins 6 and 8, right to 7 and 9, which the DSP mixes to the outputs. False when the
// PIO FIFO has no room.
bool SetUpMixbins()
{
    uint32_t submixes = Field(0x0000001F, 6) | Field(0x00001F00, 8) | Field(0x001F0000, 7) | Field(0x1F000000, 9);
    if (!WaitForPio(2))
        return false;
    WriteMethod(PIO_SET_HRTF_SUBMIXES, submixes);
    WriteMethod(PIO_SET_HRTF_HEADROOM, 0);
    for (uint32_t bin = 0; bin < 32; bin++) {
        if (!WaitForPio(1))
            return false;
        WriteMethod(PIO_SET_SUBMIX_HEADROOM + bin * 4, bin < 31 ? 1 : 0);
    }
    return true;
}

// Puts the DSP program where the GP's boot loader reads it (scratch offset 0, two pages) and starts the GP, in the
// stock kernel's order: each output FIFO's current position set (FIFO 0's ahead of the AC97 outputs, the others' at
// their base), then the GP runs.
bool StartGp()
{
    static uint32_t opcodes[DSP_PROGRAM_WORDS];
    memset(opcodes, 0, sizeof(opcodes));
    ParseDspProgram(DSP_PROGRAM_TEXT, opcodes, DSP_PROGRAM_WORDS);
    if (!StartScratch())
        return false;
    WriteScratch(0, opcodes, sizeof(opcodes));
    // The stock audio library zeroes these two GP registers before each release (their meaning is not known).
    WriteRegister(GLOBAL_PROCESSOR + 0xFF00, 0);
    WriteRegister(GLOBAL_PROCESSOR + 0xFF04, 0);
    WriteRegister(GLOBAL_PROCESSOR + DSP_RESET, DSP_RESET_RELEASE);
    WriteRegister(GLOBAL_PROCESSOR + 0xFF10, 0x01);
    WriteRegister(GLOBAL_PROCESSOR + 0xFF14, 0xFF);
    for (uint32_t fifo = 0; fifo < GP_OUTPUT_FIFOS; fifo++) {
        uint32_t base = ReadRegister(GP_OUTPUT_FIFO0_BASE + fifo * GP_OUTPUT_FIFO_STRIDE);
        WriteRegister(GP_OUTPUT_FIFO0_CURRENT + fifo * GP_OUTPUT_FIFO_STRIDE, base + (fifo == 0 ? OUTPUT_WRITE_LEAD_BYTES : 0));
    }
    WriteRegister(GLOBAL_PROCESSOR + DSP_RESET, DSP_RESET_RELEASE | DSP_RESET_RUN);
    KeStallExecutionProcessor(DSP_SETTLE_MICROSECONDS);
    return true;
}

// Stops everything in the APU that reads or writes memory or interrupts, so that the memory can be freed or the next
// title can own it (HalReturnToFirmware does not reset the MCPX), as the nxdk fork's hal/audio XAudioShutdown does:
// the voice processor and the GP DSP stop, both AC97 bus masters are reset (bounded), stopped, their status cleared and
// their descriptor bases zeroed, and the interrupt and DPC go. Returns whether both bus masters finished their reset.
bool StopHardware()
{
    ResetProcessors();

    Ac97BusMaster &busMaster = BusMaster();
    bool pcmOutReset = ResetBusMaster(busMaster.pcmOutControl);
    bool spdifReset = ResetBusMaster(busMaster.spdifControl);
    // Stopped, with the status cleared, before the descriptor bases go.
    busMaster.pcmOutStatus = AC97_STATUS_CLEAR_ALL;
    busMaster.spdifStatus = AC97_STATUS_CLEAR_ALL;
    busMaster.pcmOutControl = 0;
    busMaster.spdifControl = 0;
    busMaster.pcmOutDescriptors = 0;
    busMaster.spdifDescriptors = 0;

    if (interruptConnected) {
        KeDisconnectInterrupt(&interrupt);
        KeRemoveQueueDpc(&dpc);
        interruptConnected = false;
    }
    if (shutdownRegistered) {
        HalRegisterShutdownNotification(&shutdownRegistration, FALSE);
        shutdownRegistered = false;
    }
    return pcmOutReset && spdifReset;
}

// The shutdown notification: the hardware stops before the console moves on. The memory stays allocated (the next
// title gets all of it anyway), so a thread of this title still using a voice touches no freed memory.
VOID NTAPI StopAtShutdown(PHAL_SHUTDOWN_REGISTRATION)
{
    // The kernel has taken the registration off its list before calling this.
    shutdownRegistered = false;
    users = 0;
    bool reset = StopHardware();
    debug::output::Print("APU: stopped before the console moves on%s\n", reset ? "" : " (an AC97 bus master reset did not finish)");
}

// The profiler's per-frame audio counts: the hardware voices in use and, when the DSP's idle figure can be read, its
// load (the instruction cycles a frame it did not spend waiting for the next one, of its cycle budget).
void ProvideProfileAudioStatistics(xodk::profile::AudioStatistics *statistics)
{
    PioSection section;
    uint32_t free = 0;
    for (uint32_t word : freeVoices)
        free += static_cast<uint32_t>(__builtin_popcount(word));
    statistics->voicesInUse = MAX_VOICES - free;
    statistics->voicesTotal = MAX_VOICES;
    EffectStatistics effects{};
    if (GetEffectStatistics(&effects) == Result::SUCCESS && effects.running && effects.idleCycles > 0 && effects.cycleBudget > 0) {
        uint32_t busy = effects.idleCycles <= effects.cycleBudget ? effects.cycleBudget - effects.idleCycles : 0;
        uint64_t permille = static_cast<uint64_t>(busy) * 1000 / effects.cycleBudget;
        statistics->dspLoadPermille = static_cast<uint32_t>(permille > 1000 ? 1000 : permille);
        statistics->dspLoadValid = 1;
    }
}

// Stops the APU and frees its memory.
void Stop()
{
    xodk::profile::SetAudioStatisticsProvider(nullptr);
    StopEffects();
    if (!StopHardware())
        debug::output::Print("APU: an AC97 bus master reset did not finish at stop\n");
    StopScratch();
    Free(descriptorLists);
    Free(outputBuffer);
    Free(hardwareVoices);
    Free(streamSegments);
    Free(notifiers);
    Free(bufferEntries);
    Free(gpFifoEntries);
    Free(hrtfTargets);
    Free(hrtfCurrents);
}

// The voice processor's methods of a start: its defaults, the GP's output and the mixbins, after the front end is
// clear of what the title before left. False when the front end stays at a trap or takes no methods; the debug output
// says which.
bool WriteStartMethods()
{
    TrapReport traps{};
    bool clear = ClearFrontEnd(traps);
    if (traps.released > 0) {
        debug::output::Print("APU: released %u front-end trap(s) the title before left; the last: control 0x%08x, method 0x%08x, parameter 0x%08x\n",
                             static_cast<unsigned>(traps.released), static_cast<unsigned>(traps.control), static_cast<unsigned>(traps.method),
                             static_cast<unsigned>(traps.parameter));
    }
    if (!clear) {
        debug::output::Print("APU: the front end did not come clear of the title before in %u ms (control 0x%08x, PIO free %u bytes)\n",
                             static_cast<unsigned>(FRONT_END_READY_TIMEOUT / 1000), static_cast<unsigned>(ReadRegister(FRONT_END_CONTROL)),
                             static_cast<unsigned>(ReadRegister(VOICE_PROCESSOR + PIO_FREE)));
        return false;
    }
    return WriteVoiceProcessorDefaults() && SetUpGpOutput() && SetUpMixbins();
}

// Starts the APU: its memory, the voice processor, the AC97 output, the GP DSP and the interrupt. TIMED_OUT when the
// voice processor takes no methods: the APU is stopped again and the debug output has the front end's state.
Result Start()
{
    freeIdleEntries.Alignment = 0;
    idleVoices.Alignment = 0;
    for (IdleVoice &entry : idleVoiceEntries)
        InterlockedPushEntrySList(&freeIdleEntries, &entry.link);
    if (!AllocateApuMemory()) {
        Stop();
        return Result::OUT_OF_MEMORY;
    }
    memset(freeVoices, 0xFF, sizeof(freeVoices));
    memset(startedVoices, 0, sizeof(startedVoices));
    for (uint32_t index = 0; index < NOTIFIER_COUNT; index++)
        notifiers[index].status = NOTIFICATION_IN_PROGRESS;
    // A voice on no list links to itself.
    for (uint32_t voice = 0; voice < MAX_VOICES; voice++)
        hardwareVoices[voice].pitch = voice;

    // Whatever state the kernel or the title before left the APU in.
    stuckPioReports = 0;
    ResetProcessors();
    SetUpVoiceProcessor();
    SetUpAc97();
    if (!WriteStartMethods()) {
        debug::output::Print("APU: not started: the voice processor takes no methods\n");
        Stop();
        return Result::TIMED_OUT;
    }
    if (!StartGp()) {
        Stop();
        return Result::OUT_OF_MEMORY;
    }

    // The setup engine and the bus masters run first; the handler is connected before the interrupt is enabled, last.
    WriteRegister(SOUND_ENGINE_CONTROL, 0x0000000F);
    BusMaster().spdifControl = AC97_BUS_MASTER_RUN;
    BusMaster().pcmOutControl = AC97_BUS_MASTER_RUN;
    KIRQL irql;
    ULONG vector = HalGetInterruptVector(APU_INTERRUPT_LINE, &irql);
    KeInitializeDpc(&dpc, RunDeferredWork, nullptr);
    KeInitializeInterrupt(&interrupt, ServiceInterrupt, nullptr, vector, irql, LevelSensitive, TRUE);
    interruptConnected = KeConnectInterrupt(&interrupt) != FALSE;
    WriteRegister(INTERRUPT_STATUS, 0xFFFFFFFF);
    WriteRegister(INTERRUPT_ENABLE, INTERRUPT_SOURCES | INTERRUPT_GLOBAL);
    shutdownRegistration.NotificationRoutine = StopAtShutdown;
    shutdownRegistration.Priority = 0;
    HalRegisterShutdownNotification(&shutdownRegistration, TRUE);
    shutdownRegistered = true;
    ConfirmOutput();
    if (!StartEffects())
        debug::output::Print("APU: the GP DSP's program did not start; no effects\n");
    xodk::profile::SetAudioStatisticsProvider(ProvideProfileAudioStatistics);
    return Result::SUCCESS;
}

}  // namespace

bool WaitForPio(uint32_t count)
{
    assert(count <= PIO_FIFO_WORDS);
    auto room = [count] {
        return ReadRegister(VOICE_PROCESSOR + PIO_FREE) >= count * 4;
    };
    if (WaitFor(room, PIO_ROOM_TIMEOUT, PIO_ROOM_POLL))
        return true;
    if (stuckPioReports < MAX_STUCK_PIO_REPORTS) {
        stuckPioReports++;
        debug::output::Print("APU: no room for %u words in the PIO FIFO in %u ms: free %u bytes, front end control 0x%08x, "
                             "trapped method 0x%08x, parameter 0x%08x, interrupt status 0x%08x\n",
                             static_cast<unsigned>(count), static_cast<unsigned>(PIO_ROOM_TIMEOUT / 1000),
                             static_cast<unsigned>(ReadRegister(VOICE_PROCESSOR + PIO_FREE)), static_cast<unsigned>(ReadRegister(FRONT_END_CONTROL)),
                             static_cast<unsigned>(ReadRegister(FRONT_END_TRAPPED_METHOD)),
                             static_cast<unsigned>(ReadRegister(FRONT_END_TRAPPED_PARAMETER)), static_cast<unsigned>(ReadRegister(INTERRUPT_STATUS)));
    }
    return false;
}

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::SUCCESS:
        return "done";
    case Result::OUT_OF_MEMORY:
        return "not enough contiguous memory";
    case Result::OUT_OF_VOICES:
        return "no free hardware voice";
    case Result::INVALID_PARAMETER:
        return "an argument is out of range";
    case Result::INVALID_STATE:
        return "not allowed in the voice's state";
    case Result::UNSUPPORTED:
        return "not supported for this voice";
    case Result::QUEUE_FULL:
        return "the stream already has two buffers queued";
    case Result::CHAIN_FULL:
        return "the effect chain is full";
    case Result::TIMED_OUT:
        return "the audio hardware did not take the change in time";
    }
    return "unknown result";
}

Result Acquire()
{
    if (users > 0) {
        users++;
        return Result::SUCCESS;
    }
    Result result = Start();
    if (result == Result::SUCCESS)
        users = 1;
    return result;
}

void Release()
{
    if (users == 0)
        return;
    users--;
    if (users == 0)
        Stop();
}

Result Initialize()
{
    return Acquire();
}

void Shutdown()
{
    Release();
}

}  // namespace xodk::audio::apu
