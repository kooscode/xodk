// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The window's multisampled buffers (framebuffer/framebuffers.h; ARB_multisample, NV_multisample_filter_hint): the NV2A
// multisamples by drawing into buffers of 2 samples a pixel across (CENTER_CORNER_2) or 2 across and 2 down
// (SQUARE_OFFSET_4), with the clip and viewport in pixels (nxdk_pgraph_tests' antialiasing tests). The two samples of
// CENTER_CORNER_2 lie half a pixel apart on a diagonal, as the GeForce3's 2x pattern: an edge along that diagonal is
// rarely split between them (a console measured 3 edge pixels at 2x where 4x gave 22). Each swap reduces them into the
// back buffer: a window-sized quad samples the colour samples as a linear texture at texel coordinates, the right way
// up, so each pixel's sample point lies between its samples and the tent filter averages them, or the convolution filter
// (quincunx for 2 samples, the 3x3 gaussian for 4) filters across pixels as GL_MULTISAMPLE_FILTER_HINT_NV GL_NICEST
// allows. The pass is drawn with the GL's own emitter in GL's initial state, and the title's state comes back after it.

#include "engines/opengl/framebuffer/framebuffers.h"

#include <GL/gl.h>
#include <GL/glext.h>
#include <xodk/debug/output.hpp>
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

constexpr uint32_t PITCH_ALIGNMENT = 64;
// The samples are a texture the resolve samples: 128-byte aligned, as the NV2A requires of texture offsets.
constexpr size_t BUFFER_ALIGNMENT = 128;

uint32_t AlignPitch(uint32_t bytes)
{
    return (bytes + PITCH_ALIGNMENT - 1) & ~(PITCH_ALIGNMENT - 1);
}

constexpr int RESOLVE_PROFILE_SLOTS = 4;
constexpr const char *RESOLVE_PASS_NAME = "OpenGL: multisample resolve";

// Reads the resolve pass's pending time stamps that arrived and writes their GPU_PASS events.
void CollectResolveProfile(MultisampleBuffers &multisample)
{
    for (int slot = 0; slot < RESOLVE_PROFILE_SLOTS; slot++) {
        if (!multisample.profilePending[slot])
            continue;
        GLuint available[2] = {GL_FALSE, GL_FALSE};
        for (int stamp = 0; stamp < 2; stamp++)
            glGetQueryObjectuiv(multisample.profileStamps[slot][stamp], GL_QUERY_RESULT_AVAILABLE, &available[stamp]);
        if (available[0] != GL_TRUE || available[1] != GL_TRUE)
            continue;
        GLuint64 times[2] = {};
        for (int stamp = 0; stamp < 2; stamp++)
            glGetQueryObjectui64v(multisample.profileStamps[slot][stamp], GL_QUERY_RESULT, &times[stamp]);
        multisample.profilePending[slot] = false;
        if (times[1] > times[0] && multisample.profileEpoch[slot] == profile::RecordingEpoch() && profile::IsRecording()) {
            profile::detail::Write(profile::EventType::GPU_PASS, RESOLVE_PASS_NAME, static_cast<int64_t>(times[1] - times[0]),
                                   multisample.profileFrame[slot]);
        }
    }
}

// The texture storage of the colour samples' format.
Storage StorageOfColorFormat(uint32_t colorFormat)
{
    switch (colorFormat) {
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5:
        return Storage::R5G6B5;
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5:
        return Storage::A1R5G5B5;
    default:
        return Storage::BGRA8;
    }
}

// The colour samples as a rectangle texture of samplesWide x samplesHigh texels.
void SetUpResolveTexture(MultisampleBuffers &multisample, uint32_t samplesWide, uint32_t samplesHigh)
{
    TextureObject &texture = multisample.resolveTexture;
    texture.target = GL_TEXTURE_RECTANGLE_ARB;
    texture.minFilter = GL_LINEAR;
    texture.magFilter = GL_LINEAR;
    texture.wrapS = GL_CLAMP_TO_EDGE;
    texture.wrapT = GL_CLAMP_TO_EDGE;
    TextureParametersChanged(texture);
    TextureStorage &storage = texture.storage;
    storage.memory = multisample.color;
    storage.format = StorageOfColorFormat(gpu::GetColorFormat());
    storage.swizzled = false;
    storage.width = samplesWide;
    storage.height = samplesHigh;
    storage.depth = 1;
    storage.levelCount = 1;
    storage.faces = 1;
    storage.pitch = multisample.colorPitch;
    storage.faceBytes = size_t{multisample.colorPitch} * samplesHigh;
    storage.bytes = storage.faceBytes;
    texture.levels[0][0] = TextureLevel{true, static_cast<GLsizei>(samplesWide), static_cast<GLsizei>(samplesHigh), 1, 0, GL_RGB8, BaseFormat::RGB,
                                        storage.format, false};
    TextureImagesChanged();
}

}  // namespace

bool CreateMultisampleBuffers(Context &context, int samples, bool depthStencil, uint32_t depthFormat)
{
    MultisampleBuffers &multisample = context.framebuffers->multisample;
    gpu::Antialiasing mode = samples >= 3 ? gpu::Antialiasing::FOUR_SAMPLES : gpu::Antialiasing::TWO_SAMPLES;
    uint32_t samplesWide = gpu::GetFramebufferWidth() * gpu::SamplesAcross(mode);
    uint32_t samplesHigh = gpu::GetFramebufferHeight() * gpu::SamplesDown(mode);
    multisample.colorPitch = AlignPitch(samplesWide * gpu::ColorBytesPerPixel(gpu::GetColorFormat()));
    uint32_t depthBytesPerSample = depthFormat == NV097_SET_SURFACE_FORMAT_ZETA_Z16 ? 2 : 4;
    multisample.depthPitch = AlignPitch(samplesWide * depthBytesPerSample);
    multisample.depthFormat = depthFormat;
    size_t colorBytes = size_t{multisample.colorPitch} * samplesHigh;
    size_t depthBytes = depthStencil ? size_t{multisample.depthPitch} * samplesHigh : 0;
    // The colour samples stay untiled: the resolve samples them as a texture, and the texture units read tiled memory
    // poorly (the hardware's documentation). The depth buffer goes in a spare tile when one is free, for culling and
    // depth compression (gpu.hpp).
    multisample.color = static_cast<uint8_t *>(gpu::AllocateMemory(colorBytes, BUFFER_ALIGNMENT));
    if (depthStencil) {
        gpu::SurfaceMemory depth = gpu::AllocateDepthBuffer(depthFormat, samplesWide, samplesHigh);
        multisample.depthStencil = static_cast<uint8_t *>(depth.memory);
        multisample.depthPitch = depth.pitch;
        depthBytes = size_t{depth.pitch} * samplesHigh;
    }
    if (multisample.color == nullptr || (depthStencil && multisample.depthStencil == nullptr)) {
        debug::output::Print("OpenGL: %d samples a pixel need %u KiB of multisampled buffers (%u x %u samples); there is no memory for them\n",
                             mode == gpu::Antialiasing::FOUR_SAMPLES ? 4 : 2, static_cast<unsigned>((colorBytes + depthBytes) / 1024), samplesWide,
                             samplesHigh);
        gpu::FreeMemory(multisample.color);
        gpu::FreeMemory(multisample.depthStencil);
        multisample.color = nullptr;
        multisample.depthStencil = nullptr;
        return false;
    }
    multisample.mode = mode;
    multisample.bytes = colorBytes + depthBytes;
    SetUpResolveTexture(multisample, samplesWide, samplesHigh);
    debug::output::Print("OpenGL: %d samples a pixel: %u x %u samples, %u KiB of multisampled buffers\n", mode == gpu::Antialiasing::FOUR_SAMPLES ? 4 : 2,
                         samplesWide, samplesHigh, static_cast<unsigned>(multisample.bytes / 1024));
    return true;
}

void ResolveMultisampleBuffers(Context &context)
{
    FramebufferState &framebuffers = *context.framebuffers;
    MultisampleBuffers &multisample = framebuffers.multisample;
    if (multisample.mode == gpu::Antialiasing::NONE)
        return;
    bool profiling = profile::IsRecording();
    int profileSlot = -1;
    if (profiling) {
        CollectResolveProfile(multisample);
        if (multisample.profileStamps[0][0] == 0)
            glGenQueries(RESOLVE_PROFILE_SLOTS * 2, &multisample.profileStamps[0][0]);
        for (int attempt = 0; attempt < RESOLVE_PROFILE_SLOTS; attempt++) {
            int candidate = (multisample.profileNext + attempt) % RESOLVE_PROFILE_SLOTS;
            if (!multisample.profilePending[candidate]) {
                profileSlot = candidate;
                break;
            }
        }
        if (profileSlot >= 0)
            glQueryCounter(multisample.profileStamps[profileSlot][0], GL_TIMESTAMP);
    }
    auto width = static_cast<float>(gpu::GetFramebufferWidth());
    auto height = static_cast<float>(gpu::GetFramebufferHeight());
    auto across = static_cast<float>(gpu::SamplesAcross(multisample.mode));
    auto down = static_cast<float>(gpu::SamplesDown(multisample.mode));
    bool convolution = context.state.multisample.filterHint == GL_NICEST;
    gpu::ConvolutionKernel kernel = multisample.mode == gpu::Antialiasing::TWO_SAMPLES ? gpu::ConvolutionKernel::QUINCUNX : gpu::ConvolutionKernel::GAUSSIAN_3;
    multisample.resolveTexture.convolution = convolution ? std::optional(kernel) : std::nullopt;
    TextureParametersChanged(multisample.resolveTexture);

    // The pass: the back buffer as the surface, the samples on unit 0 at texel coordinates.
    FramebufferObject *bound = framebuffers.bound;
    framebuffers.bound = nullptr;
    framebuffers.resolving = true;
    SurfaceChanged(context);
    TextureObject *samples = &multisample.resolveTexture;
    auto setUp = [samples](State &pass) {
        TextureUnit &unit = pass.texture.units[0];
        unit.enabledTargets = 1u << static_cast<int>(TextureTarget::RECTANGLE);
        unit.bound[static_cast<int>(TextureTarget::RECTANGLE)] = samples;
        unit.environment.mode = GL_REPLACE;
    };
    // The samples' first line is the window's top row (the window is drawn top down), and a linear texture's row 0 is its
    // first line: the quad's top corners (GL's y = height) take row 0, its bottom corners the last row.
    PassQuad quad{{{0.0f, 0.0f}, {width, 0.0f}, {width, height}, {0.0f, height}},
                  0.0f,
                  {{0.0f, height * down}, {width * across, height * down}, {width * across, 0.0f}, {0.0f, 0.0f}},
                  true};
    DrawPassQuad(context, RESOLVE_PASS_NAME, setUp, quad);
    if (profileSlot >= 0) {
        glQueryCounter(multisample.profileStamps[profileSlot][1], GL_TIMESTAMP);
        multisample.profilePending[profileSlot] = true;
        multisample.profileFrame[profileSlot] = static_cast<uint16_t>(profile::GetStatistics().frames + 1);
        multisample.profileEpoch[profileSlot] = profile::RecordingEpoch();
        multisample.profileNext = (profileSlot + 1) % RESOLVE_PROFILE_SLOTS;
    }
    framebuffers.bound = bound;
    framebuffers.resolving = false;
    SurfaceChanged(context);
}

}  // namespace xodk::graphics::gl
