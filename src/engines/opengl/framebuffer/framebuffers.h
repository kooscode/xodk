// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Framebuffers: EXT_framebuffer_object's framebuffer objects
// and renderbuffers, the surface draws go to (the window's or a framebuffer object's, as gpu::SetRenderTarget takes it),
// reading a surface back (glReadPixels, glCopyTexImage), and ARB_multisample's buffers for the window, reduced to the back
// buffer at each swap.
//
// What the NV2A can draw into: one colour buffer (A8R8G8B8 or R5G6B5) and one depth-stencil buffer (Z24S8 or Z16), both
// swizzled (power-of-two sides, pixels of the same size) or both linear (lines 64 bytes apart), at addresses 64-byte
// aligned. A texture of power-of-two sides is swizzled and is drawn into swizzled; renderbuffers are swizzled when their
// sides are powers of two and linear otherwise, so that attachments of one size go together. Depth and stencil share one
// buffer: a framebuffer with both attaches one depth-stencil renderbuffer (EXT_packed_depth_stencil) or depth texture to
// both. Anything else is GL_FRAMEBUFFER_UNSUPPORTED_EXT.

#pragma once

#include "engines/opengl/state/state.h"
#include "engines/opengl/texture/textures.h"
#include <functional>
#include <memory>
#include <unordered_map>

namespace xodk::graphics::gl {

inline constexpr int MAX_RENDERBUFFER_SIZE = 4096;
inline constexpr int MAX_COLOR_ATTACHMENTS = 1;

// --- Renderbuffers

// What a depth-stencil buffer's stencil holds, so a depth clear can clear the stencil with it: clearing depth and
// stencil together is what lets the GPU store a cleared depth buffer compressed (and fast to cull); a depth-only clear
// of a Z24S8 buffer leaves its packets as they were. uniform: every stencil value is value, or not yet defined by GL
// (value -1: a new buffer, whose contents GL leaves undefined); false once a draw may have written stencil.
struct StencilContent {
    bool uniform = true;
    int value = -1;
};

struct RenderbufferObject {
    GLuint name = 0;
    GLenum internalFormat = GL_RGBA;
    GLsizei width = 0;
    GLsizei height = 0;
    // What it holds: a colour buffer (colorFormat), or a depth-stencil buffer (depthFormat) with depth, stencil or both.
    bool color = false;
    bool depth = false;
    bool stencil = false;
    uint32_t colorFormat = NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8;
    uint32_t depthFormat = NV097_SET_SURFACE_FORMAT_ZETA_Z24S8;
    uint8_t *memory = nullptr;
    size_t bytes = 0;
    bool swizzled = false;
    uint32_t pitch = 0;
    GpuUse use;
    StencilContent stencilContent;
};

// --- Framebuffer objects

enum class AttachmentPoint : uint8_t {
    COLOR,
    DEPTH,
    STENCIL,
};

inline constexpr int ATTACHMENT_POINTS = 3;

// What an attachment point holds: nothing (GL_NONE), a texture image (a level of a 1D, 2D or rectangle texture, or of a
// cube map's face) or a renderbuffer.
struct Attachment {
    GLenum type = GL_NONE;
    GLuint name = 0;
    TextureObject *texture = nullptr;
    RenderbufferObject *renderbuffer = nullptr;
    GLint level = 0;
    int face = 0;
    GLint zOffset = 0;
    // GL_TEXTURE_3D's attachments are recorded and never complete.
    bool threeDimensional = false;
};

struct FramebufferObject {
    GLuint name = 0;
    Attachment attachments[ATTACHMENT_POINTS];
    GLenum drawBuffer = GL_COLOR_ATTACHMENT0_EXT;
    GLenum readBuffer = GL_COLOR_ATTACHMENT0_EXT;
};

// --- The window's multisampled buffers (ARB_multisample)

// The colour and depth-stencil samples of the window's framebuffer when the context was made with samples: drawn into
// instead of the back buffer, and reduced into it at each swap by sampling the colour samples as a linear texture
// (resolveTexture) with a tent filter (two or four samples averaged) or, with GL_MULTISAMPLE_FILTER_HINT_NV GL_NICEST, the
// convolution filter (quincunx for two samples, the 3x3 gaussian for four).
struct MultisampleBuffers {
    gpu::Antialiasing mode = gpu::Antialiasing::NONE;
    uint8_t *color = nullptr;
    uint8_t *depthStencil = nullptr;
    uint32_t colorPitch = 0;
    uint32_t depthPitch = 0;
    // NV097_SET_SURFACE_FORMAT_ZETA_Z24S8 or _Z16.
    uint32_t depthFormat = NV097_SET_SURFACE_FORMAT_ZETA_Z24S8;
    size_t bytes = 0;
    TextureObject resolveTexture;
    // The resolve pass's GPU time for the profiler (GPU_PASS, "OpenGL: multisample resolve"): two GL_TIMESTAMP queries
    // per slot, read a few frames later.
    GLuint profileStamps[4][2] = {};
    bool profilePending[4] = {};
    uint16_t profileFrame[4] = {};
    uint32_t profileEpoch[4] = {};
    int profileNext = 0;
};

// --- The context's framebuffer state

struct FramebufferState {
    std::unordered_map<GLuint, std::unique_ptr<FramebufferObject>> framebuffers;
    GLuint nextFramebufferName = 1;
    std::unordered_map<GLuint, std::unique_ptr<RenderbufferObject>> renderbuffers;
    GLuint nextRenderbufferName = 1;
    // The framebuffer object draws and reads go to (null: the window's), and the bound renderbuffer (null: none).
    FramebufferObject *bound = nullptr;
    RenderbufferObject *boundRenderbuffer = nullptr;
    // The bound framebuffer object's status, worked out by SurfaceChanged, which every change that can alter it calls
    // (binding, attaching, draw and read buffers, attached images' storage, deletions); IsSurfaceComplete reads it on
    // every draw.
    GLenum boundStatus = GL_FRAMEBUFFER_COMPLETE_EXT;
    // The window's draw and read buffers (glDrawBuffer, glReadBuffer): GL_BACK (the front buffer is the same here) or
    // GL_NONE.
    GLenum windowDrawBuffer = GL_BACK;
    GLenum windowReadBuffer = GL_BACK;
    MultisampleBuffers multisample;
    // The window's stencil (its depth-stencil buffer's, or the multisampled one's).
    StencilContent windowStencil;
    GLenum multisampleFilterHint = GL_DONT_CARE;
    // While the swap reduces the multisampled buffers, draws go to the back buffer.
    bool resolving = false;
    // glDrawPixels' image, as a rectangle texture its quad samples (api/raster_pixels.cpp).
    TextureObject drawPixelsTexture;
};

// --- Completeness and the surface (framebuffers.cpp)

// EXT_framebuffer_object's status of a framebuffer object (GL_FRAMEBUFFER_COMPLETE_EXT, or what is wrong).
[[nodiscard]] GLenum FramebufferStatus(const FramebufferObject &framebuffer);

// Sets context.surface from what draws go to now (the bound framebuffer object, the window's multisampled buffers, or the
// back buffer) and marks the groups that depend on it dirty: SURFACE (the render target, set at the next draw), the
// viewport, the transform, the scissor, culling, the stipple, the texture stages (rebound, so their cache drops a target
// drawn into before) and the vertex program's constants.
void SurfaceChanged(Context &context);

// ClaimGpu's SURFACE work: waits for the drawing so far (a framebuffer object's texture may be sampled next) and sets the
// render target, in blocks of their own.
void TargetSurface(Context &context);

// Whether draws and clears can go to the surface: false, with GL_INVALID_FRAMEBUFFER_OPERATION_EXT recorded, while the
// bound framebuffer object is not complete.
[[nodiscard]] bool IsSurfaceComplete(Context &context);

// Marks the bound framebuffer object's attachments as in use by the draw or clear about to be emitted.
void MarkAttachmentsUsed(Context &context);

// The stencil content of the depth-stencil buffer draws go to: the window's, or the bound framebuffer object's stencil
// renderbuffer's; null for none or a texture's.
[[nodiscard]] StencilContent *TargetStencilContent(Context &context);

// A draw is about to be emitted: when it may write stencil, the target's stencil is no longer uniform.
void NoteStencilWrites(Context &context);

// A framebuffer object's texture was redefined or its storage replaced (texture/images.cpp calls it): the surface is set
// again when the texture is attached to the bound framebuffer object.
void TextureStorageChanged(Context &context, const TextureObject &texture);

// Lets another client of the GPU (the video player's DrawFrameToTexture) draw into level 0 of the current context's 2D
// or rectangle texture name: makes the texture's storage one the GPU draws into (as a framebuffer object's), waits for
// the drawing so far, sets the render target to the level and calls draw with its width and height; then marks the
// texture in use by that drawing and the GL's surface and texture stages to be set again at its next draw (draw claims
// the GPU's state, so the rest is sent again too). False, with nothing drawn, without a current context, or when the
// texture's level 0 is not a colour image the GPU draws into.
[[nodiscard]] bool DrawIntoTexture(GLuint name, const std::function<void(uint32_t width, uint32_t height)> &draw);

// Detaches a texture or renderbuffer about to be deleted from every framebuffer object.
void DetachTexture(Context &context, const TextureObject &texture);
void DetachRenderbuffer(Context &context, const RenderbufferObject &renderbuffer);

// Makes a renderbuffer's storage for internalFormat at width x height; false when the format is not one a renderbuffer
// takes (GL_INVALID_ENUM) or there is no memory (GL_OUT_OF_MEMORY, recorded).
[[nodiscard]] bool DefineRenderbuffer(Context &context, RenderbufferObject &renderbuffer, GLenum internalFormat, GLsizei width, GLsizei height);

// Frees every framebuffer object, renderbuffer and multisampled buffer (the context goes away; the GPU is done).
void FreeFramebuffers(Context &context);

// --- Reading the surface (framebuffers.cpp)

// The colour buffer reads come from: its memory as the CPU reads it (swizzled buffers unswizzled), lines pitch bytes apart
// at the surface's colour format, and the samples a pixel holds across and down (each pixel is their average).
struct ReadableSurface {
    const uint8_t *memory;
    uint32_t pitch;
    uint32_t colorFormat;
    uint32_t width;
    uint32_t height;
    uint32_t samplesAcross;
    uint32_t samplesDown;
    bool bottomUp;
    int alphaBits;
    // Holds a swizzled buffer's lines.
    std::vector<uint8_t> unswizzled;
};

// The surface glReadPixels and glCopyTexImage read, once the GPU has drawn everything before; false, with the error
// recorded, when there is none to read (GL_INVALID_OPERATION: the read buffer is GL_NONE or has no colour attachment;
// GL_INVALID_FRAMEBUFFER_OPERATION_EXT: the framebuffer object is not complete).
[[nodiscard]] bool ReadSurface(Context &context, ReadableSurface &surface);

// The read surface's width x height rectangle at GL window coordinates (x, y; rows bottom up) as RGBA bytes in rgba
// (glReadPixels, glCopyTexImage); pixels outside the surface are 0. False, with the error recorded, as ReadSurface.
[[nodiscard]] bool ReadFramebuffer(Context &context, GLint x, GLint y, GLsizei width, GLsizei height, std::vector<uint8_t> &rgba);

// --- The GL's own draws (internal_passes.cpp)

// A quad of the GL's own: its corners in the surface's pixels (GL's window coordinates), its depth (glOrtho's -1 to 1)
// and, when textured, unit 0's coordinates at each corner.
struct PassQuad {
    float corners[4][2];
    float z;
    float textureCoordinates[4][2];
    bool textured;
};

// Draws quad on the surface in GL's initial state as setUp changes it (a window projection over the surface, no vertex
// program, the textures bound as they are), then puts the title's state back. Passes do not nest (the title's state
// waits in the context's one savedForPass); a pass allocates nothing. While the profiler records, the pass is a span
// named profileName (a string literal), its draw inside it.
void DrawPassQuad(Context &context, const char *profileName, const std::function<void(State &)> &setUp, const PassQuad &quad);

// glClear on a swizzled surface, or one whose depth-stencil buffer stands in for its colour buffer: a quad of the clear
// values through the scissor and the write masks (the NV2A clears swizzled surfaces only as linear ones; xemu loses a
// depth buffer cleared under a colour buffer at the same address).
void ClearByDrawing(Context &context, GLbitfield mask);

// --- The window's multisampled buffers (multisample.cpp)

// Makes the window's multisampled buffers for samples (2, or 3 and more for 4) at the framebuffers' size and colour
// format, with a depth-stencil buffer of depthFormat (Z24S8 or Z16) when depthStencil; false when there is no memory for
// them.
[[nodiscard]] bool CreateMultisampleBuffers(Context &context, int samples, bool depthStencil, uint32_t depthFormat);

// The swap's first step: reduces the multisampled buffers into the back buffer (nothing without them).
void ResolveMultisampleBuffers(Context &context);

}  // namespace xodk::graphics::gl
