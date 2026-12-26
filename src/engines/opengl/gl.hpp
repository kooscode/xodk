// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// OpenGL contexts on the NV2A: the native API behind SDL_GL_CreateContext and
// friends. A context draws into the GPU's framebuffers, full screen at the video mode; the gl* functions of <GL/gl.h>
// work on the current one. Most titles use SDL's functions instead (SDL_GL_CreateContext, SDL_GL_SwapWindow, ...); this
// API is for titles without SDL. The C API is <xodk/graphics/gl.h>.
//
//     xodk::graphics::video::SetMode(640, 480, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ);
//     xodk::graphics::gl::Context *context = xodk::graphics::gl::CreateContext({});
//     xodk::graphics::gl::MakeCurrent(context);
//     for (;;) {
//         glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
//         ...
//         xodk::graphics::gl::SwapBuffers();
//     }

#pragma once

#include <cstdint>
#include <xodk/graphics/image.hpp>

namespace xodk::graphics::gl {

// A context: its state, the GPU memory it holds, its swap interval.
struct Context;

// What a context's framebuffer has. CreateContext takes the framebuffer count as asked and the bits as the title asks,
// picking the smaller format where the hardware has one (sdk/docs/opengl.md lists what each costs); GetAttributes says what
// the context got. A GPU that runs already (SDL's renderer) keeps its own formats.
struct ContextAttributes {
    // Colour bits: R5G6B5 (5, 6, 5, no alpha) for at most 5, 6 and 5 bits of red, green and blue, whatever the alpha
    // bits, which makes a 32-bit video mode the 16-bit one of its size (the GPU scans its colour buffers out); else the
    // video mode's depth decides (A8R8G8B8 at 32 bits a pixel, R5G6B5 at 16).
    int redBits = 8;
    int greenBits = 8;
    int blueBits = 8;
    int alphaBits = 0;
    // Depth and stencil: at most 16 bits of depth and no stencil give a 16-bit depth buffer (Z16); more give 24 bits of
    // depth with 8 of stencil (Z24S8); none give no depth buffer.
    int depthBits = 24;
    int stencilBits = 8;
    // 3: triple buffering (the default), 2: double buffering, 1: drawing into the buffer on screen.
    int framebufferCount = 3;
    // Multisampling (ARB_multisample): 0 or 1 for none, 2 or 4 (3 and more) samples a pixel, drawn into buffers of their
    // own (2 or 4 times the colour and depth buffers' memory, in the formats above) and reduced into the back buffer at
    // each swap. Where there is no memory for them CreateContext fails with OUT_OF_MEMORY (the debug output says how much
    // they need).
    int samples = 0;
    // The GPU memory client vertex arrays are copied into for the GPU to read (glDrawArrays and glDrawElements without a
    // buffer object): a ring the CPU fills while the GPU draws from earlier parts of it. Rounded up to 64 KB, from 64 KB
    // to 16 MB; 0 takes the default. A smaller ring saves memory and splits large draws into more parts; the CPU waits for the GPU once it
    // has written a whole ring's worth of vertices the GPU has not drawn yet. 512 KB serves titles that stage a few
    // thousand vertices a frame; the default 2 MB suits ones that stream tens of thousands.
    int stagingBytes = 2 * 1024 * 1024;
};

enum class ContextResult : uint8_t {
    SUCCESS,
    CONTEXT_EXISTS,          // there is one context at a time (one window)
    NO_VIDEO_MODE,           // graphics::video::SetMode first
    GPU_NOT_STARTED,         // gpu::Acquire failed (the debug output says why)
    FRAMEBUFFER_IN_USE,      // the GPU already runs (SDL's renderer, a title's own drawing) without the depth buffer asked for
    UNSUPPORTED_ATTRIBUTES,  // a framebuffer count other than 1 to 3, or more bits than the hardware has
    OUT_OF_MEMORY,
};

[[nodiscard]] const char *DescribeContextResult(ContextResult result);

// Makes a context for the GPU's framebuffers at the current video mode, starting the GPU (gpu::Acquire) with the
// framebuffers attributes asks for unless it runs already, and gives the video mode's own framebuffer back while the
// GPU's frames show (graphics::video::ReleaseFramebuffer). Null on failure, with the reason in *result when result is
// not null. The new context is not current yet.
[[nodiscard]] Context *CreateContext(const ContextAttributes &attributes, ContextResult *result = nullptr);

// Waits for the GPU to finish with the context's memory, frees it and releases the GPU (gpu::Release). The context is
// no longer current.
void DestroyContext(Context *context);

// Makes context the one the gl* functions use (null: none); false for a context that does not exist.
[[nodiscard]] bool MakeCurrent(Context *context);
[[nodiscard]] Context *GetCurrentContext();

// What context's framebuffer has.
[[nodiscard]] ContextAttributes GetAttributes(const Context *context);

// Shows the frame drawn since the last swap: queues it for the screen at a vertical blank (after waiting as the swap
// interval says) and starts the next one in the next back buffer. Does nothing without a current context.
void SwapBuffers();

// The vertical blanks each frame stays on screen at least: 0 queues the frame for the next vertical blank without
// waiting (no tearing; with every back buffer queued the swap still waits for one), 1 waits for the next vertical blank
// (the default), N for N of them; -1 (adaptive, in SDL) counts as 1. False for less than -1 or without a context.
[[nodiscard]] bool SetSwapInterval(int interval);
[[nodiscard]] int GetSwapInterval();

// Whether the GPU rejects hidden pixels before texturing them (Z-cull) in the current context's draws: on by default,
// and where the hardware allows it (sdk/PERFORMANCE.md, section 4). For measuring what the culling saves; leave it on.
// False without a context.
[[nodiscard]] bool SetDepthCullingEnabled(bool enabled);

// What-if switches: on purpose and wrongly change how draws are sent, to measure what each costs on the GPU
// (programmatic profiler switches). The picture is wrong while one is on; site selects one call site (0: every draw).
inline constexpr uint32_t WHAT_IF_ONE_PIXEL_SCISSOR = 1u << 0;   // scissor every draw to one pixel: what is left is vertex work
inline constexpr uint32_t WHAT_IF_TINY_TEXTURES = 1u << 1;       // sample a 2 x 2 texel area in place of every texture
inline constexpr uint32_t WHAT_IF_ONE_COMBINER_STAGE = 1u << 2;  // send one combiner stage (texture 0 x primary colour)
inline constexpr uint32_t WHAT_IF_ANISOTROPY_OFF = 1u << 3;      // anisotropy 1 on every texture stage
inline constexpr uint32_t WHAT_IF_NEAREST_FILTERING = 1u << 4;   // nearest filtering without mipmaps
inline constexpr uint32_t WHAT_IF_DEPTH_CULLING_OFF = 1u << 5;   // turn depth culling off
inline constexpr uint32_t WHAT_IF_SKIP_DRAWS = 1u << 6;          // drop the draws of the selected call site
inline constexpr uint32_t WHAT_IF_BLEND_OFF = 1u << 7;           // send blending disabled
[[nodiscard]] bool SetWhatIf(uint32_t mask, uint32_t site = 0);
// The active what-if mask, or 0 when none is applied.
[[nodiscard]] uint32_t GetWhatIf();
// The entries the profiler's vertex cache model assumes for a captured frame's indexed draws (1 to 1024; default 16):
// for measuring a title's index order against the NV2A's post-transform vertex cache.
[[nodiscard]] bool SetVertexCacheSize(uint32_t entries);
[[nodiscard]] uint32_t GetVertexCacheSize();

// A compressed image (a DDS file's, from image::LoadDDS, or image::Compress's) as the texture bound to the active unit's
// GL_TEXTURE_2D, or GL_TEXTURE_CUBE_MAP for a cube map: each level of each face through glCompressedTexImage2D, kept as
// the blocks it is (the GPU decodes them as it samples), and GL_TEXTURE_MAX_LEVEL at its last level, so an image with
// fewer levels than the full chain still mipmaps. The filters and wrapping stay the title's. The NV2A takes compressed
// textures with power-of-two sides only. False when GL refuses a level (GL's error then says why) or without a context.
//
//     xodk::graphics::image::CompressedImage wall;
//     if (xodk::graphics::image::LoadDDS("D:\\textures\\wall.dds", &wall) == xodk::graphics::image::LoadResult::SUCCESS) {
//         glBindTexture(GL_TEXTURE_2D, texture);
//         glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
//         xodk::graphics::gl::UploadCompressedImage(wall);
//     }
[[nodiscard]] bool UploadCompressedImage(const image::CompressedImage &image);

// Makes the texture bound to the active unit's GL_TEXTURE_RECTANGLE_ARB the window's back buffer itself: sampling it reads
// what the frame has drawn into the window so far, with no copy, and it stays the buffer being drawn from swap to swap.
// For post-processing without a render target of the window's size: draw the scene into the window, sample it in a pass
// into a smaller target (a bloom's bright pass), then blend that over the window. Rules:
// - Its row 0 is the top line of the screen, the other way up from a texture a framebuffer object drew into.
// - It is the window's size in the window's colour format, read as RGB; one level, no repeat (a rectangle texture).
// - Draw into another target while a stage samples it: a draw into the window that samples the window reads pixels
//   the GPU may not have written yet.
// - The GPU reads the window's tiled memory more slowly than a texture's own: sample it once into a smaller target
//   and measure (sdk/PERFORMANCE.md, section 4).
// - glTexImage2D on the texture gives it storage of its own again; glTexSubImage2D and glCopyTexSubImage2D on it record
//   GL_INVALID_OPERATION.
// False without a context, with a multisampled window (its frame is in the sample buffers until the swap), or with
// texture 0 bound.
//
//     glBindTexture(GL_TEXTURE_RECTANGLE_ARB, sceneTexture);
//     glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
//     glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
//     if (!xodk::graphics::gl::UseBackBufferAsTexture())
//         FallBackToASceneTarget();
[[nodiscard]] bool UseBackBufferAsTexture();

// The draws the current context has sent to the GPU since it was made (0 without a context): each glDrawArrays,
// glDrawElements, display list draw and batch of immediate-mode vertices (glBegin to glEnd, up to 1024 vertices) counts
// once, a large client-array draw split into parts once a part. For frame statistics: draws a frame is what costs the CPU.
[[nodiscard]] uint64_t GetDrawCount();

// The current context's waits for room in its staging ring since it was made (all 0 without a context): client arrays
// are copied into the ring at each draw, and a draw that comes back to a part of it the GPU still reads waits inside the
// draw call, which the push buffer's statistics do not show. Waits a frame mean the ring is small for the frame's
// client arrays (XODK_GL_STAGING_BYTES, ContextAttributes::stagingBytes) or the GPU is far behind. The frame
// statistics report them beside the push buffer's.
struct StagingStatistics {
    uint64_t waits;
    uint64_t waitCycles;  // the processor's cycles spent waiting (733 a microsecond)
};
[[nodiscard]] StagingStatistics GetStagingStatistics();

// The address of a GL or GL ES entry point (glClear, glBindBufferARB, ...) by name, or null when XODK has no such
// function; what SDL_GL_GetProcAddress returns.
using Procedure = void (*)();
[[nodiscard]] Procedure GetProcAddress(const char *name);

}  // namespace xodk::graphics::gl
