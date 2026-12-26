// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// SDL's OpenGL callbacks on XODK's OpenGL 1.5 (<xodk/graphics/gl.hpp>): contexts
// for the one window, full screen at its video mode, drawing into the GPU's framebuffers. This file is linked into a
// title that uses OpenGL with SDL (xodk.mk: XODK_SDL_OPENGL), and with it the whole GL, so loading the library does
// nothing and SDL_GL_GetProcAddress searches the GL's own table; sdl_video.cpp installs the callbacks through
// xodk_sdl_install_opengl.
//
// The attributes (gl::ContextAttributes): SDL_GL_RED_SIZE, GREEN and BLUE of at most 5, 6 and 5 give R5G6B5 colour
// buffers in the 16-bit video mode of the window's size, else the video mode's depth decides; SDL_GL_DEPTH_SIZE of at
// most 16 with no SDL_GL_STENCIL_SIZE gives a 16-bit depth buffer (SDL's defaults, 16 and 0, do), more gives 24 bits
// with 8 of stencil, none gives none; SDL_GL_DOUBLEBUFFER 1 gives triple buffering (SDL_HINT_VIDEO_DOUBLE_BUFFER "1":
// double, one colour buffer less), 0 one buffer drawn while it is shown; SDL_GL_MULTISAMPLEBUFFERS and
// SDL_GL_MULTISAMPLESAMPLES give 2 or 4 samples a pixel (ARB_multisample), where there is memory for them. Contexts are
// OpenGL 1.5, compatibility profile: a request for 2.0 or 2.1 in the compatibility profile gets 1.5 too (SDL's own
// OpenGL renderer asks for 2.1 and reads GL_VERSION for what it got); a request for a later version, a core or ES
// profile, more than 4 samples, sRGB, stereo or an accumulation buffer fails.
// The hint XODK_GL_STAGING_BYTES sets the GPU memory client vertex arrays are staged in (gl::ContextAttributes::
// stagingBytes, in bytes: "524288" for 512 KB; 2 MB without it).
//
// While a context lives, each swap draws the frame overlay (the on-screen keyboard, toasts) into the frame it shows, as
// SDL's renderer does into its frames, so the video driver does not draw them over the buffer on screen (which the next
// queued frame, drawn without them, would replace: they flickered).

#include "video/sdl_video.h"

#include <xodk/graphics/gl.hpp>
#include <xodk/graphics/gpu.hpp>
#include <xodk/graphics/video.hpp>

namespace xodk::graphics::sdl {

namespace {

// How long a swap waits for the GPU to finish the frame before it copies the overlay in.
constexpr uint32_t FENCE_WAIT_MILLISECONDS = 2000;
constexpr const char *STAGING_BYTES_HINT = "XODK_GL_STAGING_BYTES";

// The staging bytes XODK_GL_STAGING_BYTES asks for, or 0 (the GL's default) without it.
int StagingBytesOfHint()
{
    const char *hint = SDL_GetHint(STAGING_BYTES_HINT);
    if (hint == nullptr)
        return 0;
    return static_cast<int>(SDL_strtol(hint, nullptr, 0));
}

// Copies the frame overlay's layers into the back buffer the GL drew the frame in, once the GPU has finished drawing it
// (the processor writes the copy). The images are opaque and in the screen's format, as SDL's renderer draws them.
// Nothing waits while no layer shows anything.
void DrawFrameOverlayIntoBackBuffer()
{
    auto width = static_cast<int>(gpu::GetFramebufferWidth());
    auto height = static_cast<int>(gpu::GetFramebufferHeight());
    FrameOverlay overlays[FRAME_OVERLAY_LAYERS];
    bool shown[FRAME_OVERLAY_LAYERS] = {};
    bool anyShown = false;
    for (int layer = 0; layer < FRAME_OVERLAY_LAYERS; layer++) {
        shown[layer] = GetFrameOverlay(layer, width, height, &overlays[layer]);
        anyShown = anyShown || shown[layer];
    }
    uint32_t *backBuffer = gpu::GetBackBuffer();
    if (!anyShown || backBuffer == nullptr || !gpu::WaitForFence(gpu::InsertFence(), FENCE_WAIT_MILLISECONDS))
        return;
    SDL_Surface *target = SDL_CreateSurfaceFrom(width, height, FormatOfDepth(video::GetMode().bitsPerPixel), backBuffer,
                                                static_cast<int>(gpu::GetFramebufferPitch()));
    if (target == nullptr)
        return;
    for (int layer = 0; layer < FRAME_OVERLAY_LAYERS; layer++) {
        if (!shown[layer])
            continue;
        SDL_Surface *image = const_cast<SDL_Surface *>(overlays[layer].image);
        SDL_Rect destination{overlays[layer].position.x, overlays[layer].position.y, image->w, image->h};
        SDL_BlitSurface(image, nullptr, target, &destination);
    }
    SDL_DestroySurface(target);
    FlushScreen();
}

// Why the GL cannot make the context the attributes ask for, or null when it can.
const char *UnsupportedRequest(const SDL_VideoDevice *device)
{
    const auto &config = device->gl_config;
    if ((config.profile_mask & SDL_GL_CONTEXT_PROFILE_ES) != 0)
        return "OpenGL ES contexts are not available through SDL yet; XODK's OpenGL is version 1.5";
    if ((config.profile_mask & SDL_GL_CONTEXT_PROFILE_CORE) != 0 || config.major_version > 2 || (config.major_version == 2 && config.minor_version > 1))
        return "XODK's OpenGL is version 1.5, compatibility profile";
    if (config.multisamplesamples > 4)
        return "the NV2A multisamples with 2 or 4 samples a pixel";
    if (config.framebuffer_srgb_capable > 0 || config.floatbuffers > 0)
        return "XODK's OpenGL has no sRGB or floating-point framebuffer";
    if (config.stereo > 0)
        return "the console has no stereo output";
    if (config.accum_red_size > 0 || config.accum_green_size > 0 || config.accum_blue_size > 0 || config.accum_alpha_size > 0)
        return "XODK's OpenGL has no accumulation buffer yet";
    return nullptr;
}

bool LoadGlLibrary(SDL_VideoDevice *, const char *)
{
    return true;
}

SDL_FunctionPointer GetGlProcAddress(SDL_VideoDevice *, const char *name)
{
    return reinterpret_cast<SDL_FunctionPointer>(gl::GetProcAddress(name));
}

void UnloadGlLibrary(SDL_VideoDevice *)
{
    // Nothing to unload: the GL is part of the title.
}

void GetDefaultGlProfile(SDL_VideoDevice *, int *mask, int *major, int *minor)
{
    *mask = SDL_GL_CONTEXT_PROFILE_COMPATIBILITY;
    *major = 1;
    *minor = 5;
}

SDL_GLContext CreateGlContext(SDL_VideoDevice *device, SDL_Window *)
{
    if (const char *reason = UnsupportedRequest(device)) {
        SDL_SetError("%s", reason);
        return nullptr;
    }
    const auto &config = device->gl_config;
    gl::ContextAttributes attributes;
    attributes.redBits = config.red_size;
    attributes.greenBits = config.green_size;
    attributes.blueBits = config.blue_size;
    attributes.alphaBits = config.alpha_size;
    attributes.depthBits = config.depth_size;
    attributes.stencilBits = config.stencil_size;
    attributes.framebufferCount = config.double_buffer == 0 ? 1 : SDL_GetHintBoolean(SDL_HINT_VIDEO_DOUBLE_BUFFER, false) ? 2 : 3;
    attributes.samples = config.multisamplebuffers > 0 ? config.multisamplesamples : 0;
    attributes.stagingBytes = StagingBytesOfHint();
    gl::ContextResult result = gl::ContextResult::SUCCESS;
    video::VideoMode modeBeforeContext = video::GetMode();
    gl::Context *context = gl::CreateContext(attributes, &result);
    if (context == nullptr) {
        SDL_SetError("OpenGL context: %s", gl::DescribeContextResult(result));
        return nullptr;
    }
    RecordContextColorDepth(modeBeforeContext);
    // SDL takes a new context as current.
    static_cast<void>(gl::MakeCurrent(context));
    SetRendererDrawsFrameOverlay(true);
    return reinterpret_cast<SDL_GLContext>(context);
}

bool MakeGlCurrent(SDL_VideoDevice *, SDL_Window *, SDL_GLContext context)
{
    if (!gl::MakeCurrent(reinterpret_cast<gl::Context *>(context)))
        return SDL_SetError("Not an OpenGL context");
    return true;
}

bool SetGlSwapInterval(SDL_VideoDevice *, int interval)
{
    if (!gl::SetSwapInterval(interval))
        return SDL_SetError("No current OpenGL context, or a swap interval below -1");
    return true;
}

bool GetGlSwapInterval(SDL_VideoDevice *, int *interval)
{
    *interval = gl::GetSwapInterval();
    return true;
}

bool SwapGlWindow(SDL_VideoDevice *, SDL_Window *)
{
    DrawFrameOverlayIntoBackBuffer();
    gl::SwapBuffers();
    return true;
}

bool DestroyGlContext(SDL_VideoDevice *, SDL_GLContext context)
{
    SetRendererDrawsFrameOverlay(false);
    gl::DestroyContext(reinterpret_cast<gl::Context *>(context));
    return true;
}

}  // namespace

}  // namespace xodk::graphics::sdl

extern "C" void xodk_sdl_install_opengl(SDL_VideoDevice *device)
{
    using namespace xodk::graphics::sdl;
    device->GL_LoadLibrary = LoadGlLibrary;
    device->GL_GetProcAddress = GetGlProcAddress;
    device->GL_UnloadLibrary = UnloadGlLibrary;
    device->GL_DefaultProfileConfig = GetDefaultGlProfile;
    device->GL_CreateContext = CreateGlContext;
    device->GL_MakeCurrent = MakeGlCurrent;
    device->GL_SetSwapInterval = SetGlSwapInterval;
    device->GL_GetSwapInterval = GetGlSwapInterval;
    device->GL_SwapWindow = SwapGlWindow;
    device->GL_DestroyContext = DestroyGlContext;
}
