// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profiler's recorder (profile.hpp): a ring of events in the title's memory and the state block the PC finds by its
// symbol, xodk_profile_state, in the title's main.exe. `xodk profile capture` reads the block and the ring through the
// console's debugger, and asks a running title to start or stop by writing the block's request word, which EndFrame
// answers at the next frame.

#include <xodk/profile/profile.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <malloc.h>
#include <mutex>
#include <new>
#include <thread>
#include <xmmintrin.h>
#include <xodk/graphics/gpu.hpp>
#include <xodk/graphics/video.hpp>
#include <xodk/runtime/memory.hpp>
#include <xodk/runtime/threads.hpp>

#include "profile/memory_buckets.hpp"
#include "runtime/c/heap_statistics.hpp"
#include "runtime/kernel/kernel.h"

// The state the PC reads (and writes the request word of), at a fixed layout that tools/xodk/xodk.py mirrors. In C
// linkage so that its symbol keeps its name in main.exe.
extern "C" {
struct xodk_profile_state_block {
    uint32_t magic = 0x46525058;          // "XPRF"
    uint32_t version = 12;                // the format's version (2: the pictures after requestedOptions; 3: the stacks and
                                          // allocations after them; 4: the thread names table; 5: the debug output ring; 6: the
                                          // rolling-buffer trigger; 7: the frame summary ring; 8: the draw frame interval; 9: the
                                          // allocation call sites and the memory snapshots; 10: the captured frame's draw limit,
                                          // frame delay and after-trigger choice; 11: the what-if switch words; 12: the push
                                          // buffer's base address and size)
    uint32_t eventBytes = xodk::profile::EVENT_BYTES;
    uint32_t capacity = 0;                // events in the ring (a power of two); 0 before the first Start
    uint32_t ring = 0;                    // the ring's address
    volatile uint32_t recording = 0;      // 1 while recording
    volatile uint32_t request = 0;        // written by the PC: 1 start, 2 stop; 0 once answered
    uint32_t requestedRingBytes = 0;      // with a start request: the ring's size (0: the default)
    std::atomic<uint32_t> written{0};     // events written since Start (the next event's index)
    uint32_t frames = 0;                  // frames ended since Start
    uint64_t cyclesPerSecond = 0;         // the processor's clock
    uint32_t options = 0;                 // while recording: 1 draws recorded in detail
    uint32_t requestedOptions = 0;        // with a start request: the options (the same bits)
    uint32_t pictures = 0;                // the pictures of a frame's draws (Settings::pictures): their memory's address;
    uint32_t pictureUsed = 0;             // the bytes taken: each picture a u16 width and height, then its RGB565 pixels
    uint32_t pictureCount = 0;            // pictures taken
    uint32_t pictureBytes = 0;            // the memory's size
    uint32_t stacks = 0;                  // the stacks' ring (RecordStack): its address, STACK_SLOT_BYTES a stack
    uint32_t stackSlots = 0;              // its stacks (a power of two)
    std::atomic<uint32_t> stackWritten{0};  // stacks written since Start (stack number N is in slot (N - 1) % stackSlots)
    uint32_t allocations = 0;             // the outstanding allocations (Settings::allocations): their records' address,
    uint32_t allocationSlots = 0;         // the records (ALLOCATION_SLOT_BYTES each; an address of 0 is a free one)
    uint32_t allocationsMade = 0;         // allocations made while recording
    uint32_t allocationsUntracked = 0;    // and those with no free record (outstanding ones the PC cannot see)
    uint32_t allocationBytesMade = 0;     // the bytes the allocations made while recording asked for
    uint32_t threadNames = 0;             // the thread names table (xodk_profile_threads): its address
    uint32_t threadNameSlots = 0;         // its entries
    uint32_t logRing = 0;                 // the debug output's text ring: its address
    uint32_t logSize = 0;                 // its bytes
    std::atomic<uint32_t> logWritten{0};  // lines written since Start (positions count bytes, modulo logSize)
    uint32_t triggered = 0;               // 1 once a frame longer than triggerFrameMs ended (SetFrameTrigger)
    uint32_t triggerFrame = 0;            // the frame number of the frame that armed it
    uint32_t triggerFrameMs = 0;          // frame time over which the trigger fires; 0: off
    uint32_t triggerAfterFrames = 0;      // frames recorded after that one, then Freeze
    uint32_t frameSummaries = 0;          // the frame summary ring: its address
    uint32_t frameSummarySlots = 0;       // its records (FRAME_SUMMARY_BYTES each)
    std::atomic<uint32_t> frameSummaryWritten{0};  // frames summarised since Start (record N is in slot (N - 1) % slots)
    uint32_t drawFrameInterval = 1;       // draws are recorded in every Nth frame (1: every frame)
    uint32_t requestedDrawFrameInterval = 1;  // with a start request: the interval (0 or 1: every frame)
    uint32_t allocationSites = 0;         // the allocation call-site table (Settings::allocations): its address
    uint32_t allocationSiteSlots = 0;     // its entries (ALLOCATION_SITE_BYTES each; a key of 0 is a free one)
    uint32_t memorySnapshots = 0;         // the memory snapshots' ring: its address
    uint32_t memorySnapshotSlots = 0;     // its entries (MEMORY_SNAPSHOT_BYTES each)
    std::atomic<uint32_t> memorySnapshotWritten{0};  // snapshots written since Start (record N is in slot (N - 1) % slots)
    uint32_t frameCaptureDraws = 8191;    // the most draws a captured frame measures (1 to 8191)
    uint32_t requestedFrameCaptureDraws = 0;  // with a start request: the limit (0: 8191)
    uint32_t frameCaptureSkip = 0;        // frames still to skip before the captured frame
    uint32_t requestedFrameCaptureSkip = 0;  // with a start request: frames to skip before the captured frame
    uint32_t captureFrameTrigger = 0;     // 1: the captured frame follows the rolling-buffer trigger's slow frame
    uint32_t requestedCaptureFrameTrigger = 0;  // with a start request: 1 to capture the frame after the trigger
    // What-if switches: whatIf and whatIfSite are written by the host (or RequestWhatIf); whatIfActive is the frame
    // number once the switches are in force (0: none yet).
    uint32_t whatIf = 0;
    uint32_t whatIfSite = 0;
    uint32_t whatIfActive = 0;
    // The push buffer ring (version 12): its physical base address and size in bytes, written by the GPU driver.
    uint32_t pushBufferBase = 0;
    uint32_t pushBufferSize = 0;
};
xodk_profile_state_block xodk_profile_state;

// The thread names NameThread records: a count, then entries of the kernel thread object address (the same as Event::thread)
// and a name of up to 27 bytes and its terminator. Keep the layout in step with tools/xodk/xodk.py (PROFILE_THREAD_NAME).
struct xodk_profile_thread_name_entry {
    uint32_t thread;
    char name[28];
};
struct xodk_profile_thread_names {
    uint32_t count;
    xodk_profile_thread_name_entry entries[32];
};
xodk_profile_thread_names xodk_profile_threads;
}

// The offsets tools/xodk/xodk.py reads and writes (PROFILE_STATE, PROFILE_REQUEST_OFFSET, PROFILE_REQUESTED_BYTES_OFFSET).
static_assert(offsetof(xodk_profile_state_block, request) == 24 && offsetof(xodk_profile_state_block, requestedRingBytes) == 28);
static_assert(offsetof(xodk_profile_state_block, written) == 32 && offsetof(xodk_profile_state_block, cyclesPerSecond) == 40);
static_assert(offsetof(xodk_profile_state_block, options) == 48 && offsetof(xodk_profile_state_block, requestedOptions) == 52);
static_assert(offsetof(xodk_profile_state_block, pictures) == 56 && offsetof(xodk_profile_state_block, pictureUsed) == 60
              && offsetof(xodk_profile_state_block, pictureCount) == 64);
static_assert(offsetof(xodk_profile_state_block, stacks) == 72 && offsetof(xodk_profile_state_block, stackWritten) == 80
              && offsetof(xodk_profile_state_block, allocations) == 84 && offsetof(xodk_profile_state_block, allocationBytesMade) == 100);
static_assert(offsetof(xodk_profile_state_block, threadNames) == 104 && offsetof(xodk_profile_state_block, threadNameSlots) == 108);
static_assert(offsetof(xodk_profile_state_block, logRing) == 112 && offsetof(xodk_profile_state_block, logSize) == 116
              && offsetof(xodk_profile_state_block, logWritten) == 120);
static_assert(offsetof(xodk_profile_state_block, triggered) == 124 && offsetof(xodk_profile_state_block, triggerFrame) == 128
              && offsetof(xodk_profile_state_block, triggerFrameMs) == 132
              && offsetof(xodk_profile_state_block, triggerAfterFrames) == 136);
static_assert(offsetof(xodk_profile_state_block, frameSummaries) == 140 && offsetof(xodk_profile_state_block, frameSummarySlots) == 144
              && offsetof(xodk_profile_state_block, frameSummaryWritten) == 148);
static_assert(offsetof(xodk_profile_state_block, drawFrameInterval) == 152
              && offsetof(xodk_profile_state_block, requestedDrawFrameInterval) == 156);
static_assert(offsetof(xodk_profile_state_block, allocationSites) == 160 && offsetof(xodk_profile_state_block, allocationSiteSlots) == 164
              && offsetof(xodk_profile_state_block, memorySnapshots) == 168 && offsetof(xodk_profile_state_block, memorySnapshotSlots) == 172
              && offsetof(xodk_profile_state_block, memorySnapshotWritten) == 176);
static_assert(offsetof(xodk_profile_state_block, frameCaptureDraws) == 180
              && offsetof(xodk_profile_state_block, requestedFrameCaptureDraws) == 184
              && offsetof(xodk_profile_state_block, frameCaptureSkip) == 188
              && offsetof(xodk_profile_state_block, requestedFrameCaptureSkip) == 192
              && offsetof(xodk_profile_state_block, captureFrameTrigger) == 196
              && offsetof(xodk_profile_state_block, requestedCaptureFrameTrigger) == 200);
static_assert(offsetof(xodk_profile_state_block, whatIf) == 204 && offsetof(xodk_profile_state_block, whatIfSite) == 208
              && offsetof(xodk_profile_state_block, whatIfActive) == 212);
static_assert(offsetof(xodk_profile_state_block, pushBufferBase) == 216 && offsetof(xodk_profile_state_block, pushBufferSize) == 220);
static_assert(sizeof(xodk_profile_state_block) == 224);
static_assert(sizeof(xodk_profile_thread_name_entry) == 32 && sizeof(xodk_profile_thread_names) == 1028);

namespace xodk::profile {

namespace detail {
std::atomic<bool> recording{false};
std::atomic<bool> recordingDraws{false};
std::atomic<bool> capturingFrame{false};
std::atomic<bool> capturingPictures{false};
std::atomic<bool> recordingAllocations{false};
std::atomic<bool> recordingCounters{false};
std::atomic<uint32_t> recordingEpoch{0};
std::atomic<uint32_t> whatIfMask{0};
std::atomic<uint32_t> whatIfSite{0};
std::atomic<uint32_t> whatIfEpoch{0};
uint32_t drawCallSite = 0;
}  // namespace detail

namespace {
// The push buffer's current put offset, from the GPU driver (null before the GPU starts).
PushBufferPositionFunction pushBufferPosition = nullptr;
}  // namespace

namespace {

// The options' bits (the state block's options and requestedOptions).
constexpr uint32_t OPTION_DRAWS = 1;
constexpr uint32_t OPTION_CAPTURE_FRAME = 2;
constexpr uint32_t OPTION_PICTURES = 4;
constexpr uint32_t OPTION_ALLOCATIONS = 8;
constexpr uint32_t OPTION_COUNTERS = 16;
// What the PC writes into the request word.
constexpr uint32_t REQUEST_START = 1;
constexpr uint32_t REQUEST_STOP = 2;
constexpr uint32_t REQUEST_SNAPSHOT = 3;
constexpr uint32_t REQUEST_TRIGGER = 4;
constexpr uint32_t REQUEST_DRAW_INTERVAL = 5;
constexpr uint32_t REQUEST_FREEZE = 6;
// The frames between two counts of the heap.
constexpr uint32_t HEAP_COUNT_FRAMES = 60;
// The smallest ring: 2048 events.
constexpr size_t SMALLEST_RING_BYTES = 64 * 1024;
// How long the processor's clock is timed against the kernel's performance counter, once.
constexpr uint64_t CLOCK_MEASURE_DIVISOR = 50;  // a fiftieth of a second

Event *ring = nullptr;
// The snapshots asked for (Snapshot, or the PC's request).
std::atomic<uint32_t> snapshotNumber{0};
// The draws of a captured frame recorded with their GPU time since Start.
std::atomic<uint32_t> gpuDraws{0};

// The paths files were opened with while recording (KeepPath), each where the PC reads names (a string of at most
// PATH_BYTES - 1 bytes), and the open handles' paths (RememberFile): made with the first recording, never freed (the
// ring's events point into it), behind one lock, as opens and closes are rare next to the reads they name.
constexpr size_t PATH_BYTES = 128;
constexpr size_t PATHS = 256;
constexpr size_t HANDLES = 64;
struct FileNames {
    char paths[PATHS][PATH_BYTES];
    size_t pathCount;
    void *handles[HANDLES];
    const char *handlePaths[HANDLES];
};
FileNames *fileNames = nullptr;
std::mutex fileNamesLock;
// Protects the thread names table (NameThread), which any thread may write while the PC reads it.
std::mutex threadNamesLock;
// The names of paths the profiler did not keep.
constexpr const char *OTHER_PATHS = "(more paths than the profiler keeps)";
constexpr const char *EARLIER_FILE = "(a file opened before the recording)";
// Run-time span names (KeepName): 1,024 names of 64 bytes, made on first use and never freed (the ring's events point at
// them), behind one lock.
constexpr size_t RUNTIME_NAME_BYTES = 64;
constexpr size_t RUNTIME_NAMES = 1024;
struct RuntimeNames {
    char names[RUNTIME_NAMES][RUNTIME_NAME_BYTES];
    size_t count;
};
RuntimeNames *runtimeNames = nullptr;
std::mutex runtimeNamesLock;
constexpr const char *OTHER_NAMES = "(more names than the profiler keeps)";
// The debug output's text ring (WriteLog): a power of two, allocated with recording and freed at Stop.
constexpr size_t LOG_RING_BYTES = 64 * 1024;
char *logRing = nullptr;
// The rolling-buffer trigger (SetFrameTrigger): armed threshold in milliseconds, frames recorded after the slow frame,
// and the countdown (negative while waiting for it). The last EndFrame time measures frame cycles.
std::atomic<uint32_t> triggerMilliseconds{0};
// The title's frame budget in microseconds (SetFrameBudget; 0: the display's frame period).
std::atomic<uint32_t> frameBudgetMicroseconds{0};
std::atomic<uint32_t> triggerAfterFrames{0};
std::atomic<int32_t> triggerCountdown{-1};
uint64_t lastFrameEnd = 0;
// The frame summary ring: 64-byte records of the latest frames in a ring of 1,024, for the PC's live view (read a few
// times a second), with the GPU waits' cycles counted in waitSlots and the recorded draws in frameDraws.
constexpr size_t FRAME_SUMMARY_BYTES = 64;
constexpr uint32_t FRAME_SUMMARY_SLOTS = 1024;
struct FrameSummary {
    uint64_t endTime;       // the frame's EndFrame time (rdtsc)
    uint32_t frame;         // its number since Start
    uint32_t eventIndex;    // state.written after the frame's events
    uint32_t frameCycles;   // since the previous EndFrame (0 for the first)
    uint32_t waitCycles;    // GPU wait cycles during the frame, all threads
    uint32_t gpuNanoseconds;  // the frame's GPU time once known
    uint32_t draws;         // draws recorded in the frame
    uint32_t freeMemory;    // free bytes at the frame's end
    uint32_t flags;         // bit 0: over budget (3% over the display's frame period)
    uint32_t reserved[6];
};
static_assert(sizeof(FrameSummary) == FRAME_SUMMARY_BYTES);
FrameSummary *frameSummaries = nullptr;
constexpr size_t WAIT_SLOTS = 16;
struct WaitSlot {
    std::atomic<uint32_t> thread{0};
    std::atomic<uint64_t> start{0};
};
WaitSlot waitSlots[WAIT_SLOTS];
std::atomic<uint64_t> frameWaitCycles{0};
std::atomic<uint32_t> frameDraws{0};
// The audio hardware's figures (AudioStatisticsProvider, set by the APU while it runs) and the stream's buffered
// milliseconds (set by the audio stream driver; -1 when no stream is open).
std::atomic<AudioStatisticsProvider> audioProvider{nullptr};
std::atomic<int32_t> audioStreamBufferedMilliseconds{-1};
// Whether draws are being recorded (Settings::draws) and in which frames (drawFrameInterval): frames are selected in
// EndFrame so that the GL takes its fast path on the others.
bool recordingDrawsEnabled = false;
uint32_t drawFrameInterval = 1;
// Vertical blanks recorded by the GPU's interrupt (RecordVerticalBlank): their time-stamp counter readings in a ring of
// 64 slots; a slot's position is written last, so EndFrame copies only complete entries. Plain stores, no SSE.
struct VerticalBlankEntry {
    volatile uint32_t position;
    volatile uint32_t timeLow;
    volatile uint32_t timeHigh;
};
constexpr size_t VBLANK_SLOTS = 64;
VerticalBlankEntry verticalBlankEntries[VBLANK_SLOTS] = {};
std::atomic<uint32_t> verticalBlankWritten{0};
uint32_t verticalBlankRead = 0;
// The counters' values at the previous EndFrame (or Start), for FRAME_COUNTERS.
uint32_t frameCounterStart0 = 0;
uint32_t frameCounterStart1 = 0;
// Pictures asked for: taken in the first frame after the timed one (or after the next EndFrame without one), so their
// waits for the GPU never reach the per-draw GPU times. Their memory, made at Start and given back at Stop.
std::atomic<bool> picturesAsked{false};
uint8_t *pictureMemory = nullptr;
// A frame capture asked for: frameCapturePending waits frameCaptureSkipRemaining frames; after a trigger,
// frameCaptureAfterTrigger captures the frame after the slow frame.
std::atomic<bool> frameCaptureAsked{false};
std::atomic<bool> frameCapturePending{false};
std::atomic<uint32_t> frameCaptureSkipRemaining{0};
std::atomic<bool> frameCaptureAfterTriggerActive{false};
std::atomic<bool> frameCaptureAfterTriggerDone{false};

// The stacks' ring (RecordStack): slots of a stack's number, then its copy. The PC checks the number, so a slot written
// again after a lap is not taken for the stack it held. Made at Start, given back at the next.
struct StackSlot {
    uint32_t number;
    uint32_t spare;
    StackCopy copy;
};
static_assert(sizeof(StackSlot) == 512);
StackSlot *stackSlots = nullptr;

// The outstanding allocations (RecordAllocation, RecordFree): records found by their address through buckets of
// chains, unused records on a chain of their own. Made at Start, given back at Stop, all behind one spin lock (the heap's
// callers are on any thread, and the lock must not allocate).
struct AllocationSlot {
    uint32_t address;  // 0: not in use
    uint32_t bytes;
    uint32_t next;     // the next record on its chain, plus 1 (0: the end)
    uint32_t frame;    // the frame it was allocated in (frames since Start)
    uint32_t site;     // the call site's entry, plus 1 (0: none)
    StackCopy copy;
};
static_assert(sizeof(AllocationSlot) == 524);
AllocationSlot *allocationSlots = nullptr;
uint32_t *allocationBuckets = nullptr;
uint32_t allocationBucketMask = 0;
// The allocation call sites (Settings::allocations): one entry per call site, keyed by a hash of the return
// addresses near the top of the stack copy, with the allocations and frees made there and its first stack copy.
constexpr size_t ALLOCATION_SITE_BYTES = 528;
constexpr uint32_t ALLOCATION_SITE_SLOTS = 512;
struct AllocationSite {
    uint32_t key;         // the stack's hash; 0: not in use
    uint32_t allocations; // allocations made at the site this recording
    uint32_t bytes;       // bytes those allocations asked for
    uint32_t frees;       // frees of blocks allocated at the site this recording
    uint32_t freedBytes;  // bytes those blocks held (the allocations' bytes)
    uint32_t spare;
    StackCopy copy;       // the first allocation's stack at the site
};
static_assert(sizeof(AllocationSite) == ALLOCATION_SITE_BYTES);
AllocationSite *allocationSites = nullptr;
uint32_t allocationImageEnd = 0;  // the end of the title's image (its return addresses lie in [0x10000, end))
// Per-frame heap churn counts: COUNT events at each EndFrame.
std::atomic<uint32_t> frameAllocations{0};
std::atomic<uint32_t> frameFrees{0};
std::atomic<uint64_t> frameAllocatedBytes{0};
std::atomic<uint64_t> frameFreedBytes{0};
// The memory snapshots: a ring of the last MEMORY_SNAPSHOT_SLOTS snapshots, the first frame of a recording
// and each Snapshot request.
constexpr size_t MEMORY_SNAPSHOT_BYTES = 136;
constexpr uint32_t MEMORY_SNAPSHOT_SLOTS = 16;
struct MemorySnapshot {
    uint64_t time;                    // EndFrame's time-stamp counter reading
    uint32_t snapshot;                // the Snapshot number
    uint32_t frame;
    uint32_t titleImageBytes;
    uint32_t heapUsedBytes;
    uint32_t heapFreeBytes;
    uint32_t heapLargestFree;
    uint32_t heapFreeBlocks;
    uint32_t gpuHeapUsedBytes;
    uint32_t gpuHeapReservedBytes;
    uint32_t gpuHeapLargestFree;
    uint32_t gpuHeapAllocations;
    uint32_t gpuHeapRegions;
    uint32_t profilerBytes;
    uint32_t freeMemoryBytes;
    uint32_t totalMemoryBytes;
    uint32_t heapHistogram[detail::MEMORY_BUCKETS];
    uint32_t gpuHistogram[detail::MEMORY_BUCKETS];
    uint32_t spare;
};
static_assert(sizeof(MemorySnapshot) == MEMORY_SNAPSHOT_BYTES);
MemorySnapshot memorySnapshotEntries[MEMORY_SNAPSHOT_SLOTS];
bool memorySnapshotRecorded = false;
uint32_t lastMemorySnapshot = 0;
uint32_t freeAllocationSlots = 0;  // the first unused record, plus 1
uint32_t outstandingAllocations = 0;  // the records in use
std::atomic_flag allocationLock;

// The processor's cycles a second, timed against the kernel's performance counter over a fiftieth of a second.
uint64_t MeasureCyclesPerSecond()
{
    uint64_t frequency = KeQueryPerformanceFrequency();
    uint64_t counterStart = KeQueryPerformanceCounter();
    uint64_t cyclesStart = __builtin_ia32_rdtsc();
    uint64_t counterEnd = counterStart;
    while (counterEnd - counterStart < frequency / CLOCK_MEASURE_DIVISOR)
        counterEnd = KeQueryPerformanceCounter();
    uint64_t cycles = __builtin_ia32_rdtsc() - cyclesStart;
    return cycles * frequency / (counterEnd - counterStart);
}

// The events a ring of bytes holds: a power of two, at least SMALLEST_RING_BYTES worth.
uint32_t EventsFor(size_t bytes)
{
    size_t events = std::max(bytes, SMALLEST_RING_BYTES) / EVENT_BYTES;
    uint32_t capacity = 1;
    while (static_cast<size_t>(capacity) * 2 <= events)
        capacity *= 2;
    return capacity;
}

// Copies the state of this function's caller as it will be once this returns: the return address, the stack pointer
// above it, the caller's frame pointer (saved first by this function, which has a frame of its own as it asks for its
// frame's address) and the stack from there up, at most to the thread's stack base.
[[gnu::noinline]] void CopyStack(StackCopy &copy)
{
    auto *frame = static_cast<uint32_t *>(__builtin_frame_address(0));
    uint32_t esp = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(frame)) + 8;
    copy.eip = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(__builtin_return_address(0)));
    copy.esp = esp;
    copy.ebp = frame[0];
    uint32_t base = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(KeGetCurrentThread()->StackBase));
    uint32_t words = base > esp ? std::min<uint32_t>((base - esp) / 4, STACK_WORDS) : 0;
    copy.words = static_cast<uint16_t>(words);
    std::memcpy(copy.stack, reinterpret_cast<const void *>(static_cast<uintptr_t>(esp)), words * 4);
}

// Spins a little, then sleeps a millisecond a try: a lower-priority thread holding the lock runs only while the waiting
// one sleeps (the console schedules by priority, so a yield or a spin would wait for ever, as the heap's own lock says in
// src/runtime/c/memory_mapping.cpp).
void LockAllocations()
{
    int tries = 0;
    while (allocationLock.test_and_set(std::memory_order_acquire)) {
        if (++tries < 64)
            __builtin_ia32_pause();
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void UnlockAllocations()
{
    allocationLock.clear(std::memory_order_release);
}

uint32_t BucketOf(uint32_t address)
{
    // Heap blocks are 8-byte aligned: the bits above those, mixed.
    return ((address >> 3) * 2654435761u >> 7) & allocationBucketMask;
}

// The allocation records' memory: what was asked for, at most a third of what is free (null with allocations off).
void MakeAllocationRecords(const Settings &settings)
{
    xodk_profile_state_block &state = xodk_profile_state;
    state.allocationsMade = state.allocationsUntracked = state.allocationBytesMade = 0;
    if (!settings.allocations)
        return;
    size_t bytes = std::min(settings.allocationBytes, runtime::memory::GetAvailableMemoryBytes() / 3);
    auto slots = static_cast<uint32_t>(bytes / sizeof(AllocationSlot));
    uint32_t buckets = 1;
    while (buckets < slots)
        buckets *= 2;
    if (slots == 0)
        return;
    allocationSlots = new (std::nothrow) AllocationSlot[slots];
    allocationBuckets = new (std::nothrow) uint32_t[buckets]();
    if (allocationSlots == nullptr || allocationBuckets == nullptr) {
        delete[] allocationSlots;
        delete[] allocationBuckets;
        allocationSlots = nullptr;
        allocationBuckets = nullptr;
        return;
    }
    for (uint32_t index = 0; index < slots; index++) {
        allocationSlots[index].address = 0;
        allocationSlots[index].next = index + 1 < slots ? index + 2 : 0;
    }
    freeAllocationSlots = 1;
    outstandingAllocations = 0;
    allocationBucketMask = buckets - 1;
    state.allocations = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(allocationSlots));
    state.allocationSlots = slots;
    allocationSites = new (std::nothrow) AllocationSite[ALLOCATION_SITE_SLOTS]();
    if (allocationSites != nullptr) {
        std::memset(static_cast<void *>(allocationSites), 0, sizeof(AllocationSite) * ALLOCATION_SITE_SLOTS);
        state.allocationSites = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(allocationSites));
        state.allocationSiteSlots = ALLOCATION_SITE_SLOTS;
    }
    MM_STATISTICS mm = {};
    mm.Length = sizeof(mm);
    if (NT_SUCCESS(MmQueryStatistics(&mm)))
        allocationImageEnd = 0x10000 + mm.ImagePagesCommitted * 4096;
}

// Gives the allocation records back, once nothing records into them.
void FreeAllocationRecords()
{
    detail::recordingAllocations.store(false);
    LockAllocations();
    AllocationSlot *slots = allocationSlots;
    uint32_t *buckets = allocationBuckets;
    allocationSlots = nullptr;
    allocationBuckets = nullptr;
    AllocationSite *sites = allocationSites;
    allocationSites = nullptr;
    xodk_profile_state.allocations = xodk_profile_state.allocationSlots = 0;
    xodk_profile_state.allocationSites = xodk_profile_state.allocationSiteSlots = 0;
    UnlockAllocations();
    delete[] slots;
    delete[] buckets;
    delete[] sites;
}

// A call site's key: the first return addresses near the top of the stack copy (words that point into the title's
// image), hashed; with none found, the copy's own return address and first words.
uint32_t HashAllocationSite(const StackCopy &copy)
{
    uint32_t hash = 2166136261u;
    uint32_t found = 0;
    for (uint32_t index = 0; index < copy.words && found < 4; index++) {
        uint32_t word = copy.stack[index];
        if (word >= 0x10000 && word < allocationImageEnd) {
            hash = (hash ^ word) * 16777619u;
            found++;
        }
    }
    if (found == 0) {
        hash = (hash ^ copy.eip) * 16777619u;
        for (uint32_t index = 0; index < copy.words && index < 4; index++)
            hash = (hash ^ copy.stack[index]) * 16777619u;
    }
    return hash != 0 ? hash : 1;
}

// Finds the call site's entry (called with the allocation lock held) and counts the allocation in it; 0 when the table
// is full or off.
uint32_t FindOrCreateAllocationSite(const StackCopy &copy, uint32_t bytes)
{
    if (allocationSites == nullptr)
        return 0;
    uint32_t slots = xodk_profile_state.allocationSiteSlots;
    if (slots == 0)
        return 0;
    uint32_t key = HashAllocationSite(copy);
    uint32_t index = key & (slots - 1);
    for (uint32_t probes = 0; probes < slots; probes++) {
        AllocationSite &site = allocationSites[index];
        if (site.key == 0) {
            site.key = key;
            site.allocations = 0;
            site.bytes = 0;
            site.frees = 0;
            site.freedBytes = 0;
            site.spare = 0;
            site.copy = copy;
        }
        if (site.key == key) {
            site.allocations++;
            site.bytes += bytes;
            return index + 1;
        }
        index = (index + 1) & (slots - 1);
    }
    return 0;
}

// The profiler's own memory: the rings and tables it allocated from the heap or holds in its state.
uint32_t ProfilerMemoryBytes()
{
    const xodk_profile_state_block &state = xodk_profile_state;
    uint64_t bytes = 0;
    if (ring != nullptr)
        bytes += static_cast<uint64_t>(state.capacity) * EVENT_BYTES;
    if (stackSlots != nullptr)
        bytes += static_cast<uint64_t>(state.stackSlots) * sizeof(StackSlot);
    if (allocationSlots != nullptr) {
        bytes += static_cast<uint64_t>(state.allocationSlots) * sizeof(AllocationSlot);
        bytes += static_cast<uint64_t>(allocationBucketMask + 1) * sizeof(uint32_t);
    }
    if (allocationSites != nullptr)
        bytes += static_cast<uint64_t>(state.allocationSiteSlots) * sizeof(AllocationSite);
    if (pictureMemory != nullptr)
        bytes += state.pictureBytes;
    if (logRing != nullptr)
        bytes += LOG_RING_BYTES;
    if (frameSummaries != nullptr)
        bytes += static_cast<uint64_t>(FRAME_SUMMARY_SLOTS) * FRAME_SUMMARY_BYTES;
    if (fileNames != nullptr)
        bytes += sizeof(FileNames);
    if (runtimeNames != nullptr)
        bytes += sizeof(RuntimeNames);
    return static_cast<uint32_t>(std::min<uint64_t>(bytes, 0xFFFFFFFF));
}

// Records a snapshot of the memory's use: the system's image, heap and GPU heap, the heap's and GPU heap's
// largest free blocks and free-block histograms, and the profiler's own memory.
void RecordMemorySnapshot(uint32_t snapshot)
{
    xodk_profile_state_block &state = xodk_profile_state;
    uint32_t slots = state.memorySnapshotSlots;
    if (slots == 0)
        return;
    uint32_t written = state.memorySnapshotWritten.load(std::memory_order_relaxed);
    MemorySnapshot &entry = memorySnapshotEntries[written % slots];
    MM_STATISTICS mm = {};
    mm.Length = sizeof(mm);
    if (!NT_SUCCESS(MmQueryStatistics(&mm)))
        mm = MM_STATISTICS{};
    struct mallinfo heapInfo = mallinfo();
    runtime::heap::Fragmentation fragmentation = {};
    runtime::heap::GetFragmentation(&fragmentation);
    graphics::gpu::MemoryStatistics gpu = graphics::gpu::GetMemoryStatistics();
    auto clamp = [](size_t value) -> uint32_t {
        return static_cast<uint32_t>(std::min<size_t>(value, 0xFFFFFFFF));
    };
    entry.time = __builtin_ia32_rdtsc();
    entry.snapshot = snapshot;
    entry.frame = state.frames;
    entry.titleImageBytes = clamp(static_cast<size_t>(mm.ImagePagesCommitted) * 4096);
    entry.heapUsedBytes = clamp(heapInfo.uordblks);
    entry.heapFreeBytes = fragmentation.freeBytes;
    entry.heapLargestFree = fragmentation.largestFreeBlock;
    entry.heapFreeBlocks = fragmentation.freeBlocks;
    entry.gpuHeapUsedBytes = clamp(gpu.usedBytes);
    entry.gpuHeapReservedBytes = clamp(gpu.reservedBytes);
    entry.gpuHeapLargestFree = clamp(gpu.largestFreeBlock);
    entry.gpuHeapAllocations = gpu.allocationCount;
    entry.gpuHeapRegions = gpu.regionCount;
    entry.profilerBytes = ProfilerMemoryBytes();
    entry.freeMemoryBytes = clamp(static_cast<size_t>(mm.AvailablePages) * 4096);
    entry.totalMemoryBytes = clamp(static_cast<size_t>(mm.TotalPhysicalPages) * 4096);
    entry.spare = 0;
    for (uint32_t bucket = 0; bucket < detail::MEMORY_BUCKETS; bucket++) {
        entry.heapHistogram[bucket] = fragmentation.histogram[bucket];
        entry.gpuHistogram[bucket] = bucket < 8 ? gpu.freeBlockHistogram[bucket] : 0;
    }
    state.memorySnapshotWritten.store(written + 1, std::memory_order_release);
}

}  // namespace

namespace detail {

// Writes one event at index (its place: index modulo the ring's size).
void WriteAtTime(uint32_t index, uint64_t time, EventType type, const char *name, int64_t value, uint16_t extra)
{
    xodk_profile_state_block &state = xodk_profile_state;
    // Made on the stack, then stored into the ring with SSE's non-temporal stores: each event is a new 32-byte line, and a
    // plain store would first read that line from memory (about 500 cycles a span on a 1.4; the ring is far larger than
    // the cache). The next event's locked add, or the stop of the title the PC reads it in, flushes them.
    union alignas(16) {
        Event event;
        __m128 halves[2];
    } made;
    made.event.time = time;
    made.event.sequence = index + 1;
    made.event.thread = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(KeGetCurrentThread()));
    made.event.name = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(name));
    made.event.type = static_cast<uint8_t>(type);
    // The sequence's low byte again in the second half, so that the PC can tell a half left from an earlier lap.
    made.event.check = static_cast<uint8_t>(index + 1);
    made.event.extra = extra;
    made.event.value = value;
    auto *slot = reinterpret_cast<float *>(&ring[index & (state.capacity - 1)]);
    _mm_stream_ps(slot, made.halves[0]);
    _mm_stream_ps(slot + 4, made.halves[1]);
}

void WriteAt(uint32_t index, EventType type, const char *name, int64_t value, uint16_t extra)
{
    WriteAtTime(index, __builtin_ia32_rdtsc(), type, name, value, extra);
}

void Write(EventType type, const char *name, int64_t value, uint16_t extra)
{
    WriteAt(xodk_profile_state.written.fetch_add(1, std::memory_order_relaxed), type, name, value, extra);
    // A frame's GPU time arrives a few frames after EndFrame: put it into that frame's summary record.
    if (type == EventType::GPU_FRAME && frameSummaries != nullptr) {
        uint32_t written = xodk_profile_state.frameSummaryWritten.load(std::memory_order_relaxed);
        uint32_t slots = xodk_profile_state.frameSummarySlots;
        uint32_t count = std::min(written, slots);
        uint32_t nanoseconds = value > 0 ? static_cast<uint32_t>(std::min<int64_t>(value, 0xFFFFFFFF)) : 0;
        for (uint32_t back = 1; back <= count; back++) {
            FrameSummary &summary = frameSummaries[(written - back) % slots];
            if ((summary.frame & 0xFFFF) == extra) {
                summary.gpuNanoseconds = nanoseconds;
                break;
            }
        }
    }
}

void BeginWaitEvent(const char *name)
{
    uint32_t thread = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(KeGetCurrentThread()));
    uint64_t start = __builtin_ia32_rdtsc();
    for (WaitSlot &slot : waitSlots) {
        uint32_t owner = slot.thread.load(std::memory_order_acquire);
        if (owner == thread) {
            slot.start.store(start, std::memory_order_relaxed);
            break;
        }
        if (owner == 0) {
            uint32_t expected = 0;
            if (slot.thread.compare_exchange_strong(expected, thread, std::memory_order_acq_rel) || expected == thread) {
                slot.start.store(start, std::memory_order_relaxed);
                break;
            }
        }
    }
    Write(EventType::WAIT_BEGIN, name, 0);
}

void RecordVerticalBlank()
{
    if (!recording.load(std::memory_order_relaxed))
        return;
    uint32_t position = verticalBlankWritten.fetch_add(1, std::memory_order_relaxed);
    VerticalBlankEntry &entry = verticalBlankEntries[position & (VBLANK_SLOTS - 1)];
    uint64_t now = __builtin_ia32_rdtsc();
    entry.position = 0xFFFFFFFF;
    entry.timeLow = static_cast<uint32_t>(now);
    entry.timeHigh = static_cast<uint32_t>(now >> 32);
    entry.position = position;
}

// Writes the vertical blanks recorded since the last call as VBLANK events (each with its own time).
void FlushVerticalBlanks()
{
    xodk_profile_state_block &state = xodk_profile_state;
    if (!recording.load(std::memory_order_relaxed))
        return;
    uint32_t written = verticalBlankWritten.load(std::memory_order_relaxed);
    if (written > VBLANK_SLOTS && verticalBlankRead < written - VBLANK_SLOTS)
        verticalBlankRead = written - VBLANK_SLOTS;
    while (verticalBlankRead < written) {
        VerticalBlankEntry &entry = verticalBlankEntries[verticalBlankRead & (VBLANK_SLOTS - 1)];
        if (entry.position != verticalBlankRead)
            break;  // not published yet (its writer was interrupted): the next EndFrame writes it
        uint32_t low = entry.timeLow;
        uint32_t high = entry.timeHigh;
        if (entry.position != verticalBlankRead)
            break;
        uint64_t time = static_cast<uint64_t>(low) | (static_cast<uint64_t>(high) << 32);
        WriteAtTime(state.written.fetch_add(1, std::memory_order_relaxed), time, EventType::VBLANK, nullptr, 0, 0);
        verticalBlankRead++;
    }
}

void WriteCounters(EventType type, const char *name, uint32_t start0, uint32_t start1, uint16_t extra)
{
    if (!recording.load(std::memory_order_relaxed) || !recordingCounters.load(std::memory_order_relaxed))
        return;
    uint32_t low0, low1;
    ReadCounters(low0, low1);
    uint64_t packed = static_cast<uint64_t>(low0 - start0) | (static_cast<uint64_t>(low1 - start1) << 32);
    Write(type, name, static_cast<int64_t>(packed), extra);
}

void EndWaitEvent(const char *name)
{
    uint32_t thread = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(KeGetCurrentThread()));
    uint64_t end = __builtin_ia32_rdtsc();
    for (WaitSlot &slot : waitSlots) {
        if (slot.thread.load(std::memory_order_acquire) != thread)
            continue;
        uint64_t start = slot.start.exchange(0, std::memory_order_relaxed);
        slot.thread.store(0, std::memory_order_release);
        if (start != 0 && end > start)
            frameWaitCycles.fetch_add(end - start, std::memory_order_relaxed);
        break;
    }
    Write(EventType::WAIT_END, name, 0);
}

void WriteLog(const char *text, size_t length)
{
    if (!recording.load(std::memory_order_relaxed) || text == nullptr)
        return;
    xodk_profile_state_block &state = xodk_profile_state;
    char *ring = logRing;
    uint32_t size = state.logSize;
    if (ring == nullptr || size == 0)
        return;
    // One LOG event per line, its newline (and a CR before it) left out; a piece with no line end is an entry of its own.
    size_t start = 0;
    while (start < length) {
        size_t end = start;
        while (end < length && text[end] != '\n')
            end++;
        size_t lineEnd = end;
        if (end < length)
            end++;
        if (lineEnd > start && text[lineEnd - 1] == '\r')
            lineEnd--;
        size_t lineLength = lineEnd - start;
        if (lineLength > size)
            lineLength = size;
        if (lineLength > 0) {
            uint32_t position = state.logWritten.fetch_add(static_cast<uint32_t>(lineLength), std::memory_order_relaxed);
            for (size_t index = 0; index < lineLength; index++)
                ring[(position + index) & (size - 1)] = text[start + index];
            uint64_t value = static_cast<uint64_t>(position) | (static_cast<uint64_t>(lineLength) << 32);
            Write(EventType::LOG, nullptr, static_cast<int64_t>(value));
        }
        start = end;
    }
}

}  // namespace detail

StartResult Start(const Settings &settings)
{
    xodk_profile_state_block &state = xodk_profile_state;
    if (detail::recording.load())
        return StartResult::ALREADY_RECORDING;
    uint32_t capacity = EventsFor(settings.ringBytes);
    // A ring of another size replaces the old one only while nothing records (a probe that tested the flag just before
    // Stop could still be writing for a moment: a title changes the size between captures, not during one).
    if (ring == nullptr || capacity != state.capacity) {
        // 32-byte aligned for the non-temporal stores (Write).
        auto *made = new (std::align_val_t{alignof(Event) > 32 ? alignof(Event) : 32}, std::nothrow) Event[capacity];
        if (made == nullptr)
            return StartResult::OUT_OF_MEMORY;
        if (ring != nullptr)
            ::operator delete[](ring, std::align_val_t{32});
        ring = made;
        state.capacity = capacity;
        state.ring = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ring));
    }
    std::memset(static_cast<void *>(ring), 0, static_cast<size_t>(capacity) * EVENT_BYTES);
    {
        std::lock_guard<std::mutex> locked(fileNamesLock);
        if (fileNames == nullptr)
            fileNames = new (std::nothrow) FileNames{};
        else
            fileNames->pathCount = 0;
    }
    if (state.cyclesPerSecond == 0)
        state.cyclesPerSecond = MeasureCyclesPerSecond();
    state.threadNames = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&::xodk_profile_threads));
    state.threadNameSlots = static_cast<uint32_t>(std::size(::xodk_profile_threads.entries));
    state.triggered = 0;
    state.triggerFrame = 0;
    triggerCountdown.store(-1);
    lastFrameEnd = 0;
    verticalBlankRead = verticalBlankWritten.load(std::memory_order_relaxed);
    state.written.store(0);
    state.frames = 0;
    bool draws = settings.draws || settings.captureFrame || settings.pictures;
    uint32_t interval = settings.drawFrameInterval != 0 ? settings.drawFrameInterval : 1;
    if (settings.captureFrame || settings.pictures)
        interval = 1;
    drawFrameInterval = interval;
    recordingDrawsEnabled = draws;
    state.drawFrameInterval = interval;
    state.options = (draws ? OPTION_DRAWS : 0) | (settings.captureFrame ? OPTION_CAPTURE_FRAME : 0) | (settings.pictures ? OPTION_PICTURES : 0)
                    | (settings.counters ? OPTION_COUNTERS : 0);
    // The pictures' memory: what was asked for, at most a third of what is free.
    delete[] pictureMemory;
    pictureMemory = nullptr;
    state.pictures = state.pictureBytes = state.pictureCount = state.pictureUsed = 0;
    if (settings.pictures) {
        size_t bytes = std::min(settings.pictureBytes, runtime::memory::GetAvailableMemoryBytes() / 3) & ~static_cast<size_t>(31);
        pictureMemory = new (std::nothrow) uint8_t[bytes];
        if (pictureMemory != nullptr) {
            state.pictures = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(pictureMemory));
            state.pictureBytes = static_cast<uint32_t>(bytes);
        }
    }
    picturesAsked.store(settings.pictures && pictureMemory != nullptr);
    // The stacks' ring: a power of two slots in what was asked for.
    delete[] stackSlots;
    stackSlots = nullptr;
    state.stacks = state.stackSlots = 0;
    state.stackWritten.store(0);
    uint32_t slots = 1;
    while (static_cast<size_t>(slots) * 2 * sizeof(StackSlot) <= settings.stackBytes)
        slots *= 2;
    if (settings.stackBytes >= sizeof(StackSlot)) {
        stackSlots = new (std::nothrow) StackSlot[slots];
        if (stackSlots != nullptr) {
            std::memset(static_cast<void *>(stackSlots), 0, slots * sizeof(StackSlot));
            state.stacks = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(stackSlots));
            state.stackSlots = slots;
        }
    }
    // The debug output's text ring.
    delete[] logRing;
    logRing = nullptr;
    state.logRing = state.logSize = 0;
    state.logWritten.store(0);
    logRing = new (std::nothrow) char[LOG_RING_BYTES];
    if (logRing != nullptr) {
        state.logRing = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(logRing));
        state.logSize = static_cast<uint32_t>(LOG_RING_BYTES);
    }
    // The frame summary ring and the frame's wait and draw counters.
    delete[] frameSummaries;
    frameSummaries = nullptr;
    state.frameSummaries = state.frameSummarySlots = 0;
    state.frameSummaryWritten.store(0);
    frameSummaries = new (std::nothrow) FrameSummary[FRAME_SUMMARY_SLOTS]{};
    if (frameSummaries != nullptr) {
        state.frameSummaries = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(frameSummaries));
        state.frameSummarySlots = FRAME_SUMMARY_SLOTS;
    }
    frameWaitCycles.store(0);
    frameDraws.store(0);
    // A what-if run starts fresh with each recording: whatIfActive waits for the next request to change it, and the
    // engine's own GPU frame timing starts again.
    state.whatIfActive = 0;
    detail::whatIfEpoch.store(0, std::memory_order_release);
    uint32_t captureDraws = std::clamp(settings.frameCaptureDraws, 1u, 8191u);
    state.frameCaptureDraws = captureDraws;
    state.frameCaptureSkip = settings.captureFrameAfterTrigger ? 0 : settings.captureFrameDelay;
    state.captureFrameTrigger = settings.captureFrameAfterTrigger ? 1 : 0;
    frameCapturePending.store(settings.captureFrame && !settings.captureFrameAfterTrigger);
    frameCaptureSkipRemaining.store(state.frameCaptureSkip);
    frameCaptureAfterTriggerActive.store(settings.captureFrame && settings.captureFrameAfterTrigger);
    frameCaptureAfterTriggerDone.store(false);
    frameAllocations.store(0);
    frameFrees.store(0);
    frameAllocatedBytes.store(0);
    frameFreedBytes.store(0);
    state.memorySnapshots = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(memorySnapshotEntries));
    state.memorySnapshotSlots = MEMORY_SNAPSHOT_SLOTS;
    state.memorySnapshotWritten.store(0);
    memorySnapshotRecorded = false;
    lastMemorySnapshot = 0;
    for (WaitSlot &slot : waitSlots) {
        slot.thread.store(0);
        slot.start.store(0);
    }
    FreeAllocationRecords();
    MakeAllocationRecords(settings);
    state.recording = 1;
    detail::recordingDraws.store(draws);
    frameCaptureAsked.store(false);
    gpuDraws.store(0);
    state.options |= allocationSlots != nullptr ? OPTION_ALLOCATIONS : 0;
    detail::recording.store(true);
    uint32_t epoch = detail::recordingEpoch.load(std::memory_order_relaxed) + 1;
    detail::recordingEpoch.store(epoch != 0 ? epoch : 1, std::memory_order_relaxed);
    detail::recordingAllocations.store(allocationSlots != nullptr);
    detail::recordingCounters.store(settings.counters);
    if (settings.counters)
        detail::ReadCounters(frameCounterStart0, frameCounterStart1);
    // The display refresh rate in millihertz (0 without a mode): the PC takes the frame budget from it.
    int refreshMilliHz = graphics::video::GetMode().refreshHz * 1000;
    detail::Write(EventType::START, nullptr, static_cast<int64_t>(state.cyclesPerSecond),
                  static_cast<uint16_t>(refreshMilliHz > 0 ? refreshMilliHz : 0));
    // The title's own budget, when it set one, overrides the display's period on the PC.
    if (uint32_t budget = frameBudgetMicroseconds.load(std::memory_order_relaxed); budget != 0)
        detail::Write(EventType::FRAME_BUDGET, nullptr, static_cast<int64_t>(budget));
    return StartResult::SUCCESS;
}

const char *DescribeStartResult(StartResult result)
{
    switch (result) {
    case StartResult::SUCCESS:
        return "recording";
    case StartResult::ALREADY_RECORDING:
        return "already recording";
    case StartResult::OUT_OF_MEMORY:
        return "no memory for the ring";
    }
    return "unknown";
}

void SetFrameBudget(float milliseconds)
{
    uint32_t microseconds = milliseconds > 0.0f ? static_cast<uint32_t>(std::min(milliseconds, 60000.0f) * 1000.0f + 0.5f) : 0;
    frameBudgetMicroseconds.store(microseconds, std::memory_order_relaxed);
    if (detail::recording.load(std::memory_order_relaxed))
        detail::Write(EventType::FRAME_BUDGET, nullptr, static_cast<int64_t>(microseconds));
}

float GetFrameBudget()
{
    if (uint32_t microseconds = frameBudgetMicroseconds.load(std::memory_order_relaxed); microseconds != 0)
        return static_cast<float>(microseconds) / 1000.0f;
    int refreshHz = graphics::video::GetMode().refreshHz;
    return refreshHz > 0 ? 1000.0f / static_cast<float>(refreshHz) : 16.7f;
}

void SetFrameTrigger(uint32_t milliseconds, uint32_t framesAfter)
{
    xodk_profile_state_block &state = xodk_profile_state;
    state.triggerFrameMs = milliseconds;
    state.triggerAfterFrames = framesAfter;
    state.triggered = 0;
    state.triggerFrame = 0;
    triggerMilliseconds.store(milliseconds, std::memory_order_relaxed);
    triggerAfterFrames.store(framesAfter, std::memory_order_relaxed);
    triggerCountdown.store(-1, std::memory_order_relaxed);
}

void Freeze()
{
    // Like Stop, but keeps the allocation records and pictures for the PC to read after the title stopped by itself.
    detail::recordingDraws.store(false);
    detail::capturingFrame.store(false);
    detail::capturingPictures.store(false);
    frameCaptureAsked.store(false);
    frameCapturePending.store(false);
    frameCaptureAfterTriggerActive.store(false);
    picturesAsked.store(false);
    detail::recording.store(false);
    detail::recordingAllocations.store(false);
    detail::recordingCounters.store(false);
    detail::drawCallSite = 0;
    recordingDrawsEnabled = false;
    xodk_profile_state.recording = 0;
    triggerMilliseconds.store(0, std::memory_order_relaxed);
    triggerCountdown.store(-1, std::memory_order_relaxed);
    lastFrameEnd = 0;
}

void Stop()
{
    triggerMilliseconds.store(0, std::memory_order_relaxed);
    triggerCountdown.store(-1, std::memory_order_relaxed);
    lastFrameEnd = 0;
    detail::recordingDraws.store(false);
    detail::capturingFrame.store(false);
    detail::capturingPictures.store(false);
    detail::recordingCounters.store(false);
    frameCaptureAsked.store(false);
    frameCapturePending.store(false);
    frameCaptureAfterTriggerActive.store(false);
    picturesAsked.store(false);
    detail::recording.store(false);
    detail::drawCallSite = 0;
    // The allocation records go back (the PC reads them before it asks for the stop); the stacks stay until the next Start
    // (the ring's events name them, and the PC may read after a title stops on its own).
    FreeAllocationRecords();
    xodk_profile_state.recording = 0;
    // The pictures' memory goes back (the PC reads the pictures before it asks for the stop).
    xodk_profile_state.pictures = xodk_profile_state.pictureBytes = 0;
    delete[] pictureMemory;
    pictureMemory = nullptr;
    // The debug output's text ring stays until the next Start, like the stacks' ring: its events remain readable.
}

bool IsRecording()
{
    return detail::recording.load();
}

uint32_t CapturedFrameDrawLimit()
{
    uint32_t limit = xodk_profile_state.frameCaptureDraws;
    return limit >= 1 && limit <= 8191 ? limit : 8191;
}

void NameThread(const char *name)
{
    if (name == nullptr)
        return;
    // The stack diagnostics show the same name.
    runtime::threads::NameCurrentThread(name);
    uint32_t thread = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(KeGetCurrentThread()));
    constexpr size_t NAME_BYTES = sizeof(::xodk_profile_threads.entries[0].name) - 1;
    size_t length = std::strlen(name);
    if (length > NAME_BYTES) {
        // Cut a long name before a character whose bytes go past the limit, not in the middle of a UTF-8 sequence.
        length = NAME_BYTES;
        while (length > 0 && (static_cast<unsigned char>(name[length]) & 0xC0) == 0x80)
            length--;
    }
    std::lock_guard<std::mutex> locked(threadNamesLock);
    xodk_profile_thread_names &table = ::xodk_profile_threads;
    size_t slot = 0;
    while (slot < table.count && table.entries[slot].thread != thread)
        slot++;
    bool added = slot == table.count;
    if (added && table.count == std::size(table.entries))
        return;
    std::memset(table.entries[slot].name, 0, sizeof(table.entries[slot].name));
    std::memcpy(table.entries[slot].name, name, length);
    table.entries[slot].thread = thread;
    if (added)
        table.count++;
}

namespace {
// Frames ended by EndFrame, and that count at the last gpu::FinishFrame: a FinishFrame ends a frame only when no EndFrame
// came since the one before it, so a title or an engine that ends its frames itself gets one frame a swap, not two.
uint32_t framesEndedByCall = 0;
uint32_t framesEndedByCallAtGpuFrame = 0;

void EndFrameNow();
}  // namespace

namespace detail {

void EndGpuFrame()
{
    if (framesEndedByCall != framesEndedByCallAtGpuFrame) {
        framesEndedByCallAtGpuFrame = framesEndedByCall;
        return;
    }
    EndFrameNow();
}

}  // namespace detail

void EndFrame()
{
    framesEndedByCall++;
    EndFrameNow();
}

namespace {

void EndFrameNow()
{
    xodk_profile_state_block &state = xodk_profile_state;
    if (state.whatIf != detail::whatIfMask.load(std::memory_order_relaxed)
        || state.whatIfSite != detail::whatIfSite.load(std::memory_order_relaxed)) {
        detail::whatIfMask.store(state.whatIf, std::memory_order_relaxed);
        detail::whatIfSite.store(state.whatIfSite, std::memory_order_relaxed);
        uint32_t epoch = detail::whatIfEpoch.load(std::memory_order_relaxed) + 1;
        if (epoch == 0)
            epoch = 1;
        detail::whatIfEpoch.store(epoch, std::memory_order_release);
        state.whatIfActive = state.frames + 1;
    }
    uint32_t request = state.request;
    if (request != 0) {
        // The request word is cleared once the request is done: the PC reads it to learn that the title answered, and a
        // start takes milliseconds (the ring is cleared, the clock measured). Cleared first, a read in between found no
        // request and no recording, which the PC takes for a title with no room for the ring.
        if (request == REQUEST_START) {
            Settings settings;
            if (state.requestedRingBytes != 0)
                settings.ringBytes = state.requestedRingBytes;
            settings.draws = (state.requestedOptions & OPTION_DRAWS) != 0;
            settings.captureFrame = (state.requestedOptions & OPTION_CAPTURE_FRAME) != 0;
            settings.frameCaptureDraws = state.requestedFrameCaptureDraws != 0 ? state.requestedFrameCaptureDraws : 8191;
            settings.captureFrameDelay = state.requestedFrameCaptureSkip;
            settings.captureFrameAfterTrigger = state.requestedCaptureFrameTrigger != 0;
            settings.pictures = (state.requestedOptions & OPTION_PICTURES) != 0;
            settings.allocations = (state.requestedOptions & OPTION_ALLOCATIONS) != 0;
            settings.drawFrameInterval = state.requestedDrawFrameInterval;
            settings.counters = (state.requestedOptions & OPTION_COUNTERS) != 0;
            static_cast<void>(Start(settings));
        } else if (request == REQUEST_STOP) {
            Stop();
        } else if (request == REQUEST_SNAPSHOT) {
            Snapshot();
        } else if (request == REQUEST_TRIGGER) {
            SetFrameTrigger(state.triggerFrameMs, state.triggerAfterFrames);
        } else if (request == REQUEST_DRAW_INTERVAL) {
            uint32_t interval = state.requestedDrawFrameInterval != 0 ? state.requestedDrawFrameInterval : 1;
            drawFrameInterval = interval;
            state.drawFrameInterval = interval;
            if (detail::recording.load(std::memory_order_relaxed))
                detail::recordingDraws.store(recordingDrawsEnabled && state.frames % interval == 0, std::memory_order_relaxed);
        } else if (request == REQUEST_FREEZE) {
            if (detail::recording.load(std::memory_order_relaxed))
                Freeze();
        }
        state.request = 0;
    }
    if (!detail::recording.load(std::memory_order_relaxed))
        return;
    // The vertical blanks since the last frame become events, each at its own time.
    detail::FlushVerticalBlanks();
    // A captured frame ends here; one asked for is the next (after its skipped frames, or the frame after a trigger).
    bool captureNow = false;
    if (frameCapturePending.load(std::memory_order_relaxed)) {
        uint32_t skip = frameCaptureSkipRemaining.load(std::memory_order_relaxed);
        if (skip > 0) {
            frameCaptureSkipRemaining.store(skip - 1, std::memory_order_relaxed);
        } else {
            captureNow = true;
            frameCapturePending.store(false, std::memory_order_relaxed);
        }
    }
    detail::capturingFrame.store(captureNow);
    // The pictures' frame: the first one that is not the timed one.
    bool pictures = !detail::capturingFrame.load() && picturesAsked.exchange(false);
    detail::capturingPictures.store(pictures);
    uint64_t now = __builtin_ia32_rdtsc();
    uint64_t frameCycles = lastFrameEnd != 0 ? now - lastFrameEnd : 0;
    lastFrameEnd = now;
    state.frames++;
    detail::Write(EventType::FRAME, nullptr, state.frames);
    if (pushBufferPosition != nullptr) {
        detail::Write(EventType::FRAME_POSITION, nullptr, static_cast<int64_t>(pushBufferPosition()),
                      static_cast<uint16_t>(state.frames));
    }
    uint32_t freeMemory = static_cast<uint32_t>(runtime::memory::GetAvailableMemoryBytes());
    detail::Write(EventType::COUNT, "free memory", static_cast<int64_t>(freeMemory));
    // The C library's heap: what the title and the SDK allocated from it (new, malloc). Once every 60 frames: mallinfo
    // walks the heap, 0.27 ms a frame in a title with a large one on a 1.4.
    if (state.frames % HEAP_COUNT_FRAMES == 1)
        detail::Write(EventType::COUNT, "heap used", static_cast<int64_t>(mallinfo().uordblks));
    if (detail::recordingCounters.load(std::memory_order_relaxed)) {
        uint32_t low0, low1;
        detail::ReadCounters(low0, low1);
        uint64_t packed = static_cast<uint64_t>(low0 - frameCounterStart0) | (static_cast<uint64_t>(low1 - frameCounterStart1) << 32);
        detail::Write(EventType::FRAME_COUNTERS, nullptr, static_cast<int64_t>(packed), static_cast<uint16_t>(state.frames));
        frameCounterStart0 = low0;
        frameCounterStart1 = low1;
    }
    // Draws are recorded in every drawFrameInterval-th frame.
    detail::recordingDraws.store(recordingDrawsEnabled && (drawFrameInterval <= 1 || state.frames % drawFrameInterval == 0),
                                 std::memory_order_relaxed);
    // The frame summary record (for the PC's live view).
    if (frameSummaries != nullptr && state.frameSummarySlots > 0) {
        // Over budget: 3% over the title's frame budget (SetFrameBudget), else over the display's frame period.
        int refreshHz = graphics::video::GetMode().refreshHz;
        uint32_t budgetMicroseconds = frameBudgetMicroseconds.load(std::memory_order_relaxed);
        uint32_t flags = 0;
        if ((budgetMicroseconds != 0 || refreshHz > 0) && frameCycles != 0) {
            uint64_t budget = budgetMicroseconds != 0
                ? static_cast<uint64_t>(state.cyclesPerSecond) * budgetMicroseconds * 103 / 100000000u
                : static_cast<uint64_t>(state.cyclesPerSecond) * 103 / (100u * static_cast<uint64_t>(refreshHz));
            if (frameCycles > budget)
                flags |= 1;
        }
        uint32_t slotIndex = state.frameSummaryWritten.load(std::memory_order_relaxed) % state.frameSummarySlots;
        FrameSummary &summary = frameSummaries[slotIndex];
        summary.endTime = now;
        summary.eventIndex = state.written.load(std::memory_order_relaxed);
        summary.frameCycles = static_cast<uint32_t>(std::min<uint64_t>(frameCycles, 0xFFFFFFFF));
        summary.waitCycles = static_cast<uint32_t>(std::min<uint64_t>(frameWaitCycles.exchange(0, std::memory_order_relaxed), 0xFFFFFFFF));
        summary.gpuNanoseconds = 0;
        summary.draws = frameDraws.exchange(0, std::memory_order_relaxed);
        summary.freeMemory = freeMemory;
        summary.flags = flags;
        summary.frame = state.frames;
        uint32_t written = state.frameSummaryWritten.load(std::memory_order_relaxed);
        state.frameSummaryWritten.store(written + 1, std::memory_order_release);
    }
    // The heap's allocations and frees this frame, and the audio hardware's figures.
    detail::Write(EventType::COUNT, "allocations a frame", static_cast<int64_t>(frameAllocations.exchange(0, std::memory_order_relaxed)));
    detail::Write(EventType::COUNT, "frees a frame", static_cast<int64_t>(frameFrees.exchange(0, std::memory_order_relaxed)));
    detail::Write(EventType::COUNT, "allocated bytes a frame",
                  static_cast<int64_t>(frameAllocatedBytes.exchange(0, std::memory_order_relaxed)));
    detail::Write(EventType::COUNT, "freed bytes a frame", static_cast<int64_t>(frameFreedBytes.exchange(0, std::memory_order_relaxed)));
    AudioStatisticsProvider provider = audioProvider.load(std::memory_order_relaxed);
    if (provider != nullptr) {
        AudioStatistics audio{};
        provider(&audio);
        if (audio.voicesTotal != 0) {
            detail::Write(EventType::COUNT, "audio voices in use", audio.voicesInUse);
            detail::Write(EventType::COUNT, "audio voices total", audio.voicesTotal);
        }
        int32_t buffered = audioStreamBufferedMilliseconds.load(std::memory_order_relaxed);
        if (buffered >= 0)
            detail::Write(EventType::COUNT, "audio stream buffered ms", buffered);
        if (audio.dspLoadValid != 0)
            detail::Write(EventType::COUNT, "audio dsp load", audio.dspLoadPermille);
    }
    // The memory snapshot: the first frame of a recording, and whenever a Snapshot was asked for.
    uint32_t currentSnapshot = snapshotNumber.load(std::memory_order_relaxed);
    if (!memorySnapshotRecorded || currentSnapshot != lastMemorySnapshot) {
        RecordMemorySnapshot(currentSnapshot);
        memorySnapshotRecorded = true;
        lastMemorySnapshot = currentSnapshot;
    }
    // The rolling-buffer trigger: a frame over the threshold arms it; framesAfter frames later recording freezes.
    bool freeze = false;
    uint32_t milliseconds = triggerMilliseconds.load(std::memory_order_relaxed);
    if (milliseconds != 0) {
        int32_t countdown = triggerCountdown.load(std::memory_order_relaxed);
        if (countdown < 0) {
            uint64_t threshold = static_cast<uint64_t>(milliseconds) * state.cyclesPerSecond / 1000;
            if (frameCycles > threshold) {
                state.triggered = 1;
                state.triggerFrame = state.frames;
                countdown = static_cast<int32_t>(triggerAfterFrames.load(std::memory_order_relaxed));
                triggerCountdown.store(countdown, std::memory_order_relaxed);
                freeze = countdown == 0;
                if (frameCaptureAfterTriggerActive.load(std::memory_order_relaxed)
                    && !frameCaptureAfterTriggerDone.exchange(true, std::memory_order_relaxed)) {
                    // The next frame is the captured one: its draws see capturingFrame set.
                    detail::capturingFrame.store(true);
                    frameCaptureAfterTriggerActive.store(false);
                }
            }
        } else {
            countdown--;
            triggerCountdown.store(countdown, std::memory_order_relaxed);
            freeze = countdown == 0;
        }
    }
    if (freeze)
        Freeze();
}

}  // namespace

const char *KeepPath(const char *path)
{
    if (!detail::recording.load(std::memory_order_relaxed) || path == nullptr)
        return nullptr;
    std::lock_guard<std::mutex> locked(fileNamesLock);
    if (fileNames == nullptr)
        return OTHER_PATHS;
    // The end of a long path says the most: its file's name.
    size_t length = std::strlen(path);
    const char *kept = length < PATH_BYTES ? path : path + length - (PATH_BYTES - 1);
    for (size_t index = 0; index < fileNames->pathCount; index++) {
        if (std::strcmp(fileNames->paths[index], kept) == 0)
            return fileNames->paths[index];
    }
    if (fileNames->pathCount == PATHS)
        return OTHER_PATHS;
    char *slot = fileNames->paths[fileNames->pathCount++];
    std::strncpy(slot, kept, PATH_BYTES - 1);
    slot[PATH_BYTES - 1] = '\0';
    return slot;
}

const char *KeepName(std::string_view text)
{
    // A name over the limit loses its tail, cut before a UTF-8 character's bytes, not inside it.
    size_t length = text.size();
    if (length > RUNTIME_NAME_BYTES - 1) {
        length = RUNTIME_NAME_BYTES - 1;
        while (length > 0 && (static_cast<unsigned char>(text[length]) & 0xC0) == 0x80)
            length--;
    }
    char kept[RUNTIME_NAME_BYTES];
    if (length > 0)
        std::memcpy(kept, text.data(), length);
    kept[length] = '\0';
    std::lock_guard<std::mutex> locked(runtimeNamesLock);
    if (runtimeNames == nullptr) {
        runtimeNames = new (std::nothrow) RuntimeNames{};
        if (runtimeNames == nullptr)
            return OTHER_NAMES;
    }
    for (size_t index = 0; index < runtimeNames->count; index++) {
        if (std::strcmp(runtimeNames->names[index], kept) == 0)
            return runtimeNames->names[index];
    }
    if (runtimeNames->count == RUNTIME_NAMES)
        return OTHER_NAMES;
    char *slot = runtimeNames->names[runtimeNames->count++];
    std::memcpy(slot, kept, length + 1);
    return slot;
}

void RememberFile(void *handle, const char *keptPath)
{
    if (keptPath == nullptr || handle == nullptr)
        return;
    std::lock_guard<std::mutex> locked(fileNamesLock);
    if (fileNames == nullptr)
        return;
    // The handle's own place if it has one (a handle number used again), else the first free one; a full table drops it.
    size_t free = HANDLES;
    for (size_t index = 0; index < HANDLES; index++) {
        if (fileNames->handles[index] == handle) {
            fileNames->handlePaths[index] = keptPath;
            return;
        }
        if (fileNames->handles[index] == nullptr && free == HANDLES)
            free = index;
    }
    if (free < HANDLES) {
        fileNames->handles[free] = handle;
        fileNames->handlePaths[free] = keptPath;
    }
}

void ForgetFile(void *handle)
{
    if (!detail::recording.load(std::memory_order_relaxed))
        return;
    std::lock_guard<std::mutex> locked(fileNamesLock);
    if (fileNames == nullptr)
        return;
    for (size_t index = 0; index < HANDLES; index++) {
        if (fileNames->handles[index] == handle)
            fileNames->handles[index] = nullptr;
    }
}

const char *PathOf(void *handle)
{
    std::lock_guard<std::mutex> locked(fileNamesLock);
    if (fileNames != nullptr) {
        for (size_t index = 0; index < HANDLES; index++) {
            if (fileNames->handles[index] == handle)
                return fileNames->handlePaths[index];
        }
    }
    return EARLIER_FILE;
}

uint16_t *NextPicture(uint32_t width, uint32_t height, uint32_t *offset)
{
    xodk_profile_state_block &state = xodk_profile_state;
    if (!detail::capturingPictures.load(std::memory_order_relaxed) || pictureMemory == nullptr || width == 0 || height == 0 || width > 0xFFFF
        || height > 0xFFFF)
        return nullptr;
    // A picture: its width and height (u16 each), then its pixels, after the pictures before it.
    size_t bytes = 4 + static_cast<size_t>(width) * height * 2;
    if (state.pictureUsed + bytes > state.pictureBytes)
        return nullptr;
    *offset = state.pictureUsed;
    auto *header = reinterpret_cast<uint16_t *>(pictureMemory + state.pictureUsed);
    header[0] = static_cast<uint16_t>(width);
    header[1] = static_cast<uint16_t>(height);
    state.pictureUsed += static_cast<uint32_t>(bytes);
    state.pictureCount++;
    return header + 2;
}

void RecordDrawPicture(uint32_t drawEvent, uint32_t offset, bool upsideDown)
{
    if (!detail::recording.load(std::memory_order_relaxed))
        return;
    // The name field holds the draw's sequence number, its index + 1 (EventType::DRAW_PICTURE).
    detail::Write(EventType::DRAW_PICTURE, reinterpret_cast<const char *>(static_cast<uintptr_t>(drawEvent + 1)),
                  static_cast<int64_t>(offset | (static_cast<uint64_t>(upsideDown ? 1 : 0) << 32)));
}

void Snapshot()
{
    snapshotNumber.fetch_add(1, std::memory_order_relaxed);
}

uint32_t GetSnapshotNumber()
{
    return snapshotNumber.load(std::memory_order_relaxed);
}

void BeginSnapshot(const char *owner, uint32_t resources)
{
    if (detail::recording.load(std::memory_order_relaxed))
        detail::Write(EventType::SNAPSHOT, owner, resources, static_cast<uint16_t>(snapshotNumber.load(std::memory_order_relaxed)));
}

void RecordResource(const Resource &resource)
{
    if (!detail::recording.load(std::memory_order_relaxed))
        return;
    // Both places claimed at once, so that the resource's events stay together whatever other threads write.
    uint32_t index = xodk_profile_state.written.fetch_add(2, std::memory_order_relaxed);
    uint64_t sized = resource.bytes | (static_cast<uint64_t>(resource.name) << 32);
    uint64_t shape = resource.width | (static_cast<uint64_t>(resource.height) << 16) | (static_cast<uint64_t>(resource.depth) << 32) |
                     (static_cast<uint64_t>(resource.format) << 48);
    detail::WriteAt(index, EventType::RESOURCE, resource.kind, static_cast<int64_t>(sized), resource.levels);
    // The name field holds the site's address, not a name (EventType::RESOURCE_SHAPE).
    detail::WriteAt(index + 1, EventType::RESOURCE_SHAPE, reinterpret_cast<const char *>(static_cast<uintptr_t>(resource.site)),
                    static_cast<int64_t>(shape), resource.faces);
}

uint32_t RecordDraw(const DrawRecord &record)
{
    if (!detail::recordingDraws.load(std::memory_order_relaxed))
        return NO_EVENT;
    frameDraws.fetch_add(1, std::memory_order_relaxed);
    // Four places claimed at once, so that the draw's events stay together whatever other threads write.
    uint32_t index = xodk_profile_state.written.fetch_add(4, std::memory_order_relaxed);
    auto field = [](uint32_t cycles) {
        return static_cast<uint64_t>(std::min<uint32_t>(cycles, 0xFFFF));
    };
    uint64_t draw = record.cycles | (static_cast<uint64_t>(record.elements) << 32);
    // The name field holds the call site's address, not a name (EventType::DRAW).
    detail::WriteAt(index, EventType::DRAW, reinterpret_cast<const char *>(static_cast<uintptr_t>(record.callSite)), static_cast<int64_t>(draw), 0);
    uint64_t parts = field(record.stateCycles) | (field(record.programCycles) << 16) | (field(record.stageCycles) << 32)
                     | (field(record.combinerCycles) << 48);
    auto arrays = static_cast<uint16_t>(std::min<uint32_t>(record.arrayCycles / 16, 0xFFFF));
    detail::WriteAt(index + 1, EventType::DRAW_PARTS, nullptr, static_cast<int64_t>(parts), arrays);
    auto copied = static_cast<uint16_t>(std::min<uint32_t>((record.stagedBytes + 63) / 64, 0xFFFF));
    detail::WriteAt(index + 2, EventType::DRAW_STATE, nullptr, record.groups, copied);
    uint64_t setup = field(record.checkCycles) | (field(record.claimCycles) << 16) | (field(record.setupCycles) << 32)
                     | (field(record.blockCycles) << 48);
    detail::WriteAt(index + 3, EventType::DRAW_SETUP, nullptr, static_cast<int64_t>(setup), 0);
    return index;
}

uint32_t RecordingEpoch()
{
    return detail::recordingEpoch.load(std::memory_order_relaxed);
}

void RequestWhatIf(uint32_t mask, uint32_t site)
{
    xodk_profile_state_block &state = xodk_profile_state;
    state.whatIfSite = site;
    state.whatIf = mask;
}

uint32_t WhatIfMask()
{
    return detail::whatIfMask.load(std::memory_order_acquire);
}

uint32_t WhatIfSite()
{
    return detail::whatIfSite.load(std::memory_order_relaxed);
}

int WhatIfEpoch()
{
    return static_cast<int>(detail::whatIfEpoch.load(std::memory_order_acquire));
}

void RecordPipelineCombiners(uint32_t setupNumber, uint16_t stageCount, uint64_t value)
{
    if (!detail::recordingDraws.load(std::memory_order_relaxed))
        return;
    detail::Write(EventType::PIPELINE_COMBINERS, reinterpret_cast<const char *>(static_cast<uintptr_t>(setupNumber)),
                  static_cast<int64_t>(value), stageCount);
}

void RecordPipelineProgram(uint32_t serialLow, uint16_t slots, uint64_t value)
{
    if (!detail::recordingDraws.load(std::memory_order_relaxed))
        return;
    detail::Write(EventType::PIPELINE_PROGRAM, reinterpret_cast<const char *>(static_cast<uintptr_t>(serialLow)),
                  static_cast<int64_t>(value), slots);
}

void RecordDrawPipeline(uint32_t setupNumber, uint64_t value, uint16_t extra)
{
    if (!detail::recordingDraws.load(std::memory_order_relaxed))
        return;
    detail::Write(EventType::DRAW_PIPELINE, reinterpret_cast<const char *>(static_cast<uintptr_t>(setupNumber)),
                  static_cast<int64_t>(value), extra);
}

void RecordDrawSampling(uint64_t value, uint16_t extra)
{
    if (!detail::recordingDraws.load(std::memory_order_relaxed))
        return;
    detail::Write(EventType::DRAW_SAMPLING, nullptr, static_cast<int64_t>(value), extra);
}

void RecordTarget(uint32_t targetNumber, uint64_t value)
{
    if (!detail::recording.load(std::memory_order_relaxed))
        return;
    detail::Write(EventType::TARGET, reinterpret_cast<const char *>(static_cast<uintptr_t>(targetNumber)),
                  static_cast<int64_t>(value));
}

void RecordDrawGeometry(uint32_t misses, uint32_t triangles, uint16_t cacheSize)
{
    if (!detail::recordingDraws.load(std::memory_order_relaxed))
        return;
    uint64_t value = static_cast<uint64_t>(misses) | (static_cast<uint64_t>(triangles) << 32);
    detail::Write(EventType::DRAW_GEOMETRY, nullptr, static_cast<int64_t>(value), cacheSize);
}

void RecordDrawPosition(uint32_t offset)
{
    if (!detail::recordingDraws.load(std::memory_order_relaxed))
        return;
    detail::Write(EventType::DRAW_POSITION, nullptr, static_cast<int64_t>(offset));
}

void SetPushBufferPosition(uint32_t base, uint32_t size, PushBufferPositionFunction currentOffset)
{
    xodk_profile_state_block &state = xodk_profile_state;
    state.pushBufferBase = base;
    state.pushBufferSize = size;
    pushBufferPosition = currentOffset;
}

void RecordDrawGpu(uint32_t drawEvent, uint32_t nanoseconds, uint32_t pixels)
{
    if (!detail::recording.load(std::memory_order_relaxed))
        return;
    gpuDraws.fetch_add(1, std::memory_order_relaxed);
    // The name field holds the draw's sequence number, its index + 1 (EventType::DRAW_GPU).
    detail::Write(EventType::DRAW_GPU, reinterpret_cast<const char *>(static_cast<uintptr_t>(drawEvent + 1)),
                  static_cast<int64_t>(nanoseconds | (static_cast<uint64_t>(pixels) << 32)));
}

Statistics GetStatistics()
{
    const xodk_profile_state_block &state = xodk_profile_state;
    uint64_t written = state.written.load();
    uint64_t overwritten = written > state.capacity ? written - state.capacity : 0;
    return Statistics{written, overwritten, state.frames, gpuDraws.load(std::memory_order_relaxed), state.allocationsMade, outstandingAllocations};
}

void BeginBlock(BlockKind kind, const void *object)
{
    if (!detail::recording.load(std::memory_order_relaxed))
        return;
    auto *name = const_cast<char *>(static_cast<const char *>(object));
    detail::Write(EventType::BLOCK_BEGIN, name, RecordStack(), static_cast<uint16_t>(kind));
}

void EndBlock(BlockKind kind, const void *object)
{
    if (!detail::recording.load(std::memory_order_relaxed))
        return;
    auto *name = const_cast<char *>(static_cast<const char *>(object));
    detail::Write(EventType::BLOCK_END, name, 0, static_cast<uint16_t>(kind));
}

uint32_t RecordStack()
{
    xodk_profile_state_block &state = xodk_profile_state;
    StackSlot *slots = stackSlots;
    if (!detail::recording.load(std::memory_order_relaxed) || slots == nullptr)
        return 0;
    uint32_t number = state.stackWritten.fetch_add(1, std::memory_order_relaxed) + 1;
    StackSlot &slot = slots[(number - 1) & (state.stackSlots - 1)];
    slot.number = 0;
    CopyStack(slot.copy);
    slot.number = number;
    return number;
}

void RecordAllocation(const void *memory, size_t bytes)
{
    frameAllocations.fetch_add(1, std::memory_order_relaxed);
    frameAllocatedBytes.fetch_add(bytes, std::memory_order_relaxed);
    if (!detail::recordingAllocations.load(std::memory_order_relaxed))
        return;
    xodk_profile_state_block &state = xodk_profile_state;
    LockAllocations();
    if (allocationSlots == nullptr) {
        UnlockAllocations();
        return;
    }
    state.allocationsMade++;
    state.allocationBytesMade += static_cast<uint32_t>(bytes);
    if (freeAllocationSlots == 0) {
        state.allocationsUntracked++;
        UnlockAllocations();
        return;
    }
    AllocationSlot &slot = allocationSlots[freeAllocationSlots - 1];
    uint32_t index = freeAllocationSlots;
    freeAllocationSlots = slot.next;
    auto address = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(memory));
    slot.address = address;
    slot.bytes = static_cast<uint32_t>(bytes);
    slot.frame = state.frames;
    CopyStack(slot.copy);
    slot.site = FindOrCreateAllocationSite(slot.copy, static_cast<uint32_t>(bytes));
    uint32_t &bucket = allocationBuckets[BucketOf(address)];
    slot.next = bucket;
    bucket = index;
    outstandingAllocations++;
    UnlockAllocations();
}

void RecordFree(const void *memory, size_t bytes)
{
    frameFrees.fetch_add(1, std::memory_order_relaxed);
    if (!detail::recordingAllocations.load(std::memory_order_relaxed)) {
        frameFreedBytes.fetch_add(bytes, std::memory_order_relaxed);
        return;
    }
    LockAllocations();
    if (allocationSlots == nullptr) {
        frameFreedBytes.fetch_add(bytes, std::memory_order_relaxed);
        UnlockAllocations();
        return;
    }
    auto address = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(memory));
    size_t freed = bytes;
    // Its record, if it was allocated while recording: taken off its bucket's chain and put on the unused one.
    uint32_t *link = &allocationBuckets[BucketOf(address)];
    while (*link != 0) {
        AllocationSlot &slot = allocationSlots[*link - 1];
        if (slot.address == address) {
            freed = slot.bytes;
            if (slot.site != 0 && allocationSites != nullptr && slot.site <= xodk_profile_state.allocationSiteSlots) {
                AllocationSite &site = allocationSites[slot.site - 1];
                if (site.key != 0) {
                    site.frees++;
                    site.freedBytes += slot.bytes;
                }
            }
            uint32_t index = *link;
            *link = slot.next;
            slot.address = 0;
            slot.next = freeAllocationSlots;
            freeAllocationSlots = index;
            outstandingAllocations--;
            break;
        }
        link = &slot.next;
    }
    frameFreedBytes.fetch_add(freed, std::memory_order_relaxed);
    UnlockAllocations();
}

void SetAudioStatisticsProvider(AudioStatisticsProvider provider)
{
    audioProvider.store(provider, std::memory_order_release);
}

void SetAudioStreamBufferedMilliseconds(int32_t milliseconds)
{
    audioStreamBufferedMilliseconds.store(milliseconds, std::memory_order_relaxed);
}

}  // namespace xodk::profile
