// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2007 Guillaume Lamonoca
// SPDX-FileCopyrightText: 2017 espes
// SPDX-FileCopyrightText: 2017-2020 Jannik Vogel
// SPDX-FileCopyrightText: 2018-2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2019 Lucas Jansson
// SPDX-FileCopyrightText: 2021-2025 Erik Abair
// SPDX-FileCopyrightText: 2026 XODK contributors

// The NV2A GPU: starting and stopping it, its framebuffers (a front buffer
// and up to two back buffers, a depth-stencil buffer, optional extra buffers), presenting a frame at the vertical blank, and
// the push buffer, which a PushBuffer writer fills with NV2A methods between BeginPush and EndPush. The method numbers
// are in <xodk/graphics/gpu/nv2a_methods.h>. The C API is <xodk/graphics/gpu.h>.
//
// A frame: Reserve/EndPush (or BeginPush/EndPush) blocks that clear, set state and draw into the back buffer, then
// FinishFrame, which shows the back buffer at the next vertical blank and targets the next one. The push buffer is a
// ring: blocks wait for room when the GPU is behind, and fences (InsertFence) say when the GPU is done with memory.
//
// Several clients may share the GPU (SDL's renderer, OpenGL ES, a title's own drawing): each calls Acquire and Release,
// and a client that caches the 3D engine's state calls ClaimState before it draws.

#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <xodk/graphics/gpu/push_buffer.hpp>

namespace xodk::graphics::gpu {

// --- Starting and stopping

enum class InitializeResult : uint8_t {
    SUCCESS,
    ALREADY_RUNNING,
    OUT_OF_MEMORY,
    INTERRUPT_TAKEN,          // another driver has the GPU's interrupt
    CLOCK_NOT_SET_UP,         // the GPU's PLL has no divider: the kernel has not started the GPU
    UNEXPECTED_MEMORY_LAYOUT, // the framebuffer memory is not configured as the kernel leaves it
    NO_INSTANCE_MEMORY,       // the kernel gave no GPU instance memory
    DMA_NOT_RESPONDING,       // the push buffer engine read from a wrong address
    DMA_TIMEOUT,              // the push buffer engine did not start in time
};

[[nodiscard]] const char *DescribeInitializeResult(InitializeResult result);

// Before Initialize: the push buffer's size in bytes (a power of two, at least 64 KB; 512 KB by default), the number of
// extra colour buffers (up to 8; 0 by default), and the colour format of the framebuffers (an
// NV097_SET_SURFACE_FORMAT_COLOR_LE_ value matching the video mode's depth; A8R8G8B8 by default). Each returns false
// for a value it cannot take.
[[nodiscard]] bool SetPushBufferSize(size_t bytes);
[[nodiscard]] bool SetExtraBufferCount(int count);
void SetColorFormat(uint32_t format);

// Before Initialize: the depth-stencil buffer's format, NV097_SET_SURFACE_FORMAT_ZETA_Z24S8 (the default) or _Z16.
// Returns false for another value or while the GPU runs.
[[nodiscard]] bool SetDepthFormat(uint32_t format);

// The framebuffers' colour format, and the depth-stencil buffer's.
[[nodiscard]] uint32_t GetColorFormat();
[[nodiscard]] uint32_t GetDepthFormat();

// Before Initialize: the number of colour buffers, 1 to 3. 3 (the default): one on screen and two drawn in turn (triple
// buffering); 2: one on screen and one drawn (double buffering); 1: the title draws into the buffer on screen, and
// FinishFrame only waits for the vertical blank. Returns false for another value or while the GPU runs.
[[nodiscard]] bool SetFramebufferCount(int count);
[[nodiscard]] int GetFramebufferCount();

// Before Initialize: whether the GPU has a depth-stencil buffer of its own (the default) or none, which saves its memory
// (8 MB at 1080i). Without one, a render target without its own has none: the depth and stencil tests must stay off, and
// ClearDepthStencil does nothing. Returns false while the GPU runs.
[[nodiscard]] bool SetDepthBufferEnabled(bool enabled);
[[nodiscard]] bool IsDepthBufferEnabled();

// The memory the framebuffers take while the GPU runs, in bytes: the colour buffers, the depth-stencil buffer and the
// extra buffers (0 while it is stopped). At 32 bits a pixel, three colour buffers and a depth-stencil buffer take 4.7 MiB
// at 640 x 480, 5.6 MiB at 720 x 480, 14.1 MiB at 720p and 31.7 MiB at 1080i; two colour buffers alone 15.8 MiB at 1080i.
[[nodiscard]] size_t GetFramebufferBytes();

// Starts the GPU for the current video mode (graphics::video::SetMode first): allocates the framebuffers and the push
// buffer, takes the GPU's interrupt, and sets the 3D engine's default state. The picture on screen stays there until the
// first frame FinishFrame queues is shown (ShowFrontBuffer shows the black front buffer at once instead).
[[nodiscard]] InitializeResult Initialize();

// Waits for the GPU to finish, frees what Initialize allocated, and gives the GPU back as the kernel left it. Also runs
// at a reboot when the title has not called it.
void Shutdown();

// Drops the GPU's interrupt and the reboot hook without waiting for the GPU, for a title that must leave at once (an
// emulator may never report the GPU idle).
void ShutdownWithoutWaiting();

// Starts the GPU for the first caller (as Initialize) and counts the callers after it; Release stops the GPU after the
// last one has released it (as Shutdown). For code that shares the GPU with others: SDL's renderer, OpenGL ES, a
// title's own drawing. A title that owns the GPU alone may use Initialize and Shutdown.
[[nodiscard]] InitializeResult Acquire();
void Release();

// True while a client holds the GPU (Acquire, until its Release).
[[nodiscard]] bool IsAcquired();

// --- Sharing the 3D engine's state

// A client that keeps a copy of the 3D engine's state (a renderer, OpenGL) owns one StateOwner, named for diagnostics.
struct StateOwner {
    const char *name;
};

// Before a client draws: makes owner the one whose state the engine holds, and returns true when another client (or
// InvalidateState) may have changed the state since owner's last claim, so owner must send its state again.
[[nodiscard]] bool ClaimState(const StateOwner &owner);

// Says the engine's state was changed outside every client (a title's own methods): the next ClaimState returns true.
void InvalidateState();

// A client that draws its frame elsewhere first and copies it into the back buffer at its swap (OpenGL's multisampled
// buffers) names the step that copies it. Another client drawing over that frame (the canvas as an overlay) runs it
// first with ResolveFrame, so the copy does not cover its drawing; the first client's swap then skips its own copy.
// Null clears it.
using FrameResolveStep = void (*)(void *data);
void SetFrameResolveStep(FrameResolveStep step, void *data);

// Runs the step SetFrameResolveStep named, if any.
void ResolveFrame();

// --- The push buffer

// Starts a block of at most words words at the push buffer's put position, waiting while the GPU has not read that far
// yet. A block may be up to half the push buffer; writing past words stops the title with a report.
[[nodiscard]] PushBuffer Reserve(size_t words);

// Reserve with room for 16384 words, for blocks whose size is not worked out.
[[nodiscard]] PushBuffer BeginPush();

// Ends the block at push's cursor and lets the GPU read it.
void EndPush(const PushBuffer &push);

// Ends the block at push's cursor and lets the GPU read it once 1024 words wait or the next EndPush, fence or wait
// comes: each start of the GPU (a write-combining flush and a register write) cost about 2 microseconds a draw. For
// blocks a title follows with more (OpenGL's draws); a frame's swap, fences and waits start the GPU on what is pending.
void EndPushBatched(const PushBuffer &push);

// What the push buffer has carried since Initialize: the words of every block, the blocks, and the time Reserve spent
// waiting for the GPU to read far enough to make room (processor cycles, as RDTSC counts them; the processor runs at
// 733 MHz). Waiting means the GPU is behind the processor: time spent there is the GPU's, not the processor's, even when
// a title counts it as its own time building the frame.
struct PushBufferStatistics {
    uint64_t words;
    uint64_t blocks;
    uint64_t waits;
    uint64_t waitCycles;
};

[[nodiscard]] PushBufferStatistics GetPushBufferStatistics();

// The push buffer ring's physical base address and size in bytes, its current put position and the start of the block
// being written (byte offsets from the base): for the profiler's per-draw and per-frame positions.
[[nodiscard]] uint32_t GetPushBufferBase();
[[nodiscard]] uint32_t GetPushBufferSize();
[[nodiscard]] uint32_t GetPushBufferOffset();
[[nodiscard]] uint32_t GetPushBufferBlockOffset();

// Sends the GPU back to the start of the push buffer and waits until it is there. Not needed (the push buffer is a
// ring); it drains the push buffer, for titles written for a push buffer that is rewound each frame.
void RewindPushBuffer();

// Whether the GPU has methods left to read, or is still drawing.
[[nodiscard]] bool IsBusy();

// Waits until the GPU has read the whole push buffer and the 3D engine is idle.
void WaitForIdle();

// --- Fences

// Inserts a fence after the methods so far and returns it: HasPassed(fence) becomes true once the GPU has finished
// everything before it (drawn, and written to memory). Fences count up from 1; comparisons allow for the count wrapping.
[[nodiscard]] uint32_t InsertFence();

// Whether the GPU has passed fence.
[[nodiscard]] bool HasPassed(uint32_t fence);

// Waits until fence has passed or timeoutMilliseconds have gone by; returns whether it passed. Once it has, the memory
// freed with FreeMemoryAfter up to fence is free again.
bool WaitForFence(uint32_t fence, uint32_t timeoutMilliseconds);

// The last fence inserted (0 before the first).
[[nodiscard]] uint32_t GetLastFence();

// --- Framebuffers

// The framebuffers' size, and the bytes from one line to the next (the tile pitch for tiled ones: 0xC00 for a 720-pixel
// line at 32 bits, which holds 0xB40 bytes; the display scans out at the same pitch).
[[nodiscard]] uint32_t GetFramebufferWidth();
[[nodiscard]] uint32_t GetFramebufferHeight();
[[nodiscard]] uint32_t GetFramebufferPitch();

// The back buffer being drawn, the buffer on screen (null when it is not one of the GPU's), and extra buffer index, as
// the CPU reads and writes them: through LinearViewOf, since the framebuffers are tiled. For the GPU's methods use
// GetBackBufferTarget.
[[nodiscard]] uint32_t *GetBackBuffer();
[[nodiscard]] uint32_t *GetFrontBuffer();
[[nodiscard]] uint32_t *GetExtraBuffer(int index);

// Draws into the back buffer (the default), or into extra buffer index.
void TargetBackBuffer();
void TargetExtraBuffer(int index);

// Multisampling of a render target: the samples are stored at 2x the width (TWO_SAMPLES) or 2x the width and height
// (FOUR_SAMPLES), and reduced to pixels by sampling the target as a linear texture of the samples' size (a tent filter
// halfway between samples averages them; the convolution filters are quincunx and a 3x3 gaussian).
enum class Antialiasing : uint8_t {
    NONE,
    TWO_SAMPLES,
    FOUR_SAMPLES,
};

// A render target: colour and depth-stencil buffers in GPU memory (AllocateMemory, or the framebuffers).
struct RenderTarget {
    void *color = nullptr;
    // Null: the GPU's own depth-stencil buffer when the target is no larger than the framebuffers; otherwise none, and
    // the depth and stencil tests must stay off.
    void *depthStencil = nullptr;
    uint32_t colorFormat = NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8;
    uint32_t depthFormat = NV097_SET_SURFACE_FORMAT_ZETA_Z24S8;
    // In pixels; a multisampled target's buffers hold its samples (2x the width, or 2x the width and height).
    uint32_t width = 0;
    uint32_t height = 0;
    // Bytes from one line of samples to the next, multiples of 64 that hold a line; for swizzled targets (power-of-two
    // width and height, never multisampled) the width times the bytes per pixel, at least 64.
    uint32_t colorPitch = 0;
    uint32_t depthPitch = 0;
    bool swizzled = false;
    Antialiasing antialiasing = Antialiasing::NONE;
};

// Draws into target from here on (in order with the methods before it); false, with nothing changed, when target is not
// valid (no colour buffer, a pitch or address the GPU cannot take, a swizzled size that is not a power of two, a swizzled
// target whose colour and depth pixels differ in size, which the GPU requires of them). A swizzled target without a
// depth-stencil buffer of its own has none.
[[nodiscard]] bool SetRenderTarget(const RenderTarget &target);

// The bytes per pixel of a colour surface format (NV097_SET_SURFACE_FORMAT_COLOR_LE_...), and the samples a pixel of an
// antialiasing mode holds across and down.
[[nodiscard]] uint32_t ColorBytesPerPixel(uint32_t colorFormat);
[[nodiscard]] uint32_t SamplesAcross(Antialiasing antialiasing);
[[nodiscard]] uint32_t SamplesDown(Antialiasing antialiasing);

// The back buffer as a RenderTarget (with the GPU's depth-stencil buffer, or none when it has none).
[[nodiscard]] RenderTarget GetBackBufferTarget();

// The render target set last (SetRenderTarget, TargetBackBuffer, TargetExtraBuffer), and where the CPU reads memory the
// GPU draws into: buffers in the GPU's tiled regions (the framebuffers) through their linear view, other memory as it is.
// For tools (the profiler's pictures), after the GPU is idle: reading GPU memory in a frame stalls the CPU.
[[nodiscard]] RenderTarget GetRenderTarget();
[[nodiscard]] const void *GetCpuView(const void *memory);

// The viewport: pixels x to x + width, y to y + height of the current render target (cut to its size, which may be larger
// than the screen), depth zNear to zFar (0 to 1).
void SetViewport(int x, int y, int width, int height, float zNear, float zFar);

// Fills a rectangle of the target with color (A8R8G8B8; converted to the framebuffer's format).
void Fill(int x, int y, int width, int height, uint32_t color);

// Sets a rectangle of the depth-stencil buffer to the farthest depth and stencil 0. At the start of each frame: a
// cleared buffer keeps the depth compression working.
void ClearDepthStencil(int x, int y, int width, int height);

// Sets a rectangle of a depth-stencil buffer of depthFormat (NV097_SET_SURFACE_FORMAT_ZETA_Z16 or _Z24S8) to depth and
// stencil.
void FillDepthStencil(uint32_t depthFormat, uint32_t depth, uint8_t stencil, uint32_t left, uint32_t top, uint32_t width, uint32_t height);

// Queues the back buffer to be shown at the next vertical blank and targets the next back buffer; the GPU draws into it
// once it has left the screen. Returns false when every back buffer is still queued: the title can draw more and try
// again. With one colour buffer, waits for the next vertical blank and returns true. A frame it queues is a frame for
// the profiler, so a title that draws through this API alone is profiled as it is.
[[nodiscard]] bool FinishFrame();

namespace detail {
// FinishFrame for XODK's engines (OpenGL, the canvas, SDL's renderer, the video player), which end the profiler's frame
// themselves once their swap's waits are over.
[[nodiscard]] bool FinishEngineFrame();
// The times the GPU was started on the push buffer since Initialize, for XODK's engines: a count that moved says the
// GPU may be reading the vertex memory of draws written before, so an engine writes its next vertices on another page
// (xemu 0.8.136 can miss a write to a vertex page it is copying; AllocateVertices in src/graphics/canvas/canvas.cpp).
[[nodiscard]] uint32_t CountPushStarts();
}  // namespace detail

// Shows the GPU's front buffer (the default), the video output's own framebuffer (where the debug screen draws), or the
// depth-stencil buffer (when there is one); each sets the display's pitch to the buffer's.
void ShowFrontBuffer();
void ShowDebugScreen();
void ShowDepthBuffer();

// Leaves the picture on screen (a splash in the video mode's framebuffer, or the GPU's last frame) there until the next
// frame FinishFrame queues is shown, while the GPU runs; Initialize does the same by itself. ShowFrontBuffer and the
// other Show calls end it.
void KeepPictureUntilNextFrame();

// Waits for the next vertical blank; returns the count of vertical blanks since Initialize (a jump of more than one
// means a frame was missed).
uint32_t WaitForVerticalBlank();
[[nodiscard]] uint32_t GetVerticalBlankCount();

// --- Reports: the pixels that passed the depth and stencil tests (occlusion queries) and the GPU's time (timer queries)

// The 3D engine counts the pixels its draws write while NV097_SET_ZPASS_PIXEL_COUNT_ENABLE is 1 (NV097_CLEAR_REPORT_VALUE
// with NV097_CLEAR_REPORT_VALUE_TYPE_ZPASS_PIXEL_CNT sets the count to 0), and NV097_GET_REPORT writes the count into a
// report slot of the report DMA object (REPORT_HANDLE, the 3D class's from Initialize on) once the draws before it are
// done: the method's value is (NV097_GET_REPORT_TYPE_ZPASS_PIXEL_CNT << 24) | ReportOffset(slot). A slot holds the count
// once it is written (IsReportWritten) and a fence after the report has passed. xemu writes reports late, when the 3D
// class's report object is set again: send NV097_SET_CONTEXT_DMA_REPORT with REPORT_HANDLE after NV097_GET_REPORT.
inline constexpr uint32_t REPORT_SLOTS = 256;
inline constexpr uint32_t REPORT_HANDLE = 18;
// Slots from REPORT_SLOTS on, in the same report memory, that only the profiler's frame captures use (OpenGL's report
// after each draw of a captured frame, <xodk/profile/profile.hpp>): a title's slots are 0 to REPORT_SLOTS - 1. 8,192
// slots cover up to 8,191 draws of one captured frame; the report buffer is 16 bytes a slot (132 KB in all).
inline constexpr uint32_t PROFILE_REPORT_SLOTS = 8192;

// The offset of a report slot in the report memory the 3D engine writes to.
[[nodiscard]] uint32_t ReportOffset(uint32_t slot);

// Marks slot as not written yet, before a NV097_GET_REPORT into it; and whether the GPU has written it since.
void ClearReport(uint32_t slot);
[[nodiscard]] bool IsReportWritten(uint32_t slot);

// The count the GPU last wrote into slot (0 before it wrote one).
[[nodiscard]] uint32_t ReadReport(uint32_t slot);

// The 64-bit time stamp the GPU wrote into slot with the report (0 before it wrote one): the GPU's time once the draws
// before the report were done, so the difference between two reports is the GPU's time for the work between them (as
// OpenGL's GL_TIME_ELAPSED queries measure). Nanoseconds on GetGpuTime's clock: on a 1.6 two reports around 1 to 16
// full-screen layers fell between GetGpuTime readings and matched the CPU's time within 3% (tests/gl_timer_query). xemu
// writes the same fixed number into every report (XEMU_REPORT_TIME): no time can be read from it there.
[[nodiscard]] uint64_t ReadReportTime(uint32_t slot);
inline constexpr uint64_t XEMU_REPORT_TIME = 0x0011223344556677;

// The GPU's own timer (PTIMER), read as one 64-bit value: nanoseconds, as the driver sets PTIMER up (it counts at
// 31.25 MHz, each count adding 32). It runs in xemu too.
[[nodiscard]] uint64_t GetGpuTime();

// --- Memory the GPU reads (vertices, indices, textures, render targets)

// bytes of GPU memory, aligned to alignment (a power of two; at least 64), or null when there is none. It comes from the
// GPU heap: large contiguous write-combined regions below ALL_MEMORY_LIMIT (1 MB, or one allocation's own when it is
// larger), taken from runtime::memory as needed and given back as soon as nothing in them is used. Write it with the CPU
// (never read it back: write-combined reads are very slow), then let the GPU read it.
[[nodiscard]] void *AllocateMemory(size_t bytes, size_t alignment = 64);

// Frees memory from AllocateMemory at once: the GPU must be done with it. Null does nothing.
void FreeMemory(void *memory);

// Frees memory from AllocateMemory once fence has passed: for memory the GPU may still read (a texture drawn with this
// frame).
void FreeMemoryAfter(void *memory, uint32_t fence);

// Buffers for render targets, from the GPU heap, in one of the GPU's five spare tiles while one is free and a line fits a
// tile pitch (within an eighth). A tile lays the memory out so the GPU reads and writes the surface in blocks of its own;
// a tiled buffer takes whole 16 KB blocks and its pitch is the tile's (pitch), otherwise pitch is a line's bytes rounded
// up to 64. Null memory when there is none. Never for swizzled targets. Free them with FreeMemory or FreeMemoryAfter,
// which give the tile (and its compression tags) back after waiting for the GPU to finish with it.
struct SurfaceMemory {
    void *memory = nullptr;
    uint32_t pitch = 0;
    bool tiled = false;
};

// A depth-stencil buffer of depthFormat (NV097_SET_SURFACE_FORMAT_ZETA_Z16 or _Z24S8), width x height pixels. Its tile
// gets its own range of the depth compression tags the window's depth buffer leaves (76,800 in all: 19,200 left at 1280
// x 720 with 32-bit depth), when they suffice: its depth is then stored compressed. A tiled Z24S8 buffer is culled (the
// GPU rejects hidden pixels early, as with the window's depth buffer), compressed or not; a Z16 buffer only gets a tile
// with tags, for the bandwidth, since 16-bit depth is not culled.
[[nodiscard]] SurfaceMemory AllocateDepthBuffer(uint32_t depthFormat, uint32_t width, uint32_t height);

// What a buffer in GPU memory lies in: a tile region and its depth compression, or none (GetCpuView's tiles): for
// tools that report the target's layout.
struct BufferTile {
    bool tiled = false;
    uint8_t index = 0;       // the tile region, 0 to 7
    bool depth = false;      // a depth buffer's tile
    bool compressed = false;
    uint32_t firstTag = 0;   // the first depth compression tag
};
[[nodiscard]] BufferTile DescribeBufferTile(const void *memory);

// A colour buffer of colorFormat (NV097_SET_SURFACE_FORMAT_COLOR_LE_...), width x height pixels, in a colour tile while
// colour tiles are on.
[[nodiscard]] SurfaceMemory AllocateColorBuffer(uint32_t colorFormat, uint32_t width, uint32_t height);

// Where the CPU reads and writes GPU memory in plain line order. Memory in a tile is laid out in the GPU's own blocks:
// at its usual address the CPU sees it scrambled. Its alias in the GPU's frame-buffer window, 0xF0000000 + its physical
// address, goes through the GPU's memory controller, which applies the tile's layout; that view is write-combined,
// somewhat slower to write and much slower to read, so it is for reading back and touching up surfaces, not for
// streaming. Memory in no tile is returned as it is.
[[nodiscard]] void *LinearViewOf(const void *memory);

// Whether colour buffers are tiled: the framebuffers made by the next Initialize, and colour buffers allocated from here
// on (on by default). Off, they are laid out plainly, as XODK did before it tiled them: for measuring what tiles save.
void SetColorTilesEnabled(bool enabled);

// What the GPU heap holds, in bytes: taken from the system, given out, waiting for a fence, and the largest free block.
// Memory whose fence has passed counts as free (the call frees it first).
struct MemoryStatistics {
    size_t reservedBytes;
    size_t usedBytes;
    size_t pendingFreeBytes;
    size_t largestFreeBlock;
    uint32_t allocationCount;
    uint32_t regionCount;
    uint32_t freeBlockCount;
    uint32_t freeBlockHistogram[8];  // free blocks by size, the bucket bounds of src/profile/memory_buckets.hpp
};

[[nodiscard]] MemoryStatistics GetMemoryStatistics();

// The address the GPU knows memory from AllocateMemory by (what SetVertexArrayOffset, SetTextureOffset and the like take).
[[nodiscard]] uint32_t PhysicalAddressOf(const void *memory);

// --- Drawing in blocks of their own (each begins and ends its push buffer blocks)

// Draws count vertices of the vertex arrays from start on, or the vertices count indices name. Every index stays below
// VERTEX_INDEX_LIMIT (start + count at most 65536): for vertices further on, point the arrays at them
// (SetVertexAttributePointer) and draw from 0.
void DrawArrays(Primitive primitive, uint32_t start, uint32_t count);
void DrawElements16(Primitive primitive, const uint16_t *indices, uint32_t count);
void DrawElements32(Primitive primitive, const uint32_t *indices, uint32_t count);

// The clear rectangle, and the depth range (zNear to zFar in the depth buffer's units, with depth clamping on).
void SetClearRectangle(uint32_t x, uint32_t y, uint32_t width, uint32_t height);
void SetDepthRange(float zNear, float zFar);

// A vertex array of format components, size a vertex, stride bytes apart, at data (in contiguous memory).
void SetVertexAttributePointer(VertexAttribute attribute, VertexFormat format, uint32_t size, uint32_t stride, const void *data);

// Loads a vertex program's count instructions at address, its constants at constant index location (four floats each,
// 96 + location in the GPU's numbering), or count 4 x 4 matrices (16 floats each, transposed or not) as constants.
void LoadProgram(uint32_t address, const ProgramInstruction *instructions, uint32_t count);
void SetProgramConstants(uint32_t location, const float *vectors, uint32_t count);
void SetProgramConstantMatrices(uint32_t location, const float *matrices, uint32_t count, bool transpose);

// The specular power curve for an OpenGL shininess (0 to 1024), front and back, and a spot light from OpenGL's spot
// exponent, cutoff (radians) and normalised direction.
void SetSpecularShininess(float shininess);
void SetBackSpecularShininess(float shininess);
void SetLightSpot(uint32_t light, float exponent, float cutoff, float directionX, float directionY, float directionZ);

// The same as values, for a caller that writes its own block: the six specular coefficients (SetSpecularParameters), and
// a spot light's falloff and direction (SetLightSpotFalloff, SetLightSpotDirection).
struct LightSpotCoefficients {
    float falloff[3];
    float direction[4];
};

void ComputeSpecularCoefficients(float shininess, float (&coefficients)[6]);
[[nodiscard]] LightSpotCoefficients ComputeLightSpot(float exponent, float cutoff, float directionX, float directionY, float directionZ);

// --- Text overlay: 16 rows of 60 characters drawn into the target with Fill, for diagnostics

void PrintOverlay(const char *format, ...) __attribute__((format(printf, 1, 2)));
void PrintOverlayAt(int row, int column, const char *format, ...) __attribute__((format(printf, 3, 4)));
// The two with their arguments in a va_list.
void PrintOverlayArguments(const char *format, va_list arguments) __attribute__((format(printf, 1, 0)));
void PrintOverlayAtArguments(int row, int column, const char *format, va_list arguments) __attribute__((format(printf, 3, 0)));
void ClearOverlay();
void DrawOverlay();

// --- DMA objects: windows on memory that methods name by object handle (render targets in other memory)

// The NV2A's DMA object classes.
inline constexpr uint32_t DMA_CLASS_2 = 0x02;
inline constexpr uint32_t DMA_CLASS_3 = 0x03;
inline constexpr uint32_t DMA_CLASS_3D = 0x3D;

// The handles of the DMA objects the render target goes through (NV097_SET_CONTEXT_DMA_COLOR and _ZETA name them). Both
// cover all memory: a surface offset (NV097_SET_SURFACE_COLOR_OFFSET, _ZETA_OFFSET) is the buffer's physical address
// (PhysicalAddressOf), as SetRenderTarget sets it.
inline constexpr uint32_t COLOR_TARGET_HANDLE = 9;
inline constexpr uint32_t DEPTH_TARGET_HANDLE = 10;

// The highest address a DMA object over all memory reaches.
inline constexpr uint32_t ALL_MEMORY_LIMIT = 0x03FFAFFF;

struct DmaObject {
    uint32_t handle;    // what methods name it by
    uint32_t instance;  // its 16-byte block in the GPU's instance memory
    uint32_t objectClass;
    uint32_t isGraphics;
};

// A DMA object of objectClass over base to base + limit, with handle.
[[nodiscard]] DmaObject CreateDmaObject(uint32_t handle, uint32_t objectClass, uint32_t base, uint32_t limit);

// Enters object in the GPU's object table, so that methods can name it.
void BindObject(const DmaObject &object);

// Moves object to address with limit, through the push buffer (in order with the methods around it).
void SetDmaAddress(const DmaObject &object, const void *address, uint32_t limit);

// Binds object to subchannel.
void BindSubchannel(Subchannel subchannel, const DmaObject &object);

}  // namespace xodk::graphics::gpu
