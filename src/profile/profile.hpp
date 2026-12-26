// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profiler's recorder: what a title's frames, threads and waits do, as time-stamped events in a ring of memory, for
// `xodk profile` on the PC to read through the console's debugger and show (the timeline in VS Code's extension, a report
// for agents). The C API is <xodk/profile/profile.h>.
//
// Off by default: until Start (or `xodk profile capture`, which asks a running title to start), each probe costs one
// test of a flag. Recording, an event costs a read of the processor's clock and a few stores (no lock); the ring holds
// RING_BYTES / EVENT_BYTES events, the oldest overwritten first.
//
//     xodk::profile::Start();                     // or let `xodk profile capture` start it
//     for (;;) {
//         {
//             XODK_PROFILE_SCOPE("simulate");     // a span on this thread's track
//             Simulate();
//         }
//         xodk::profile::Count("enemies", enemies.size());
//         Draw();
//         SDL_GL_SwapWindow(window);              // the SDK marks the frame, the swap's wait and the GPU's passes
//     }
//
// The SDK records its own events where they matter: each frame (OpenGL's swap, the canvas and SDL's renderer), the swap's
// wait, the CPU's waits for push buffer and staging room, the GPU's time for each frame and pass (with frame statistics,
// <xodk/graphics/gl/frame_statistics.hpp>), and free memory and the GPU heap each frame. Names are string literals: the
// ring keeps their addresses, and the PC reads the text from the console.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace xodk::profile {

// The ring's size by default, and the bytes of one event.
inline constexpr size_t DEFAULT_RING_BYTES = 2 * 1024 * 1024;
inline constexpr size_t EVENT_BYTES = 32;

// What an event records (the ring's format, which `xodk profile` reads; tools/xodk/xodk.py mirrors it).
enum class EventType : uint8_t {
    START = 1,        // recording started: value is the processor's clock in cycles a second; extra: the display refresh rate in
                      // millihertz (0 when no mode was set)
    SCOPE_BEGIN = 2,  // a span starts on the thread
    SCOPE_END = 3,    // and ends
    MARK = 4,         // a moment, with value
    COUNT = 5,        // a counter's value
    FRAME = 6,        // a frame ended: value is its number
    WAIT_BEGIN = 7,   // the thread waits for the GPU (push buffer or staging room, a back buffer)
    WAIT_END = 8,
    GPU_FRAME = 9,    // the GPU's time for a frame, in nanoseconds (read a few frames later); extra: the frame's number
    GPU_PASS = 10,    // the GPU's time for a pass of that frame (frame statistics' passes)
    // Per-draw detail (Settings::draws), three events in a row on the drawing thread:
    DRAW = 11,        // value: the draw call's cycles (low 32 bits) and its indices or vertices (high 32 bits); name: the
                      // address the GL entry point that drew returns to (its caller's code, not a name; 0: the SDK's own)
    DRAW_PARTS = 12,  // value: cycles in four 16-bit fields: state groups, vertex program, texture stages, combiners;
                      // extra: arrays copied (cycles / 16)
    DRAW_STATE = 13,  // value: the state groups sent (a bit each, DrawGroup); extra: bytes of arrays copied / 64
    // In a frame capture (Settings::captureFrame), once the GPU has drawn the frame: name holds the DRAW event's sequence
    // number (not an address); value: the GPU's nanoseconds from the end of the draw before (low 32 bits) and the pixels the
    // draw wrote (high 32 bits).
    DRAW_GPU = 14,
    // A resource inventory (Snapshot): SNAPSHOT starts one owner's list (name: the owner; value: the resources that
    // follow), then two events a resource. RESOURCE: name: its kind; value: its bytes (low 32 bits) and its GL name
    // (high 32 bits); extra: its mipmap levels. RESOURCE_SHAPE: value: width, height, depth and format (16 bits each,
    // from the lowest); extra: its faces; name: the address of the code that made it (Resource::site; not a name).
    SNAPSHOT = 15,
    RESOURCE = 16,
    RESOURCE_SHAPE = 17,
    // A file's open, read, write or seek on the calling thread (BeginFile, EndFile): name: its path, kept by the profiler
    // (KeepPath); extra: the FileOperation. FILE_CALL_BEGIN's value: the number of the stack copied at the call
    // (RecordStack; 0: none). FILE_CALL_END's value: the bytes moved (a seek's new position; -1: it failed).
    FILE_CALL_BEGIN = 18,
    FILE_CALL_END = 19,
    // A draw's picture (Settings::pictures): name holds the DRAW event's sequence number; value: the picture's offset in the
    // pictures' memory (low 32 bits) and 1 in bit 32 when its rows run bottom to top (a framebuffer object's).
    DRAW_PICTURE = 20,
    // value: cycles in four 16-bit fields: the draw's checks, the GPU claim and texture bindings, the vertex setup, the
    // push buffer block (DrawRecord); follows DRAW_STATE.
    DRAW_SETUP = 21,
    // A line of the title's debug output: value: its position in the text ring (low 32 bits) and its length (high 32 bits).
    LOG = 22,
    // A vertical blank at the GPU: time is the blank's time-stamp counter reading (written at the frame's EndFrame).
    VBLANK = 23,
    // Per-frame hardware counters (Settings::counters): value: counter 0's delta (low 32 bits) and counter 1's (high 32
    // bits); extra: the frame number's low 16 bits.
    FRAME_COUNTERS = 24,
    // A span's hardware counters (Scope): name: the span's name; value: counter 0's delta (low 32 bits) and counter 1's
    // (high 32 bits); follows the span's SCOPE_END.
    SCOPE_COUNTERS = 25,
    // A blocking wait starts and ends (BlockKind): name: the blocked object's address (0: none); value: the number of the
    // stack copied at the start (RecordStack; 0: none); extra: the BlockKind.
    BLOCK_BEGIN = 26,
    BLOCK_END = 27,
    // A file call's position after it (RecordFileOffset): name: its path (BeginFile's); value: the new position in bytes
    // from the file's start (-1 unknown); extra: the FileOperation.
    FILE_OFFSET = 28,
    // The title's frame budget (SetFrameBudget): value: microseconds (0: the display's frame period). Written at Start
    // when the title set one, and at each change while recording.
    FRAME_BUDGET = 29,
    // NV2A pipeline records (written while draws are recorded; profiling_format.md documents their values):
    // PIPELINE_COMBINERS: name: the combiner set-up's number; extra: general stages; value: dead stages (bits 0-7),
    //   copy-only stages (8-15), texture units the combiners read (16-19), texture units enabled (20-23), constants
    //   read per stage (24-39), final combiner inputs in use (40-47), flags (48-50: fog, secondary colour, per-stage
    //   constants), texture shader inputs read (51-54).
    PIPELINE_COMBINERS = 64,
    // PIPELINE_PROGRAM: name: the program serial's low 32 bits; extra: slots; value: kind (bits 0-1: ARB, NV,
    //   clip-plane variant), attributes read (2-17), outputs written (18-33), constants read (34-41).
    PIPELINE_PROGRAM = 65,
    // DRAW_PIPELINE: after DRAW_SETUP; name: the combiner set-up's number; extra: primitive kind (0-3), indexed (4),
    //   vertex source (5-6: buffer, client arrays, immediate, display list), vertex program on (7), lights enabled (8-11),
    //   texture shader on (12), depth function GL_ALWAYS with depth writes on (13); value: program serial low 16 bits
    //   (0-15), bytes per vertex (16-23), depth facts (24-31: culling on, stencil fail op, 16-bit depth, title turned it
    //   off), blend on (32), alpha test on (33), depth write on (34), stencil on (35), colour write mask (36-39).
    DRAW_PIPELINE = 66,
    // DRAW_SAMPLING: when a texture stage changed; value: 16 bits per unit (enabled, has mipmaps, minify filter class
    //   2 bits, magnify linear, anisotropy log2 2 bits, swizzled, compressed, texture shader mode class 3 bits, taken by
    //   a clip plane, texture size class 3 bits: 1..32, 64, 128, 256, 512, 1024, 2048, 4096); extra: units whose stage
    //   runs without a texture read.
    DRAW_SAMPLING = 67,
    // TARGET: a render target's facts, written when the target changes or a recording starts; name: the target's number
    //   in the recording; value: width (bits 0-11), height (12-23), samples code (24-25: 0 one, 1 two, 2 four), colour
    //   format code (26-29: 0 none, 1 RGB565, 2 RGB555, 3 RGBA8888, 4 RGB888, 5 RGBA4444, 6 other), depth format code
    //   (30-32: 0 none, 1 Z16, 2 Z24S8), flags (33-39: has colour, has depth, has stencil, swizzled power-of-two,
    //   colour stand-in, depth buffer tiled, depth buffer compressed), depth buffer source (40-42: 0 none, 1 window,
    //   2 multisampled buffers, 3 renderbuffer, 4 texture), depth tile (43-45), depth compression first tag (46-62),
    //   multisample filter nicest (63).
    TARGET = 68,
    // DRAW_GEOMETRY: in a captured frame, follows an indexed draw's DRAW_PIPELINE; value: the FIFO vertex cache model's
    //   misses (low 32 bits) and triangles drawn (high 32 bits); extra: the cache's entries.
    DRAW_GEOMETRY = 69,
    // DRAW_POSITION: after a draw's DRAW event while draws are recorded; value: the byte offset in the push buffer
    // ring where the draw's first block starts.
    DRAW_POSITION = 70,
    // FRAME_POSITION: at each swap while recording; value: the push buffer ring's put position in bytes at the swap;
    // extra: the frame number's low 16 bits.
    FRAME_POSITION = 71,
    // Event types 72 to 79 are reserved for future NV2A records; 30 to 63 are unassigned.
};

// What a thread is blocked on (BLOCK_BEGIN and BLOCK_END's extra).
enum class BlockKind : uint16_t {
    SLEEP,
    CRITICAL_SECTION,
    EVENT,
    SEMAPHORE,
    MUTEX,
    THREAD_JOIN,
    OTHER,
};

enum class FileOperation : uint16_t {
    OPEN,
    READ,
    WRITE,
    SEEK,
};

// The state groups a draw sent (DRAW_STATE's bits), as the report names them.
enum class DrawGroup : uint8_t {
    TRANSFORM, TEXTURE_MATRICES, LIGHTS, FOG, TEXTURE_STAGES, COMBINERS, COMBINER_CONSTANTS, RASTER, BLEND, DEPTH, STENCIL,
    SCISSOR, VERTEX_PROGRAM, PROGRAM_CONSTANTS, VIEWPORT, OTHER,
};

// One event as the ring holds it (EVENT_BYTES).
struct Event {
    uint64_t time;       // the processor's clock (rdtsc)
    uint32_t sequence;   // the event's number since Start, plus 1 (0: not written yet)
    uint32_t thread;     // the thread that wrote it (its kernel thread object)
    uint32_t name;       // the address of its name (a string literal), or 0
    uint8_t type;        // EventType
    uint8_t check;       // the sequence's low byte again: a half left from an earlier lap does not match
    uint16_t extra;      // GPU events: the frame's number (its low 16 bits)
    int64_t value;
};
static_assert(sizeof(Event) == EVENT_BYTES);

namespace detail {
// Whether recording is on: the probes' one test; and whether draws are recorded in detail.
extern std::atomic<bool> recording;
extern std::atomic<bool> recordingDraws;
extern std::atomic<bool> recordingAllocations;
// The return address of the GL entry point drawing now, while draws are recorded (DrawCallSite); 0 outside one.
extern uint32_t drawCallSite;
extern std::atomic<bool> capturingFrame;
extern std::atomic<bool> capturingPictures;
// Incremented by each Start, so per-recording pipeline state knows when to record its set-ups and programs again.
extern std::atomic<uint32_t> recordingEpoch;
// The what-if switch request (written into the state block by the host or RequestWhatIf): applied at EndFrame, the mask
// and site active for the draws that follow.
extern std::atomic<uint32_t> whatIfMask;
extern std::atomic<uint32_t> whatIfSite;
extern std::atomic<uint32_t> whatIfEpoch;
void Write(EventType type, const char *name, int64_t value, uint16_t extra = 0);
// Copies debug output into the text ring and records one LOG event per line, while recording.
void WriteLog(const char *text, size_t length);
// The GPU waits' events, also counting their cycles for the frame summary ring.
void BeginWaitEvent(const char *name);
void EndWaitEvent(const char *name);
// Records a vertical blank's time in a small ring for EndFrame to write as VBLANK events. Safe in the GPU's interrupt
// and DPC: a clock read and plain stores only (no SSE state), no waiting.
void RecordVerticalBlank();
// Whether the hardware counters are being read (Settings::counters, set by the PC only after OXOS-PMC on): rdpmc runs
// only while this is true, because it faults where there are no counters.
extern std::atomic<bool> recordingCounters;
// Reads the low words of the two Pentium III counters (just enough for deltas shorter than 2^32 cycles).
inline void ReadCounters(uint32_t &counter0, uint32_t &counter1)
{
    uint32_t high0, high1;
    asm volatile("rdpmc" : "=a"(counter0), "=d"(high0) : "c"(0));
    asm volatile("rdpmc" : "=a"(counter1), "=d"(high1) : "c"(1));
    static_cast<void>(high0);
    static_cast<void>(high1);
}
// Writes a counter event with the deltas since the two start values.
void WriteCounters(EventType type, const char *name, uint32_t start0, uint32_t start1, uint16_t extra = 0);
// A frame ends at gpu::FinishFrame, for a title that draws through the gpu:: API alone: no engine's swap ends its
// frames. Does nothing once the title has called EndFrame itself.
void EndGpuFrame();
}  // namespace detail

// One draw's detail, as the GL records it while Settings::draws is on.
struct DrawRecord {
    uint32_t cycles;           // the whole draw call
    uint32_t elements;         // its indices, or vertices without indices
    uint32_t stateCycles;      // the state groups written (all of them, the three below included)
    uint32_t programCycles;    // the vertex program and its constants
    uint32_t stageCycles;      // the texture stages
    uint32_t combinerCycles;   // the combiner setup built or picked, and written
    uint32_t arrayCycles;      // client arrays copied into the staging ring
    uint32_t stagedBytes;
    uint16_t groups;           // the state groups sent (DrawGroup bits)
    uint32_t callSite;         // where the GL was called from (detail::drawCallSite when the draw started)
    uint32_t checkCycles;      // the draw's checks: arrays found, surface, index range, passes planned
    uint32_t claimCycles;      // the GPU claimed and the texture bindings resolved
    uint32_t setupCycles;      // the vertex formats, offsets and current values
    uint32_t blockCycles;      // the push buffer block reserved and ended
};

// The most draws one captured frame measures (Settings::frameCaptureDraws, 1 to 8191).
[[nodiscard]] uint32_t CapturedFrameDrawLimit();

// Whether the GL should measure its draws for RecordDraw (recording with Settings::draws).
inline bool RecordsDraws()
{
    return detail::recordingDraws.load(std::memory_order_relaxed);
}

// Marks the code that called a GL entry point which draws, for the draws it makes (DRAW's name): made first thing in the
// entry point with __builtin_return_address(0). The outermost entry point's caller counts (glMultiDrawArrays calls
// glDrawArrays), and draws the SDK makes on its own carry none. Draws are made on one thread at a time.
class DrawCallSite {
public:
    explicit DrawCallSite(const void *returnAddress)
    {
        if ((RecordsDraws() || detail::whatIfSite.load(std::memory_order_relaxed) != 0) && detail::drawCallSite == 0) [[unlikely]] {
            detail::drawCallSite = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(returnAddress));
            owner = true;
        }
    }

    ~DrawCallSite()
    {
        if (owner)
            detail::drawCallSite = 0;
    }

    DrawCallSite(const DrawCallSite &) = delete;
    DrawCallSite &operator=(const DrawCallSite &) = delete;

private:
    bool owner = false;
};

// The GL's draw records (four events: DRAW, DRAW_PARTS, DRAW_STATE, DRAW_SETUP); returns the DRAW event's index (for
// RecordDrawGpu), or NO_EVENT when draws are not recorded.
inline constexpr uint32_t NO_EVENT = 0xFFFFFFFF;
uint32_t RecordDraw(const DrawRecord &record);

// Whether the frame being drawn is captured (Settings::captureFrame): the GL then measures each draw on the GPU.
inline bool CapturesFrame()
{
    return detail::capturingFrame.load(std::memory_order_relaxed);
}

// A captured frame's draw as the GPU drew it: the time since the draw before it ended, and the pixels it wrote.
void RecordDrawGpu(uint32_t drawEvent, uint32_t nanoseconds, uint32_t pixels);

// The recording's epoch (incremented by Start): a pipeline record is written again for each recording.
[[nodiscard]] uint32_t RecordingEpoch();

// The what-if switches: RequestWhatIf writes the state block's whatIf/whatIfSite words (applied at the next EndFrame);
// WhatIfMask, WhatIfSite and WhatIfEpoch are what the engine reads for its draws.
void RequestWhatIf(uint32_t mask, uint32_t site);
[[nodiscard]] uint32_t WhatIfMask();
[[nodiscard]] uint32_t WhatIfSite();
[[nodiscard]] int WhatIfEpoch();

// The NV2A pipeline records (EventType::PIPELINE_COMBINERS, PIPELINE_PROGRAM, DRAW_PIPELINE, DRAW_SAMPLING). Written
// only while draws are recorded in detail.
void RecordPipelineCombiners(uint32_t setupNumber, uint16_t stageCount, uint64_t value);
void RecordPipelineProgram(uint32_t serialLow, uint16_t slots, uint64_t value);
void RecordDrawPipeline(uint32_t setupNumber, uint64_t value, uint16_t extra);
void RecordDrawSampling(uint64_t value, uint16_t extra);
void RecordTarget(uint32_t targetNumber, uint64_t value);
void RecordDrawGeometry(uint32_t misses, uint32_t triangles, uint16_t cacheSize);
void RecordDrawPosition(uint32_t offset);

// The push buffer ring's physical base address, size in bytes, and a function returning its current put position as
// a byte offset from the base: the GPU driver sets them when its push buffer starts and clears them at shutdown.
// EndFrame writes the region into the state block and a FRAME_POSITION event at each swap while recording.
using PushBufferPositionFunction = uint32_t (*)();
void SetPushBufferPosition(uint32_t base, uint32_t size, PushBufferPositionFunction currentOffset);

// Whether the frame being drawn takes a picture after each draw (Settings::pictures).
inline bool CapturesPictures()
{
    return detail::capturingPictures.load(std::memory_order_relaxed);
}

// The next picture's pixels (width x height RGB565, rows top to bottom as the memory holds them) and its offset in the
// pictures' memory; null once the memory is full or outside the pictures' frame. Each picture has its own size (the
// targets of one frame differ).
[[nodiscard]] uint16_t *NextPicture(uint32_t width, uint32_t height, uint32_t *offset);

// The picture taken after a draw (its DRAW event, RecordDraw's index).
void RecordDrawPicture(uint32_t drawEvent, uint32_t offset, bool upsideDown);

// --- Files: what the SDK's file layer records (CreateFileA, ReadFile, WriteFile, SetFilePointer), and so every C,
// C++ and SDL file call on it

// A copy of path the PC can read for as long as the recording lives, or a shared name once the profiler's table of
// paths is full (256 paths a recording; the last 127 characters of a longer one). Null while nothing records.
[[nodiscard]] const char *KeepPath(const char *path);

// The path a file handle was opened with (KeepPath's), remembered while recording, for the reads and writes on it; a
// shared name for a file opened before the recording started.
void RememberFile(void *handle, const char *keptPath);
void ForgetFile(void *handle);
[[nodiscard]] const char *PathOf(void *handle);

// Whether file calls are recorded now (the file layer's test before it looks a path up).
inline bool RecordsFiles()
{
    return detail::recording.load(std::memory_order_relaxed);
}

// --- Stacks: where a call came from, for the PC to walk with the title's unwind tables (its main.exe)

// The stack words a copy holds, from the caller's stack pointer up (at most to the thread's stack base).
inline constexpr size_t STACK_WORDS = 122;

// A copy of the calling code's registers and the top of its stack, as the stack and allocation records hold it.
struct StackCopy {
    uint32_t eip;       // the return address into the code that asked for the copy
    uint32_t esp;       // its stack pointer once that call returns
    uint32_t ebp;
    uint16_t words;     // the stack words copied (fewer near the stack's base)
    uint16_t spare;
    uint32_t stack[STACK_WORDS];
};
static_assert(sizeof(StackCopy) == 504);

// Copies the caller's stack into the stacks' ring (Settings::stackBytes) and returns its number, for an event's value;
// 0 while nothing records or with no ring. Costs a copy of about 500 bytes: for rare calls (files), not every draw.
[[nodiscard]] uint32_t RecordStack();

inline void BeginFile(FileOperation operation, const char *keptPath)
{
    if (detail::recording.load(std::memory_order_relaxed))
        detail::Write(EventType::FILE_CALL_BEGIN, keptPath, RecordStack(), static_cast<uint16_t>(operation));
}

inline void EndFile(FileOperation operation, const char *keptPath, int64_t bytes)
{
    if (detail::recording.load(std::memory_order_relaxed))
        detail::Write(EventType::FILE_CALL_END, keptPath, bytes, static_cast<uint16_t>(operation));
}

// The file's position after a call, for throughput and seek distances in the report (-1: unknown, nothing written).
inline void RecordFileOffset(FileOperation operation, const char *keptPath, int64_t position)
{
    if (position >= 0 && detail::recording.load(std::memory_order_relaxed))
        detail::Write(EventType::FILE_OFFSET, keptPath, position, static_cast<uint16_t>(operation));
}

// --- Allocations (Settings::allocations): the C library's heap records each allocation with its stack while recording,
// and forgets it when it is freed, so the PC reads back the outstanding allocations (made during the capture, not freed),
// with where each piece was allocated.

inline bool RecordsAllocations()
{
    return detail::recordingAllocations.load(std::memory_order_relaxed);
}

// Whether the heap's allocations and frees are being counted while recording (always while recording; the call-site
// table with Settings::allocations).
inline bool RecordsHeap()
{
    return detail::recording.load(std::memory_order_relaxed);
}

// Called for every heap allocation and free while recording: keeps the per-frame counts and bytes (COUNT events the
// PC sums into allocations.churn), and with Settings::allocations the outstanding table and its call-site table. The
// free takes the block's bytes (malloc_usable_size), for the bytes-freed count.
void RecordAllocation(const void *memory, size_t bytes);
void RecordFree(const void *memory, size_t bytes);

// --- Resource inventories

// Asks every owner of resources (OpenGL's contexts) to record all of them, at its next frame while recording: what
// memory holds at that moment, beside the counters' high-water marks. `xodk profile capture` asks for one at its end.
void Snapshot();

// The number of snapshots asked for since the title started: an owner records its resources when the number differs
// from the one it last answered.
[[nodiscard]] uint32_t GetSnapshotNumber();

// A resource as an owner records it.
struct Resource {
    const char *kind;      // a string that lives as long as the title ("texture", "buffer", ...)
    uint32_t name;         // the GL name (0: none)
    uint32_t bytes;
    uint16_t width;
    uint16_t height;
    uint16_t depth;
    uint16_t format;       // the GL internal format, or a buffer's usage
    uint16_t levels;
    uint16_t faces;
    uint32_t site = 0;     // the return address of the call that made it (a texture's upload), 0: unknown
};

// One owner's list: BeginSnapshot with the count, then each resource.
void BeginSnapshot(const char *owner, uint32_t resources);
void RecordResource(const Resource &resource);

struct Settings {
    size_t ringBytes = DEFAULT_RING_BYTES;  // rounded down to a power of two events, at least 64 KB
    // Each OpenGL draw's cost by part and the state it sent (three events a draw, so a busy frame fills the ring sooner,
    // and each draw takes about 1.7 microseconds more on a 1.4 while it is on).
    bool draws = false;
    // Record draws in every Nth frame (1: every frame); for long captures whose event rate would outrun the PC's
    // reads. The PC's streaming capture sets it by itself when the rate is high. Frame captures and pictures use every frame.
    uint32_t drawFrameInterval = 1;
    // Read the Pentium III performance counters (rdpmc) into FRAME_COUNTERS and SCOPE_COUNTERS events. The PC sets
    // the request's option bit 16 only after OXOS-PMC on; rdpmc faults where there are no counters.
    bool counters = false;
    // A frame is captured: each draw's GPU time and pixels, besides its record (draws turns on with it). Its draws take
    // a report slot each, up to frameCaptureDraws (1 to 8191; the report buffer is 16 bytes a slot and the draw events
    // 4 bytes a draw, allocated at the GPU's start and the first captured draw). The frame captured is the next recorded
    // frame after captureFrameDelay frames, or the first frame after the rolling-buffer trigger fires when
    // captureFrameAfterTrigger is set.
    bool captureFrame = false;
    uint32_t frameCaptureDraws = 8191;
    uint32_t captureFrameDelay = 0;
    bool captureFrameAfterTrigger = false;
    // A small picture of the render target after each draw of one frame (the frame after the captured one with
    // captureFrame), each about 160 pixels wide in RGB565, in at most pictureBytes (and a third of the free memory),
    // made at Start. The frame waits for the GPU after each draw and reads its pixels: it takes far longer than others.
    bool pictures = false;
    size_t pictureBytes = 8 * 1024 * 1024;
    // Each allocation from the heap made while recording and not freed by the end, with its stack: at most
    // allocationBytes of records (520 bytes each), made at Start, and a third of the free memory. While it is on, each
    // allocation copies 500 bytes of its stack and each free looks its block up, behind one lock.
    bool allocations = false;
    size_t allocationBytes = 4 * 1024 * 1024;
    // The stacks of file calls (RecordStack): a ring of 512-byte copies, made at Start.
    size_t stackBytes = 512 * 1024;
};

enum class StartResult : uint8_t {
    SUCCESS,
    ALREADY_RECORDING,
    OUT_OF_MEMORY,
};

// Starts recording into a ring of settings.ringBytes (made the first time, and made again for another size).
[[nodiscard]] StartResult Start(const Settings &settings = {});
[[nodiscard]] const char *DescribeStartResult(StartResult result);

// Stops recording; the ring keeps what it holds until the next Start, for the PC to read.
void Stop();

// Arms the rolling-buffer trigger: when a frame lasts longer than milliseconds, recording goes on for framesAfter more
// frames and then stops by itself (Freeze), the ring holding that frame and what came before it. 0 turns it off. The
// PC's `xodk profile capture --trigger-frame-ms` sets the same trigger through the request word.
void SetFrameTrigger(uint32_t milliseconds, uint32_t framesAfter);

// Stops recording at once and keeps the ring, pictures and outstanding allocations for the PC to read: the trigger
// calls it when its frames are done, and a title may call it when it has recorded enough.
void Freeze();

[[nodiscard]] bool IsRecording();

// The title's frame budget: how long one frame may take at the rate the title is made to run at, such as 33.3 ms for
// 30 fps on a 60 Hz display, 20 ms for 50 Hz PAL or 40 ms for 25 fps on PAL. 0, the default, is the display's frame
// period. The recording carries it, so `xodk profile` judges frames against it unless its --budget says otherwise, and
// the live view's over-budget flag uses it.
void SetFrameBudget(float milliseconds);

// The budget in force: the title's (SetFrameBudget), else the display's frame period, else 16.7 ms with no video mode.
[[nodiscard]] float GetFrameBudget();

// Interns a run-time string (a span name built while the title runs) in a table of 1,024 names of 64 bytes, made on
// first use and never freed, and returns a pointer to it that stays valid for the title's lifetime: the same text
// returns the same pointer. A longer text is truncated at a UTF-8 character boundary. Once the table is full it returns
// a shared name saying so.
[[nodiscard]] const char *KeepName(std::string_view text);

// Names the calling thread for the profile (the timeline's track, the CPU samples and the report): at most 27 bytes are
// kept, cut at a UTF-8 character boundary. Works whether or not a recording runs; a thread's latest call wins. Up to 32
// threads are named; later calls are dropped. The SDK names its own threads (main, SDL's, lwIP's).
void NameThread(const char *name);

// Spans on the calling thread's track: BeginScope and EndScope pair up by nesting (the name of EndScope is for the
// report's checks). Prefer XODK_PROFILE_SCOPE, which ends the span when the block does.
inline void BeginScope(const char *name)
{
    if (detail::recording.load(std::memory_order_relaxed))
        detail::Write(EventType::SCOPE_BEGIN, name, 0);
}

inline void EndScope(const char *name, int64_t value = 0)
{
    if (detail::recording.load(std::memory_order_relaxed))
        detail::Write(EventType::SCOPE_END, name, value);
}

// A moment on the calling thread's track (a checkpoint, an event in the title), with a value.
inline void Mark(const char *name, int64_t value = 0)
{
    if (detail::recording.load(std::memory_order_relaxed))
        detail::Write(EventType::MARK, name, value);
}

// A value over time (a counter's track): enemies alive, bytes loaded, voices playing.
inline void Count(const char *name, int64_t value)
{
    if (detail::recording.load(std::memory_order_relaxed))
        detail::Write(EventType::COUNT, name, value);
}

// A wait for the GPU on the calling thread (the SDK's own: push buffer and staging room, a back buffer).
inline void BeginWait(const char *name)
{
    if (detail::recording.load(std::memory_order_relaxed))
        detail::BeginWaitEvent(name);
}

inline void EndWait(const char *name)
{
    if (detail::recording.load(std::memory_order_relaxed))
        detail::EndWaitEvent(name);
}

// A blocking wait on the calling thread (Sleep, a critical section that has to wait, a condition variable, a kernel
// object wait, a C11 mutex or thread join): takes a stack copy when it starts while recording, so the wait is
// attributed to the line that made it. Uncontended critical sections and zero-timeout polls must not call these.
void BeginBlock(BlockKind kind, const void *object);
void EndBlock(BlockKind kind, const void *object);

// A block wait that ends with the block it is made in.
class BlockScope {
public:
    BlockScope(BlockKind kind, const void *object) : kind(kind), object(object)
    {
        BeginBlock(kind, object);
    }

    ~BlockScope()
    {
        EndBlock(kind, object);
    }

    BlockScope(const BlockScope &) = delete;
    BlockScope &operator=(const BlockScope &) = delete;

private:
    BlockKind kind;
    const void *object;
};

// A frame ends: the SDK calls it at each swap (an engine's, or gpu::FinishFrame for a title on the gpu:: API alone); a
// title that presents frames another way calls it itself. It also starts or stops recording when the PC asked for it
// (`xodk profile capture`).
void EndFrame();

// What the recorder has written since Start, for a title's own checks: events, and those overwritten before being read
// (the ring wrapped), frames, the draws of a captured frame measured on the GPU (Settings::captureFrame), and the
// allocations made while recording and those of them outstanding (not freed yet; Settings::allocations).
struct Statistics {
    uint64_t events;
    uint64_t overwritten;
    uint64_t frames;
    uint64_t gpuDraws;
    uint64_t allocations;
    uint64_t outstandingAllocations;
};
[[nodiscard]] Statistics GetStatistics();

// A span that ends with the block it is made in.
class Scope {
public:
    explicit Scope(const char *name) : name(name)
    {
        BeginScope(name);
    }

    ~Scope()
    {
        EndScope(name, value);
    }

    // Attaches a number to the span (written in its SCOPE_END): the report sums the values of each span name and the
    // view shows them on the span and in its tables.
    void SetValue(int64_t spanValue)
    {
        value = spanValue;
    }

    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;

private:
    const char *name;
    int64_t value = 0;
};

// The audio hardware's figures for the per-frame COUNT events (EndFrame): the APU fills them through its provider
// while it runs; the stream driver sets the buffered milliseconds (-1 when no stream is open). dspLoadPermille is valid
// only when the DSP's idle figure was read (dspLoadValid != 0).
struct AudioStatistics {
    uint32_t voicesInUse = 0;
    uint32_t voicesTotal = 0;
    uint32_t dspLoadPermille = 0;
    uint32_t dspLoadValid = 0;
};
using AudioStatisticsProvider = void (*)(AudioStatistics *statistics);
void SetAudioStatisticsProvider(AudioStatisticsProvider provider);
void SetAudioStreamBufferedMilliseconds(int32_t milliseconds);

// A span that also records the hardware counters' deltas (SCOPE_COUNTERS) while counters are on. It reads the counters
// at both ends: about 260 cycles more than Scope, measured on a 1.4 with the counters running, so it is opt-in per span
// (XODK_PROFILE_COUNTER_SCOPE), for the spans whose counter cost the title wants to see.
class CounterScope {
public:
    explicit CounterScope(const char *name) : name(name)
    {
        if (detail::recordingCounters.load(std::memory_order_relaxed)) {
            detail::ReadCounters(counter0, counter1);
            counting = true;
        }
        BeginScope(name);
    }

    ~CounterScope()
    {
        EndScope(name, value);
        if (counting && detail::recordingCounters.load(std::memory_order_relaxed))
            detail::WriteCounters(EventType::SCOPE_COUNTERS, name, counter0, counter1);
    }

    void SetValue(int64_t spanValue)
    {
        value = spanValue;
    }

    CounterScope(const CounterScope &) = delete;
    CounterScope &operator=(const CounterScope &) = delete;

private:
    const char *name;
    int64_t value = 0;
    uint32_t counter0 = 0;
    uint32_t counter1 = 0;
    bool counting = false;
};

}  // namespace xodk::profile

#define XODK_PROFILE_JOIN_NAMES(first, second) first##second
#define XODK_PROFILE_SCOPE_NAMED(name, line) ::xodk::profile::Scope XODK_PROFILE_JOIN_NAMES(profileScope, line)(name)
// A span named name (a string literal) from here to the end of the block.
#define XODK_PROFILE_SCOPE(name) XODK_PROFILE_SCOPE_NAMED(name, __LINE__)
#define XODK_PROFILE_COUNTER_SCOPE_NAMED(name, line) ::xodk::profile::CounterScope XODK_PROFILE_JOIN_NAMES(profileCounterScope, line)(name)
// A span that also records the hardware counters' deltas (--counters; SCOPE_COUNTERS).
#define XODK_PROFILE_COUNTER_SCOPE(name) XODK_PROFILE_COUNTER_SCOPE_NAMED(name, __LINE__)
