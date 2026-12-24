// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What a title finds when the title before it quick-rebooted with its hardware still running, and whether the title
// starts safely after it. A quick reboot (HalReturnToFirmware) resets neither the MCPX nor the NV2A, so audio, a video
// overlay or the GPU left running keep using pages that are free memory for the next title.
//
// The title relaunches itself and drives itself through one round for each thing left running:
//     control     nothing (what the kernel itself hands over)
//     audio       the APU with a looping hardware voice and both AC97 outputs running
//     overlay     a video overlay showing a picture from the title's memory
//     gpu flood   a thread drawing canvas frames without a pause
//     mode set    a quick reboot while another thread is inside video::SetMode
// A round is two runs. The LEAVER run starts the round's activity, takes the SDK's shutdown notifications off the
// kernel's list (they would stop the hardware, as XODK titles do when they leave) and quick-reboots without the exit
// steps. The FINDER run records each device's registers three times (in an early initializer that runs before the
// start-up's own, in a static constructor and in main), claims and fills fresh memory and checks it a second later,
// then starts the SDK's audio and the canvas (720p where the console offers it) with a timeout around each and counts
// vertical blanks and frames for five seconds. It then leaves cleanly into the next round's leaver.
//
// The start-up's stop of inherited hardware (src/runtime/c/start_up.cpp, xodk_stop_inherited_hardware) is on, off, or
// on for every round and then off for every round, by the build's EARLY_RESET (yes, no, both; the Makefile). The
// earliest look is always the hardware as the kernel handed it over; with the stop on, the later looks show it stopped.
//
// Each line goes to the debug output and to inherited_hardware_log.txt in the title's folder, which outlives a hang:
//     inherited_hardware: INFO <text>
//     inherited_hardware: PASS|FAIL <check> (<detail>)
//     inherited_hardware: done, P passed, F failed
// "INFO about to ..." comes before each step that may hang, so the last line of a hung run names the step.

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numbers>
#include <thread>
#include <xodk.hpp>
#include <xodk/console/kernel.h>

namespace apu = xodk::audio::apu;
namespace canvas = xodk::graphics::canvas;
namespace gpu = xodk::graphics::gpu;
namespace video = xodk::graphics::video;
using Clock = std::chrono::steady_clock;

// The start-up's switch (src/runtime/c/start_up.cpp): this definition replaces the SDK's, and the earliest initializer
// below sets it for the run.
extern "C" int xodk_stop_inherited_hardware = 1;

namespace {

// --- The rounds and the data one run hands the next

enum class Kind : uint32_t {
    CONTROL,
    AUDIO,
    OVERLAY,
    GPU_FLOOD,
    MODE_SET,
    COUNT,
};

enum class Role : uint32_t {
    LEAVER,
    FINDER,
};

constexpr const char *KIND_NAMES[] = {"control", "audio", "overlay", "gpu flood", "mode set"};
static_assert(std::size(KIND_NAMES) == static_cast<size_t>(Kind::COUNT));

// The build's EARLY_RESET: the start-up's stop on (1), off (0), or every round with it on and then with it off (2).
#ifndef EARLY_RESET_MODE
#define EARLY_RESET_MODE 1
#endif
constexpr bool RUNS_BOTH_MODES = EARLY_RESET_MODE == 2;
// The build's ROUNDS: how many rounds a run does, from the control round on (2 ends after the audio round).
#ifndef ROUND_COUNT
#define ROUND_COUNT 5
#endif
constexpr uint32_t ROUNDS = ROUND_COUNT;
static_assert(ROUNDS >= 1 && ROUNDS <= static_cast<uint32_t>(Kind::COUNT));
// The build's FIRST_ROUND: the round a run starts with, counted from 1 (4 starts with the gpu flood round).
#ifndef FIRST_ROUND_NUMBER
#define FIRST_ROUND_NUMBER 1
#endif
constexpr uint32_t FIRST_ROUND = FIRST_ROUND_NUMBER - 1;
static_assert(FIRST_ROUND < ROUNDS);
// The build's REPEAT: how many times a run goes through its rounds.
#ifndef REPEAT_COUNT
#define REPEAT_COUNT 1
#endif
constexpr uint32_t REPEATS = REPEAT_COUNT;
static_assert(REPEATS >= 1);
constexpr uint32_t FIRST_RESET_SETTING = EARLY_RESET_MODE == 0 ? 0 : 1;

// A range of physical memory the leaver's hardware was left using, for the finder to claim.
struct MemoryRange {
    uint32_t address;
    uint32_t bytes;
};

constexpr size_t MAXIMUM_RANGES = 4;

struct RunData {
    char mark[24];
    Role role;
    Kind kind;
    uint32_t resetOn;  // the start-up's stop of inherited hardware, for this run
    int32_t passed;
    int32_t failed;
    uint32_t rangeCount;
    MemoryRange ranges[MAXIMUM_RANGES];
    uint32_t pass;  // which time through the rounds this is, from 0
};

constexpr char MARK[24] = "inherited_hardware run";

// This run's data: the first run's own, or what the run before handed over (read by the earliest initializer).
RunData run{};
bool handedOver = false;

// --- The devices' registers

constexpr uintptr_t AC97_BUS_MASTER = 0xFEC00100;
constexpr uintptr_t APU = 0xFE800000;
constexpr uintptr_t GPU = 0xFD000000;

enum class Device : uint8_t {
    AC97,
    APU,
    OVERLAY,
    FIFO,
    GRAPHICS,
    DISPLAY,
    TILES,
    COUNT,
};

constexpr const char *DEVICE_NAMES[] = {"AC97", "APU", "PVIDEO", "PFIFO", "PGRAPH/PMC", "PCRTC", "PFB tiles"};
static_assert(std::size(DEVICE_NAMES) == static_cast<size_t>(Device::COUNT));

struct RegisterEntry {
    Device device;
    const char *name;
    uintptr_t address;
    uint8_t bytes;
};

// The registers recorded, by their index in REGISTERS.
enum class Register : size_t {
    PCM_OUT_CONTROL,
    PCM_OUT_STATUS,
    PCM_OUT_DESCRIPTORS,
    PCM_OUT_INDEX,
    SPDIF_CONTROL,
    SPDIF_STATUS,
    SPDIF_DESCRIPTORS,
    SPDIF_INDEX,
    PCM_IN_CONTROL,
    PCM_IN_STATUS,
    MICROPHONE_CONTROL,
    MICROPHONE_STATUS,
    AC97_GLOBAL_CONTROL,
    AC97_GLOBAL_STATUS,
    APU_INTERRUPT_ENABLE,
    APU_FRONT_END_CONTROL,
    APU_SOUND_ENGINE_CONTROL,
    APU_SAMPLE_COUNT,
    APU_SAMPLE_COUNT_LATER,
    APU_VOICE_ARRAY,
    APU_TOP_VOICE_2D,
    APU_INTERRUPT_STATUS,
    APU_TRAPPED_METHOD,
    APU_TRAPPED_PARAMETER,
    APU_PIO_FREE,
    OVERLAY_INTERRUPT_ENABLE,
    OVERLAY_BUFFER,
    OVERLAY_BASE,
    OVERLAY_LIMIT,
    OVERLAY_OFFSET,
    OVERLAY_SIZE_IN,
    OVERLAY_POINT_OUT,
    OVERLAY_SIZE_OUT,
    OVERLAY_FORMAT,
    FIFO_INTERRUPT,
    FIFO_INTERRUPT_ENABLE,
    FIFO_CACHES,
    FIFO_MODE,
    FIFO_PUSH0,
    FIFO_PUSH1,
    FIFO_STATUS,
    FIFO_DMA_PUSH,
    FIFO_DMA_PUT,
    FIFO_DMA_GET,
    FIFO_PULL0,
    MASTER_INTERRUPT,
    MASTER_INTERRUPT_ENABLE,
    MASTER_ENABLE,
    GRAPHICS_INTERRUPT,
    GRAPHICS_INTERRUPT_ENABLE,
    GRAPHICS_STATUS,
    GRAPHICS_FIFO,
    DISPLAY_INTERRUPT,
    DISPLAY_INTERRUPT_ENABLE,
    DISPLAY_START,
    DISPLAY_CONFIG,
    TILE_0,
    TILE_0_LIMIT,
    TILE_0_PITCH,
    TILE_1,
    TILE_1_LIMIT,
    TILE_1_PITCH,
    TILE_1_COMPRESSION,
    TILE_2,
    TILE_3,
    COUNT,
};

// AC97: a bus master's control (bit 0 run, bit 1 reset), status (bit 0 halted), descriptor list base and current index,
// for PCM out, S/PDIF and the two inputs. APU: the interrupt enable, the front end's control (its method mode in bits
// 5-7: 0 free running), the setup engine's control (its mode in bits 3-4: 0 off), the global sample count read twice
// (it advances while the voice processor runs), the voice array's address and the first voice of the 2D list. PVIDEO:
// the buffers in use (bits 0 and 4) and the overlay's memory and geometry. PFIFO: reassignment (CACHES), cache 1's
// pusher (PUSH0), channel and mode (PUSH1), status (bit 4 empty), DMA pusher (bit 0 on, bit 4 busy), put and get, and
// puller (PULL0). PGRAPH's status is 0 when idle. PCRTC: the vertical blank interrupt and the framebuffer on screen.
// PFB: the framebuffer tiles, an address (bit 0 valid, bit 1 a depth tile), a last byte and a pitch each, and tile 1's
// depth compression (bit 31 on).
constexpr RegisterEntry REGISTERS[] = {
    {Device::AC97, "pcm_out control", AC97_BUS_MASTER + 0x1B, 1},
    {Device::AC97, "status", AC97_BUS_MASTER + 0x16, 1},
    {Device::AC97, "descriptors", AC97_BUS_MASTER + 0x10, 4},
    {Device::AC97, "index", AC97_BUS_MASTER + 0x14, 1},
    {Device::AC97, "spdif control", AC97_BUS_MASTER + 0x7B, 1},
    {Device::AC97, "status", AC97_BUS_MASTER + 0x76, 1},
    {Device::AC97, "descriptors", AC97_BUS_MASTER + 0x70, 4},
    {Device::AC97, "index", AC97_BUS_MASTER + 0x74, 1},
    {Device::AC97, "pcm_in control", AC97_BUS_MASTER + 0x0B, 1},
    {Device::AC97, "status", AC97_BUS_MASTER + 0x06, 1},
    {Device::AC97, "microphone control", AC97_BUS_MASTER + 0x2B, 1},
    {Device::AC97, "status", AC97_BUS_MASTER + 0x26, 1},
    {Device::AC97, "global control", AC97_BUS_MASTER + 0x2C, 4},
    {Device::AC97, "global status", AC97_BUS_MASTER + 0x30, 4},
    {Device::APU, "interrupt enable", APU + 0x1004, 4},
    {Device::APU, "front end control", APU + 0x1100, 4},
    {Device::APU, "setup engine control", APU + 0x2000, 4},
    {Device::APU, "sample count", APU + 0x200C, 4},
    {Device::APU, "sample count again", APU + 0x200C, 4},
    {Device::APU, "voice array", APU + 0x202C, 4},
    {Device::APU, "top 2D voice", APU + 0x2054, 4},
    {Device::APU, "interrupt status", APU + 0x1000, 4},
    {Device::APU, "trapped method", APU + 0x1300, 4},
    {Device::APU, "trapped parameter", APU + 0x1304, 4},
    {Device::APU, "PIO free", APU + 0x20010, 4},
    {Device::OVERLAY, "interrupt enable", GPU + 0x8140, 4},
    {Device::OVERLAY, "buffer", GPU + 0x8700, 4},
    {Device::OVERLAY, "base", GPU + 0x8900, 4},
    {Device::OVERLAY, "limit", GPU + 0x8908, 4},
    {Device::OVERLAY, "offset", GPU + 0x8920, 4},
    {Device::OVERLAY, "size in", GPU + 0x8928, 4},
    {Device::OVERLAY, "point out", GPU + 0x8948, 4},
    {Device::OVERLAY, "size out", GPU + 0x8950, 4},
    {Device::OVERLAY, "format", GPU + 0x8958, 4},
    {Device::FIFO, "interrupt", GPU + 0x2100, 4},
    {Device::FIFO, "interrupt enable", GPU + 0x2140, 4},
    {Device::FIFO, "caches", GPU + 0x2500, 4},
    {Device::FIFO, "mode", GPU + 0x2504, 4},
    {Device::FIFO, "push0", GPU + 0x3200, 4},
    {Device::FIFO, "push1", GPU + 0x3204, 4},
    {Device::FIFO, "status", GPU + 0x3214, 4},
    {Device::FIFO, "dma push", GPU + 0x3220, 4},
    {Device::FIFO, "dma put", GPU + 0x3240, 4},
    {Device::FIFO, "dma get", GPU + 0x3244, 4},
    {Device::FIFO, "pull0", GPU + 0x3250, 4},
    {Device::GRAPHICS, "master interrupt", GPU + 0x100, 4},
    {Device::GRAPHICS, "master interrupt enable", GPU + 0x140, 4},
    {Device::GRAPHICS, "master enable", GPU + 0x200, 4},
    {Device::GRAPHICS, "graphics interrupt", GPU + 0x400100, 4},
    {Device::GRAPHICS, "graphics interrupt enable", GPU + 0x400140, 4},
    {Device::GRAPHICS, "graphics status", GPU + 0x400700, 4},
    {Device::GRAPHICS, "graphics fifo", GPU + 0x400720, 4},
    {Device::DISPLAY, "interrupt", GPU + 0x600100, 4},
    {Device::DISPLAY, "interrupt enable", GPU + 0x600140, 4},
    {Device::DISPLAY, "start", GPU + 0x600800, 4},
    {Device::DISPLAY, "config", GPU + 0x600804, 4},
    {Device::TILES, "tile 0", GPU + 0x100240, 4},
    {Device::TILES, "limit", GPU + 0x100244, 4},
    {Device::TILES, "pitch", GPU + 0x100248, 4},
    {Device::TILES, "tile 1", GPU + 0x100250, 4},
    {Device::TILES, "limit", GPU + 0x100254, 4},
    {Device::TILES, "pitch", GPU + 0x100258, 4},
    {Device::TILES, "depth compression", GPU + 0x100304, 4},
    {Device::TILES, "tile 2", GPU + 0x100260, 4},
    {Device::TILES, "tile 3", GPU + 0x100270, 4},
};
static_assert(std::size(REGISTERS) == static_cast<size_t>(Register::COUNT));

volatile uint32_t &Word(uintptr_t address)
{
    return *reinterpret_cast<volatile uint32_t *>(address);
}

// When the registers are recorded.
enum class Look : size_t {
    EARLIEST,     // the title's earliest initializer, before the start-up's own
    CONSTRUCTOR,  // a static constructor, on main's thread
    MAIN,         // the start of main
    COUNT,
};

constexpr const char *LOOK_NAMES[] = {"earliest initializer", "static constructor", "main"};

struct Snapshot {
    uint32_t values[static_cast<size_t>(Register::COUNT)];
};

Snapshot snapshots[static_cast<size_t>(Look::COUNT)];

// Records every register. It uses no memory but the snapshot's, so that it can run before the heap exists.
void TakeSnapshot(Look look)
{
    Snapshot &snapshot = snapshots[static_cast<size_t>(look)];
    for (size_t index = 0; index < std::size(REGISTERS); index++) {
        const RegisterEntry &entry = REGISTERS[index];
        if (entry.bytes == 1)
            snapshot.values[index] = *reinterpret_cast<volatile uint8_t *>(entry.address);
        else
            snapshot.values[index] = Word(entry.address);
    }
}

uint32_t ValueOf(const Snapshot &snapshot, Register which)
{
    return snapshot.values[static_cast<size_t>(which)];
}

// The earliest initializer: the run's data from the kernel's launch data page, the start-up's switch set from it, and
// the first look at the devices. The start-up's own stop is in .CRT$XXD, after this.
void StartEarliest()
{
    run.role = Role::LEAVER;
    run.kind = static_cast<Kind>(FIRST_ROUND);
    run.resetOn = FIRST_RESET_SETTING;
    if (LaunchDataPage != nullptr && memcmp(LaunchDataPage->LaunchData, MARK, sizeof(MARK)) == 0) {
        memcpy(&run, LaunchDataPage->LaunchData, sizeof(run));
        handedOver = true;
    }
    xodk_stop_inherited_hardware = static_cast<int>(run.resetOn);
    TakeSnapshot(Look::EARLIEST);
}

__attribute__((section(".CRT$XXB"), used)) void (*const startEarliest)() = StartEarliest;

// The look from a static constructor.
struct ConstructorLook {
    ConstructorLook()
    {
        TakeSnapshot(Look::CONSTRUCTOR);
    }
};

const ConstructorLook constructorLook;

// Whether a snapshot shows each kind of activity still running. The APU's sample count is no sign of it: xemu's
// advances with nothing running.
bool AudioRuns(const Snapshot &snapshot)
{
    bool outputs = ((ValueOf(snapshot, Register::PCM_OUT_CONTROL) | ValueOf(snapshot, Register::SPDIF_CONTROL)) & 1) != 0;
    bool setupEngine = (ValueOf(snapshot, Register::APU_SOUND_ENGINE_CONTROL) & 0x18) != 0;
    return outputs || setupEngine;
}

bool OverlayShows(const Snapshot &snapshot)
{
    return (ValueOf(snapshot, Register::OVERLAY_BUFFER) & 0x11) != 0;
}

// A cache that holds methods counts only while the puller is on to hand them to the 3D engine.
bool GpuRuns(const Snapshot &snapshot)
{
    bool pusher = (ValueOf(snapshot, Register::FIFO_DMA_PUSH) & 0x11) != 0;
    bool cacheHoldsMethods = (ValueOf(snapshot, Register::FIFO_STATUS) & 0x10) == 0;
    bool puller = (ValueOf(snapshot, Register::FIFO_PULL0) & 1) != 0;
    bool engineBusy = ValueOf(snapshot, Register::GRAPHICS_STATUS) != 0;
    return pusher || (puller && cacheHoldsMethods) || engineBusy;
}

// --- The log and the checks

constexpr char LOG_FILE[] = "D:\\inherited_hardware_log.txt";

void Log(const char *format, ...) __attribute__((format(printf, 1, 2)));

void Log(const char *format, ...)
{
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    xodk::debug::output::Print("inherited_hardware: %s\n", line);
    if (FILE *file = std::fopen(LOG_FILE, "a")) {
        std::fprintf(file, "inherited_hardware: %s\n", line);
        std::fclose(file);
    }
}

void Report(bool success, const char *check, const char *detail)
{
    if (success)
        run.passed++;
    else
        run.failed++;
    Log("%s %s (%s)", success ? "PASS" : "FAIL", check, detail);
}

// The label of this run's lines: the round and the start-up's setting.
const char *RoundLabel()
{
    static char label[80];
    if (REPEATS > 1) {
        std::snprintf(label, sizeof(label), "%s, start-up stop %s, pass %lu", KIND_NAMES[static_cast<size_t>(run.kind)],
                      run.resetOn != 0 ? "on" : "off", static_cast<unsigned long>(run.pass + 1));
    } else {
        std::snprintf(label, sizeof(label), "%s, start-up stop %s", KIND_NAMES[static_cast<size_t>(run.kind)], run.resetOn != 0 ? "on" : "off");
    }
    return label;
}

// One line a device for each look.
void LogSnapshots()
{
    for (size_t look = 0; look < static_cast<size_t>(Look::COUNT); look++) {
        for (size_t device = 0; device < static_cast<size_t>(Device::COUNT); device++) {
            char line[480];
            size_t length = 0;
            for (size_t index = 0; index < std::size(REGISTERS) && length < sizeof(line); index++) {
                const RegisterEntry &entry = REGISTERS[index];
                if (static_cast<size_t>(entry.device) != device)
                    continue;
                length += static_cast<size_t>(std::snprintf(line + length, sizeof(line) - length, entry.bytes == 1 ? " %s 0x%02lX" : " %s 0x%08lX",
                                                            entry.name, static_cast<unsigned long>(snapshots[look].values[index])));
            }
            Log("INFO [%s] %s, %s:%s", RoundLabel(), LOOK_NAMES[look], DEVICE_NAMES[device], line);
        }
    }
}

// --- Leaving

// The title's own notification, which only finds the kernel's list.
VOID NTAPI IgnoreShutdown(PHAL_SHUTDOWN_REGISTRATION)
{
    // Nothing to stop: the title leaves its hardware running on purpose.
}

HAL_SHUTDOWN_REGISTRATION ownRegistration;

// Takes every shutdown notification off the kernel's list, as a title that registers none leaves: the SDK's would stop
// the APU and the GPU. The kernel keeps the list in priority order, highest first, so a registration at the highest
// priority is the first entry and the entry before it is the list's head; the others follow up to the head. Returns
// how many it took off, or -1 when the list is not laid out that way (nothing is taken off then).
int RemoveShutdownNotifications()
{
    constexpr int MAXIMUM_REGISTRATIONS = 16;
    ownRegistration.NotificationRoutine = IgnoreShutdown;
    ownRegistration.Priority = 0x7FFFFFFF;
    HalRegisterShutdownNotification(&ownRegistration, TRUE);
    PLIST_ENTRY head = ownRegistration.ListEntry.Blink;
    if (head == nullptr || head->Flink != &ownRegistration.ListEntry) {
        HalRegisterShutdownNotification(&ownRegistration, FALSE);
        return -1;
    }
    PHAL_SHUTDOWN_REGISTRATION others[MAXIMUM_REGISTRATIONS];
    int count = 0;
    for (PLIST_ENTRY entry = ownRegistration.ListEntry.Flink; entry != head && count < MAXIMUM_REGISTRATIONS; entry = entry->Flink)
        others[count++] = CONTAINING_RECORD(entry, HAL_SHUTDOWN_REGISTRATION, ListEntry);
    for (int index = 0; index < count; index++)
        HalRegisterShutdownNotification(others[index], FALSE);
    HalRegisterShutdownNotification(&ownRegistration, FALSE);
    return count;
}

// Puts next into the kernel's launch data page with this title as the one to start. False without memory for a page.
bool WriteLaunchPage(const RunData &next)
{
    PLAUNCH_DATA_PAGE page = LaunchDataPage;
    if (page == nullptr) {
        page = static_cast<PLAUNCH_DATA_PAGE>(MmAllocateContiguousMemory(sizeof(LAUNCH_DATA_PAGE)));
        if (page == nullptr)
            return false;
    }
    // Kept across the quick reboot before the kernel is told of it.
    MmPersistContiguousMemory(page, sizeof(LAUNCH_DATA_PAGE), TRUE);
    memset(page, 0, sizeof(LAUNCH_DATA_PAGE));
    page->Header.dwLaunchDataType = LDT_TITLE;
    page->Header.dwTitleId = xodk::title::GetTitleId();
    // The launch path is the image's device folder and its file name, with a ';' between them.
    size_t length = XeImageFileName->Length;
    if (length >= sizeof(page->Header.szLaunchPath))
        return false;
    memcpy(page->Header.szLaunchPath, XeImageFileName->Buffer, length);
    char *lastSeparator = strrchr(page->Header.szLaunchPath, '\\');
    if (lastSeparator == nullptr)
        return false;
    *lastSeparator = ';';
    memcpy(page->LaunchData, &next, sizeof(next));
    LaunchDataPage = page;
    return true;
}

RunData MakeRunData(Role role, Kind kind, uint32_t resetOn)
{
    RunData next{};
    memcpy(next.mark, MARK, sizeof(MARK));
    next.role = role;
    next.kind = kind;
    next.resetOn = resetOn;
    next.pass = run.pass;
    next.passed = run.passed;
    next.failed = run.failed;
    return next;
}

// Quick-reboots into next with everything left as it runs: no exit steps, no shutdown notifications.
[[noreturn]] void RebootWithoutStopping(const RunData &next)
{
    int removed = RemoveShutdownNotifications();
    if (removed < 0)
        Log("INFO [%s] the shutdown notifications could not be taken off: the SDK stops its hardware at the reboot", RoundLabel());
    else
        Log("INFO [%s] took %d shutdown notifications off; quick reboot with the hardware running", RoundLabel(), removed);
    if (!WriteLaunchPage(next))
        Log("FAIL [%s] the launch data page (no memory, or no path): the next run starts over", RoundLabel());
    HalReturnToFirmware(HalQuickRebootRoutine);
}

[[noreturn]] void StayForever()
{
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}

// Leaves cleanly (exit steps, shutdown notifications) into next.
[[noreturn]] void LaunchCleanly(const RunData &next)
{
    static std::array<uint8_t, xodk::title::LAUNCH_DATA_BYTES> data{};
    memcpy(data.data(), &next, sizeof(next));
    char path[300];
    bool launched = xodk::title::GetImagePath(path, sizeof(path)) && xodk::title::LaunchTitle(path, data.data());
    Report(launched, "the clean relaunch into the next round", "LaunchTitle returned");
    Log("done, %d passed, %d failed", static_cast<int>(run.passed), static_cast<int>(run.failed));
    StayForever();
}

// --- The leavers

constexpr uint32_t PHYSICAL_ADDRESS_MASK = 0x0FFFFFFF;

void AddRange(RunData &next, uint32_t address, uint32_t bytes)
{
    if (next.rangeCount < MAXIMUM_RANGES && address != 0)
        next.ranges[next.rangeCount++] = MemoryRange{address & PHYSICAL_ADDRESS_MASK, bytes};
}

constexpr uint32_t SAMPLE_RATE = 48000;
// A second of a 220 Hz tone; it stays in memory while a voice plays it.
std::array<int16_t, SAMPLE_RATE> tone;
apu::Voice toneVoice;
// Whether StartTone started the APU and created the voice: only then is there anything to stop.
bool toneCreated = false;

// Starts the APU and a looping voice; false with the reason in detail.
bool StartTone(char *detail, size_t size)
{
    for (size_t index = 0; index < tone.size(); index++)
        tone[index] = static_cast<int16_t>(4000.0f * std::sin(2.0f * std::numbers::pi_v<float> * 220.0f * static_cast<float>(index) / SAMPLE_RATE));
    apu::Result started = apu::Initialize();
    if (started != apu::Result::SUCCESS) {
        std::snprintf(detail, size, "apu::Initialize: %s", apu::DescribeResult(started));
        return false;
    }
    if (apu::CreateVoice(toneVoice, {SAMPLE_RATE, 1, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}) != apu::Result::SUCCESS) {
        std::snprintf(detail, size, "CreateVoice failed");
        apu::Shutdown();
        return false;
    }
    toneCreated = true;
    static const apu::Buffer buffer{tone.data(), static_cast<uint32_t>(tone.size() * sizeof(int16_t))};
    bool playing = apu::SubmitBuffer(toneVoice, buffer) == apu::Result::SUCCESS && apu::SetLooping(toneVoice, true) == apu::Result::SUCCESS
                   && apu::StartVoice(toneVoice) == apu::Result::SUCCESS;
    uint32_t before = apu::GetPlaybackOffset(toneVoice);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    uint32_t after = apu::GetPlaybackOffset(toneVoice);
    std::snprintf(detail, size, "voice position %lu -> %lu in 200 ms", static_cast<unsigned long>(before), static_cast<unsigned long>(after));
    return playing && before != after;
}

// The APU playing: the voice processor writes its voices' state into the voice array every frame.
void LeaveAudio(RunData &next)
{
    char detail[128];
    bool started = StartTone(detail, sizeof(detail));
    Log("INFO [%s] leaver: audio %s (%s)", RoundLabel(), started ? "plays" : "did not start", detail);
    // The voice array: 256 voices of 128 bytes.
    AddRange(next, Word(APU + 0x202C), 256 * 128);
}

// The overlay's registers for buffer 0 (the nouveau driver's NV10 overlay names them): the picture's memory as a base,
// a limit and an offset, its size, the first texel, the scale steps in 12.20 fixed point, where and how large it shows,
// the format (the pitch, bit 16 for YUY2 byte order, bit 20 to show it only on the colour key), and the two controls.
constexpr uintptr_t OVERLAY_LUMINANCE = GPU + 0x8910;
constexpr uintptr_t OVERLAY_CHROMINANCE = GPU + 0x8918;
constexpr uintptr_t OVERLAY_BUFFER = GPU + 0x8700;
constexpr uintptr_t OVERLAY_STOP = GPU + 0x8704;
constexpr uintptr_t OVERLAY_BASE = GPU + 0x8900;
constexpr uintptr_t OVERLAY_LIMIT = GPU + 0x8908;
constexpr uintptr_t OVERLAY_OFFSET = GPU + 0x8920;
constexpr uintptr_t OVERLAY_SIZE_IN = GPU + 0x8928;
constexpr uintptr_t OVERLAY_POINT_IN = GPU + 0x8930;
constexpr uintptr_t OVERLAY_DS_DX = GPU + 0x8938;
constexpr uintptr_t OVERLAY_DT_DY = GPU + 0x8940;
constexpr uintptr_t OVERLAY_POINT_OUT = GPU + 0x8948;
constexpr uintptr_t OVERLAY_SIZE_OUT = GPU + 0x8950;
constexpr uintptr_t OVERLAY_FORMAT = GPU + 0x8958;
constexpr uint32_t OVERLAY_FORMAT_YUY2 = 1u << 16;
constexpr uint32_t OVERLAY_WIDTH = 320;
constexpr uint32_t OVERLAY_HEIGHT = 240;
constexpr uint32_t OVERLAY_PITCH = OVERLAY_WIDTH * 2;

// A 320 x 240 overlay of vertical bars in the middle of a 640 x 480 screen, from a block of the title's memory.
void LeaveOverlay(RunData &next)
{
    if (!video::SetMode(640, 480, 32, video::DEFAULT_REFRESH_HZ)) {
        Log("INFO [%s] leaver: no 640 x 480 mode; no overlay", RoundLabel());
        return;
    }
    // A page more than the picture, so the limit lies beyond its last byte.
    uint32_t bytes = OVERLAY_PITCH * OVERLAY_HEIGHT + 4096;
    auto *picture = static_cast<uint8_t *>(MmAllocateContiguousMemoryEx(bytes, 0, 0xFFFFFFFF, 4096, PAGE_READWRITE));
    if (picture == nullptr) {
        Log("INFO [%s] leaver: no memory for the overlay's picture", RoundLabel());
        return;
    }
    for (uint32_t y = 0; y < OVERLAY_HEIGHT; y++) {
        for (uint32_t x = 0; x < OVERLAY_WIDTH; x += 2) {
            uint8_t *pair = picture + y * OVERLAY_PITCH + x * 2;
            uint32_t bar = x / 40;
            pair[0] = static_cast<uint8_t>(40 + bar * 25);
            pair[1] = static_cast<uint8_t>(bar * 32);
            pair[2] = static_cast<uint8_t>(40 + bar * 25);
            pair[3] = static_cast<uint8_t>(255 - bar * 32);
        }
    }
    uint32_t address = static_cast<uint32_t>(MmGetPhysicalAddress(picture));
    Word(OVERLAY_LUMINANCE) = 0x00001000;
    Word(OVERLAY_CHROMINANCE) = 0x00001000;
    Word(OVERLAY_BASE) = 0;
    Word(OVERLAY_LIMIT) = address + bytes - 1;
    Word(OVERLAY_OFFSET) = address;
    Word(OVERLAY_SIZE_IN) = (OVERLAY_HEIGHT << 16) | OVERLAY_WIDTH;
    Word(OVERLAY_POINT_IN) = 0;
    Word(OVERLAY_DS_DX) = 1u << 20;
    Word(OVERLAY_DT_DY) = 1u << 20;
    Word(OVERLAY_POINT_OUT) = (120u << 16) | 160u;
    Word(OVERLAY_SIZE_OUT) = (OVERLAY_HEIGHT << 16) | OVERLAY_WIDTH;
    Word(OVERLAY_FORMAT) = OVERLAY_PITCH | OVERLAY_FORMAT_YUY2;
    Word(OVERLAY_STOP) = 0;
    Word(OVERLAY_BUFFER) = 1;
    Log("INFO [%s] leaver: overlay on, picture at 0x%08lX, buffer register 0x%08lX", RoundLabel(), static_cast<unsigned long>(address),
        static_cast<unsigned long>(Word(OVERLAY_BUFFER)));
    AddRange(next, address, bytes);
}

std::atomic<int> floodFrames{0};
std::atomic<bool> floodReady{false};

// Canvas frames of a few hundred rectangles each, without a pause, until the reboot.
void DrawFlood()
{
    if (!canvas::Open()) {
        floodReady = true;
        return;
    }
    uint32_t seed = 12345;
    for (;;) {
        for (int index = 0; index < 300; index++) {
            seed = seed * 1664525 + 1013904223;
            canvas::Rect box{static_cast<float>(seed >> 23), static_cast<float>((seed >> 12) & 0x1FF), 96.0f, 96.0f};
            canvas::Colour colour{static_cast<float>(seed & 0xFF) / 255.0f, static_cast<float>((seed >> 8) & 0xFF) / 255.0f, 0.5f, 1.0f};
            canvas::FillRects(&box, 1, colour, canvas::Blend::NONE);
        }
        canvas::Present();
        floodFrames++;
        floodReady = true;
    }
}

// The GPU drawing: the pusher reads the push buffer and the 3D engine writes the framebuffers.
void LeaveGpuFlood(RunData &next)
{
    std::thread(DrawFlood).detach();
    auto deadline = Clock::now() + std::chrono::seconds(10);
    while (!floodReady && Clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    if (gpu::IsAcquired()) {
        auto bytes = static_cast<uint32_t>(gpu::GetFramebufferBytes());
        // The framebuffers are one block that starts at the lowest of the buffers.
        uintptr_t front = reinterpret_cast<uintptr_t>(gpu::GetFrontBuffer());
        uintptr_t back = reinterpret_cast<uintptr_t>(gpu::GetBackBuffer());
        AddRange(next, static_cast<uint32_t>(front < back ? front : back), bytes);
    }
    Log("INFO [%s] leaver: %d canvas frames so far, the flood goes on (GPU %s)", RoundLabel(), floodFrames.load(),
        gpu::IsAcquired() ? "running" : "not started");
}

std::atomic<int> modeSetCalls{0};

// Mode sets one after the other, 640 x 480 and 1280 x 720 in turn, until the reboot.
void SetModes()
{
    for (;;) {
        modeSetCalls++;
        static_cast<void>(video::SetMode(640, 480, 32, video::DEFAULT_REFRESH_HZ));
        modeSetCalls++;
        static_cast<void>(video::SetMode(1280, 720, 32, video::DEFAULT_REFRESH_HZ));
    }
}

// A quick reboot some milliseconds into a mode set: the delay comes from the tick count, so runs differ.
void LeaveModeSet()
{
    std::thread(SetModes).detach();
    auto deadline = Clock::now() + std::chrono::seconds(10);
    while (modeSetCalls < 3 && Clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    int seen = modeSetCalls;
    while (modeSetCalls == seen && Clock::now() < deadline) {
        // Waits, without sleeping, for the thread to enter its next mode set.
    }
    constexpr uint32_t DELAYS_MICROSECONDS[] = {200, 1000, 3000, 6000, 10000, 15000, 25000, 40000};
#ifdef MODE_SET_DELAY_MICROSECONDS
    uint32_t delay = MODE_SET_DELAY_MICROSECONDS;
#else
    uint32_t delay = DELAYS_MICROSECONDS[KeTickCount % std::size(DELAYS_MICROSECONDS)];
#endif
    KeStallExecutionProcessor(delay);
    Log("INFO [%s] leaver: quick reboot %lu us into mode set %d (%s)", RoundLabel(), static_cast<unsigned long>(delay), modeSetCalls.load(),
        modeSetCalls % 2 == 0 ? "1280 x 720" : "640 x 480");
}

// The leaver's run: the round's activity, then the quick reboot into the round's finder.
[[noreturn]] void RunLeaver()
{
    RunData next = MakeRunData(Role::FINDER, run.kind, run.resetOn);
    Log("INFO [%s] leaver: about to start the activity", RoundLabel());
    switch (run.kind) {
    case Kind::AUDIO:
        LeaveAudio(next);
        break;
    case Kind::OVERLAY:
        LeaveOverlay(next);
        break;
    case Kind::GPU_FLOOD:
        LeaveGpuFlood(next);
        break;
    case Kind::MODE_SET:
        LeaveModeSet();
        break;
    default:
        Log("INFO [%s] leaver: nothing started", RoundLabel());
        break;
    }
    if (run.kind != Kind::MODE_SET)
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    RebootWithoutStopping(next);
}

// --- The finder: what the devices were left doing

// Says what the earliest look found, and checks that by the static constructor nothing of it still runs: with the
// start-up's stop off this is the check that shows the fault.
void CheckDevicesStopped()
{
    const Snapshot &earliest = snapshots[static_cast<size_t>(Look::EARLIEST)];
    const Snapshot &later = snapshots[static_cast<size_t>(Look::CONSTRUCTOR)];
    Log("INFO [%s] handed over by the kernel: audio %s, overlay %s, GPU %s", RoundLabel(), AudioRuns(earliest) ? "running" : "idle",
        OverlayShows(earliest) ? "showing" : "off", GpuRuns(earliest) ? "running" : "idle");
    bool leftRunning = (run.kind == Kind::AUDIO && AudioRuns(earliest)) || (run.kind == Kind::OVERLAY && OverlayShows(earliest))
                       || (run.kind == Kind::GPU_FLOOD && GpuRuns(earliest));
    if (run.kind == Kind::AUDIO || run.kind == Kind::OVERLAY || run.kind == Kind::GPU_FLOOD) {
        Log("INFO [%s] the leaver's %s %s the quick reboot", RoundLabel(), KIND_NAMES[static_cast<size_t>(run.kind)],
            leftRunning ? "was still running after" : "did not survive");
    }
    char detail[96];
    std::snprintf(detail, sizeof(detail), "audio %s, overlay %s, GPU %s at the static constructor", AudioRuns(later) ? "running" : "idle",
                  OverlayShows(later) ? "showing" : "off", GpuRuns(later) ? "running" : "idle");
    Report(!AudioRuns(later) && !OverlayShows(later) && !GpuRuns(later), "every device is stopped before the title's first allocation", detail);
}

// --- The finder: fresh memory

constexpr size_t PAGE_BYTES = 4096;
constexpr size_t HEAP_BLOCKS = 4;
constexpr size_t HEAP_BLOCK_BYTES = 1024 * 1024;
constexpr size_t CONTIGUOUS_BLOCKS = 16;
constexpr size_t CONTIGUOUS_BLOCK_BYTES = 256 * 1024;
// The pages claimed from the leaver's ranges, at most this many (8 MB).
constexpr size_t MAXIMUM_CLAIMED_PAGES = 2048;

struct Block {
    uint32_t *words;
    size_t bytes;
};

Block blocks[HEAP_BLOCKS + CONTIGUOUS_BLOCKS + MAXIMUM_CLAIMED_PAGES];
size_t blockCount = 0;

uint32_t PatternAt(const uint32_t *word)
{
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(word)) ^ 0xA55A5AA5;
}

void AddBlock(void *memory, size_t bytes)
{
    if (memory == nullptr)
        return;
    blocks[blockCount++] = Block{static_cast<uint32_t *>(memory), bytes};
}

// Claims the pages of the ranges the leaver's hardware was using, where they are free; returns how many of how many.
size_t ClaimLeaverPages(size_t *wanted)
{
    size_t claimed = 0;
    *wanted = 0;
    for (uint32_t range = 0; range < run.rangeCount && range < MAXIMUM_RANGES; range++) {
        uint32_t first = run.ranges[range].address & ~static_cast<uint32_t>(PAGE_BYTES - 1);
        uint32_t end = run.ranges[range].address + run.ranges[range].bytes;
        for (uint32_t page = first; page < end && *wanted < MAXIMUM_CLAIMED_PAGES; page += PAGE_BYTES) {
            (*wanted)++;
            void *memory = MmAllocateContiguousMemoryEx(PAGE_BYTES, page, page + PAGE_BYTES - 1, PAGE_BYTES, PAGE_READWRITE);
            if (memory != nullptr) {
                AddBlock(memory, PAGE_BYTES);
                claimed++;
            }
        }
    }
    return claimed;
}

// Fresh heap and contiguous memory, and the pages the leaver's hardware used, filled with a pattern and read back a
// second later: hardware still writing into the previous title's pages changes it.
void CheckFreshMemory()
{
    Log("INFO [%s] about to allocate and fill fresh memory", RoundLabel());
    size_t wantedPages = 0;
    size_t claimedPages = ClaimLeaverPages(&wantedPages);
    size_t firstHeapBlock = blockCount;
    for (size_t index = 0; index < HEAP_BLOCKS; index++)
        AddBlock(std::malloc(HEAP_BLOCK_BYTES), HEAP_BLOCK_BYTES);
    size_t firstContiguousBlock = blockCount;
    for (size_t index = 0; index < CONTIGUOUS_BLOCKS; index++)
        AddBlock(MmAllocateContiguousMemoryEx(CONTIGUOUS_BLOCK_BYTES, 0, 0xFFFFFFFF, PAGE_BYTES, PAGE_READWRITE), CONTIGUOUS_BLOCK_BYTES);
    size_t heapBlocks = firstContiguousBlock - firstHeapBlock;
    size_t contiguousBlocks = blockCount - firstContiguousBlock;

    for (size_t index = 0; index < blockCount; index++) {
        for (size_t word = 0; word < blocks[index].bytes / 4; word++)
            blocks[index].words[word] = PatternAt(&blocks[index].words[word]);
    }
    std::this_thread::sleep_for(std::chrono::seconds(1));
    size_t changedWords = 0;
    size_t changedPages = 0;
    const uint32_t *firstChanged = nullptr;
    for (size_t index = 0; index < blockCount; index++) {
        size_t changedBefore = changedWords;
        for (size_t word = 0; word < blocks[index].bytes / 4; word++) {
            if (blocks[index].words[word] == PatternAt(&blocks[index].words[word]))
                continue;
            if (firstChanged == nullptr)
                firstChanged = &blocks[index].words[word];
            changedWords++;
        }
        if (index < firstHeapBlock && changedWords != changedBefore)
            changedPages++;
    }
    char check[96];
    std::snprintf(check, sizeof(check), "freshly allocated memory stays as written after the previous title's %s",
                  KIND_NAMES[static_cast<size_t>(run.kind)]);
    char detail[256];
    std::snprintf(detail, sizeof(detail),
                  "%lu KB heap, %lu KB contiguous, %lu of %lu pages the previous title's hardware used; %lu words changed in 1 s, %lu of those pages, "
                  "first at physical 0x%08lX",
                  static_cast<unsigned long>(heapBlocks * HEAP_BLOCK_BYTES / 1024),
                  static_cast<unsigned long>(contiguousBlocks * CONTIGUOUS_BLOCK_BYTES / 1024),
                  static_cast<unsigned long>(claimedPages), static_cast<unsigned long>(wantedPages), static_cast<unsigned long>(changedWords),
                  static_cast<unsigned long>(changedPages),
                  firstChanged != nullptr ? static_cast<unsigned long>(MmGetPhysicalAddress(const_cast<uint32_t *>(firstChanged))) : 0UL);
    Report(changedWords == 0, check, detail);

    for (size_t index = 0; index < blockCount; index++) {
        if (index >= firstHeapBlock && index < firstContiguousBlock)
            std::free(blocks[index].words);
        else
            MmFreeContiguousMemory(blocks[index].words);
    }
    blockCount = 0;
}

// --- The finder: starting the SDK's subsystems

std::atomic<bool> stepDone{false};
bool stepTimedOut = false;

// Runs step on a thread of its own and waits for it at most seconds; a step that does not return is a FAIL, and the
// run then skips the steps after it. Returns whether it returned.
bool RunStep(const char *name, void (*step)(), int seconds)
{
    if (stepTimedOut)
        return false;
    Log("INFO [%s] about to %s", RoundLabel(), name);
    stepDone = false;
    std::thread worker([step] {
        step();
        stepDone = true;
    });
    auto deadline = Clock::now() + std::chrono::seconds(seconds);
    while (!stepDone && Clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    if (stepDone) {
        worker.join();
        return true;
    }
    worker.detach();
    stepTimedOut = true;
    char check[96];
    std::snprintf(check, sizeof(check), "%s returns", name);
    char detail[64];
    std::snprintf(detail, sizeof(detail), "still inside after %d s; the steps after it are skipped", seconds);
    Report(false, check, detail);
    return false;
}

void StartAudio()
{
    char detail[128];
    bool started = StartTone(detail, sizeof(detail));
    Report(started, "audio starts and a voice plays", detail);
}

struct NamedRegister {
    const char *name;
    uintptr_t address;
};

// The FIFO's and the 3D engine's registers once the driver runs, by the names the nouveau driver and xemu give them:
// what a start that shows too few frames is waiting on.
constexpr NamedRegister RUNNING_GPU_REGISTERS[] = {
    {"PMC intr", GPU + 0x100},           {"PMC intr en", GPU + 0x140},        {"PFIFO intr", GPU + 0x2100},
    {"PFIFO intr en", GPU + 0x2140},     {"PFIFO debug0", GPU + 0x2080},      {"caches", GPU + 0x2500},
    {"mode", GPU + 0x2504},              {"dma", GPU + 0x2508},               {"runout status", GPU + 0x2400},
    {"push0", GPU + 0x3200},             {"push1", GPU + 0x3204},             {"put", GPU + 0x3210},
    {"status", GPU + 0x3214},            {"dma push", GPU + 0x3220},          {"dma fetch", GPU + 0x3224},
    {"dma state", GPU + 0x3228},         {"dma instance", GPU + 0x322C},      {"dma ctl", GPU + 0x3230},
    {"dma put", GPU + 0x3240},           {"dma get", GPU + 0x3244},           {"ref", GPU + 0x3248},
    {"dma subroutine", GPU + 0x324C},    {"pull0", GPU + 0x3250},             {"pull1", GPU + 0x3254},
    {"hash", GPU + 0x3258},              {"get", GPU + 0x3270},               {"engine", GPU + 0x3280},
    {"dma dcount", GPU + 0x32A0},        {"PGRAPH intr", GPU + 0x400100},     {"nsource", GPU + 0x400108},
    {"PGRAPH intr en", GPU + 0x400140},  {"ctx control", GPU + 0x400144},     {"ctx user", GPU + 0x400148},
    {"ctx switch1", GPU + 0x40014C},     {"graphics status", GPU + 0x400700}, {"trapped addr", GPU + 0x400704},
    {"trapped data", GPU + 0x400708},    {"surface", GPU + 0x400710},         {"increment", GPU + 0x40071C},
    {"graphics fifo", GPU + 0x400720},   {"ffintfc st2", GPU + 0x400764},     {"PCRTC intr", GPU + 0x600100},
    {"PCRTC intr en", GPU + 0x600140},   {"PCRTC start", GPU + 0x600800},
};

// Logs RUNNING_GPU_REGISTERS as they read now, a few lines of them.
void LogRunningGpu(const char *when)
{
    char line[480];
    size_t length = 0;
    for (size_t index = 0; index < std::size(RUNNING_GPU_REGISTERS); index++) {
        const NamedRegister &entry = RUNNING_GPU_REGISTERS[index];
        length += static_cast<size_t>(std::snprintf(line + length, sizeof(line) - length, " %s 0x%08lX", entry.name,
                                                    static_cast<unsigned long>(Word(entry.address))));
        if (length > 380 || index + 1 == std::size(RUNNING_GPU_REGISTERS)) {
            Log("INFO [%s] GPU %s:%s", RoundLabel(), when, line);
            length = 0;
        }
    }
}

// The canvas at its own choice of mode (1280 x 720 where the console offers it), then five seconds of frames with the
// vertical blanks and the frames counted: a display left half-programmed stops delivering vertical blanks.
void StartGraphics()
{
    bool opened = canvas::Open();
    video::VideoMode mode = video::GetMode();
    char detail[160];
    std::snprintf(detail, sizeof(detail), "%d x %d, %d bits, %s", mode.width, mode.height, mode.bitsPerPixel,
                  video::IsProgressive(mode) ? "progressive" : "interlaced");
    Report(opened, "the GPU and the canvas start", detail);
    if (!opened)
        return;
    constexpr int SECONDS = 5;
    // At least nine tenths of a 50 Hz display's vertical blanks.
    constexpr uint32_t FEWEST_BLANKS = SECONDS * 50 * 9 / 10;
    constexpr int FEWEST_FRAMES = SECONDS * 20;
    char text[96];
    std::snprintf(text, sizeof(text), "inherited_hardware: %s", RoundLabel());
    uint32_t firstBlank = gpu::GetVerticalBlankCount();
    int frames = 0;
    auto end = Clock::now() + std::chrono::seconds(SECONDS);
    while (Clock::now() < end) {
        canvas::Rect bar{static_cast<float>(frames % 600), 60.0f, 40.0f, 40.0f};
        canvas::FillRects(&bar, 1, canvas::Colour{0.2f, 0.8f, 0.3f, 1.0f}, canvas::Blend::NONE);
        canvas::DrawText(20.0f, 20.0f, canvas::Colour{1.0f, 1.0f, 1.0f, 1.0f}, text);
        canvas::Present();
        frames++;
    }
    uint32_t blanks = gpu::GetVerticalBlankCount() - firstBlank;
    if (frames < FEWEST_FRAMES)
        LogRunningGpu("after too few frames");
    std::snprintf(detail, sizeof(detail), "%lu vertical blanks and %d frames in %d s at %d x %d", static_cast<unsigned long>(blanks), frames, SECONDS,
                  mode.width, mode.height);
    Report(blanks >= FEWEST_BLANKS, "vertical blanks keep coming", detail);
    // A FIFO that starts stalled shows each frame only when a wait for it times out.
    Report(frames >= FEWEST_FRAMES, "frames keep being shown", detail);
}

void StopSubsystems()
{
    canvas::Close();
    if (!toneCreated)
        return;
    static_cast<void>(apu::StopVoice(toneVoice));
    apu::DestroyVoice(toneVoice);
    apu::Shutdown();
}

// The round after this one, or false after the last: the next of this pass, the first of the next pass, or the first
// with the start-up's stop off.
bool NextRound(Kind *kind, uint32_t *resetOn, uint32_t *pass)
{
    auto following = static_cast<uint32_t>(run.kind) + 1;
    *resetOn = run.resetOn;
    *pass = run.pass;
    if (following < ROUNDS) {
        *kind = static_cast<Kind>(following);
        return true;
    }
    *kind = static_cast<Kind>(FIRST_ROUND);
    if (run.pass + 1 < REPEATS) {
        *pass = run.pass + 1;
        return true;
    }
    if (RUNS_BOTH_MODES && run.resetOn != 0) {
        *resetOn = 0;
        *pass = 0;
        return true;
    }
    return false;
}

// The result on screen once every round is done, for whoever stands at the console.
void ShowResult()
{
    if (!canvas::Open())
        return;
    char text[96];
    std::snprintf(text, sizeof(text), "inherited_hardware: done, %d passed, %d failed", static_cast<int>(run.passed), static_cast<int>(run.failed));
    for (;;) {
        canvas::DrawText(20.0f, 20.0f, run.failed == 0 ? canvas::Colour{0.3f, 1.0f, 0.3f, 1.0f} : canvas::Colour{1.0f, 0.3f, 0.3f, 1.0f}, text);
        canvas::Present();
    }
}

// The finder's run: the looks, the memory, the subsystems, then the next round's leaver or the end.
[[noreturn]] void RunFinder()
{
    LogSnapshots();
    Log("INFO [%s] encoder settings 0x%08lX, saved picture %s", RoundLabel(), static_cast<unsigned long>(video::GetEncoderSettings()),
        AvGetSavedDataAddress() != nullptr ? "kept by the kernel" : "none");
    CheckDevicesStopped();
    CheckFreshMemory();
    static_cast<void>(RunStep("start audio", StartAudio, 15));
    static_cast<void>(RunStep("start the GPU and count vertical blanks", StartGraphics, 30));
    static_cast<void>(RunStep("stop audio and the GPU", StopSubsystems, 15));

    Kind nextKind;
    uint32_t nextResetOn;
    uint32_t nextPass;
    if (!NextRound(&nextKind, &nextResetOn, &nextPass)) {
        Log("done, %d passed, %d failed", static_cast<int>(run.passed), static_cast<int>(run.failed));
        if (!stepTimedOut)
            ShowResult();
        StayForever();
    }
    RunData next = MakeRunData(Role::LEAVER, nextKind, nextResetOn);
    next.pass = nextPass;
    // A step that never returned still holds its subsystem: no clean way out is left.
    if (stepTimedOut)
        RebootWithoutStopping(next);
    LaunchCleanly(next);
}

}  // namespace

int main()
{
    TakeSnapshot(Look::MAIN);
    if (!handedOver) {
        std::remove(LOG_FILE);
        Log("INFO start: the start-up's stop of inherited hardware is %s", RUNS_BOTH_MODES ? "on for every round, then off for every round"
                                                                                               : (FIRST_RESET_SETTING != 0 ? "on" : "off"));
    }
    if (run.role == Role::FINDER)
        RunFinder();
    RunLeaver();
}
