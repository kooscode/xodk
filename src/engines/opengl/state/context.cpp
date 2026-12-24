// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Contexts (<xodk/graphics/gl.hpp>): making one for the GPU's framebuffers (with
// multisampled buffers when asked for), making it current, swapping its frames at the swap interval, destroying it; GL's
// initial state and its error flag.

#include "engines/opengl/state/state.h"

#include "engines/opengl/emit/emitter.h"
#include "engines/opengl/framebuffer/framebuffers.h"
#include "engines/opengl/geometry/buffers.h"
#include "engines/opengl/state/display_lists.h"
#include "engines/opengl/state/resources.h"
#include "engines/opengl/statistics/frame_capture.h"
#include "engines/opengl/statistics/profile_records.h"
#include "engines/opengl/statistics/whatif_timing.h"
#include "engines/opengl/sync/sync.h"
#include "engines/opengl/texture/textures.h"
#include <algorithm>
#include <chrono>
#include <xodk/debug/output.hpp>
#include <xodk/graphics/video.hpp>
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

// The one context (one window), and the current one.
Context *theContext = nullptr;
Context *currentContext = nullptr;

// How long a swap waits for a back buffer to come free, and a destroyed context for the GPU to finish with its memory.
constexpr auto SWAP_TIMEOUT = std::chrono::seconds(2);
constexpr uint32_t DESTROY_TIMEOUT_MILLISECONDS = 2000;
// The most samples a pixel the NV2A multisamples with.
constexpr int MAXIMUM_SAMPLES = 4;

// --- Making a context

// The colour bits of a framebuffer format.
void SetColorBits(ContextAttributes &attributes, uint32_t colorFormat)
{
    switch (colorFormat) {
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5:
        attributes.redBits = 5;
        attributes.greenBits = 6;
        attributes.blueBits = 5;
        attributes.alphaBits = 0;
        break;
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5:
        attributes.redBits = 5;
        attributes.greenBits = 5;
        attributes.blueBits = 5;
        attributes.alphaBits = 0;
        break;
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X8R8G8B8_Z8R8G8B8:
        attributes.redBits = 8;
        attributes.greenBits = 8;
        attributes.blueBits = 8;
        attributes.alphaBits = 0;
        break;
    default:
        attributes.redBits = 8;
        attributes.greenBits = 8;
        attributes.blueBits = 8;
        attributes.alphaBits = 8;
        break;
    }
}

// What the GPU's framebuffers have, as attributes; multisampled (samples 2 or 4), the depth-stencil buffer is the
// multisampled one's, of multisampleDepthFormat (when the title asked for depth or stencil).
ContextAttributes FramebufferAttributes(int samples, bool depthStencil, uint32_t multisampleDepthFormat, size_t stagingBytes)
{
    ContextAttributes attributes;
    SetColorBits(attributes, gpu::GetColorFormat());
    bool depth = gpu::IsDepthBufferEnabled();
    bool depth16 = gpu::GetDepthFormat() == NV097_SET_SURFACE_FORMAT_ZETA_Z16;
    if (samples > 1) {
        depth = depthStencil;
        depth16 = multisampleDepthFormat == NV097_SET_SURFACE_FORMAT_ZETA_Z16;
    }
    attributes.depthBits = depth ? (depth16 ? 16 : 24) : 0;
    attributes.stencilBits = depth && !depth16 ? 8 : 0;
    attributes.framebufferCount = gpu::GetFramebufferCount();
    attributes.samples = samples > 1 ? samples : 0;
    attributes.stagingBytes = static_cast<int>(stagingBytes);
    return attributes;
}

bool IsSupported(const ContextAttributes &attributes)
{
    return attributes.framebufferCount >= 1 && attributes.framebufferCount <= 3 && attributes.redBits <= 8 && attributes.greenBits <= 8
           && attributes.blueBits <= 8 && attributes.alphaBits <= 8 && attributes.depthBits <= 24 && attributes.stencilBits <= 8
           && attributes.samples <= MAXIMUM_SAMPLES && (attributes.stagingBytes <= 0 || static_cast<size_t>(attributes.stagingBytes) <= MAXIMUM_STAGING_BYTES);
}

// The staging ring's bytes for what attributes ask for (0 or less: the default): a multiple of STAGING_GRANULE, at least
// the minimum.
size_t StagingBytesOf(const ContextAttributes &attributes)
{
    if (attributes.stagingBytes <= 0)
        return DEFAULT_STAGING_BYTES;
    size_t asked = std::max(static_cast<size_t>(attributes.stagingBytes), MINIMUM_STAGING_BYTES);
    return (asked + STAGING_GRANULE - 1) / STAGING_GRANULE * STAGING_GRANULE;
}

// 0 (no multisampling), 2 or 4 samples for what attributes ask for.
int SamplesOf(const ContextAttributes &attributes)
{
    if (attributes.samples <= 1)
        return 0;
    return attributes.samples == 2 ? 2 : 4;
}

// Whether attributes ask for no more colour than R5G6B5 holds: some colour bits, at most 5, 6 and 5. The alpha bits do
// not count (SDL asks for 8 unless told otherwise); R5G6B5 has none.
bool AsksForSixteenBitColor(const ContextAttributes &attributes)
{
    bool some = attributes.redBits > 0 || attributes.greenBits > 0 || attributes.blueBits > 0;
    return some && attributes.redBits <= 5 && attributes.greenBits <= 6 && attributes.blueBits <= 5;
}

// The depth-stencil format for what attributes ask for: Z16 for at most 16 bits of depth and no stencil, else Z24S8.
uint32_t DepthFormatOf(const ContextAttributes &attributes)
{
    bool sixteen = attributes.depthBits <= 16 && attributes.stencilBits <= 0;
    return sixteen ? NV097_SET_SURFACE_FORMAT_ZETA_Z16 : NV097_SET_SURFACE_FORMAT_ZETA_Z24S8;
}

// The 32-bit mode a context's 16-bit colour replaced (width 0: none). It outlives the context, since the mode does: the
// next context that asks for more colour gets it back.
video::VideoMode modeBeforeSixteenBit;

bool IsSameModeButDepth(const video::VideoMode &first, const video::VideoMode &second)
{
    return first.width == second.width && first.height == second.height && first.refreshHz == second.refreshHz;
}

// A 32-bit video mode becomes the 16-bit one of its size for a context that asks for 16-bit colour (the GPU scans its
// colour buffers out, so their format is the mode's), and a 16-bit mode an earlier context left that way becomes the
// 32-bit one again for a context that asks for more; false when the console does not allow it, and the mode stays. A
// 16-bit mode the title set itself stays, with a line on the debug output when the context asked for more.
bool MatchVideoModeToColor(const ContextAttributes &attributes)
{
    video::VideoMode mode = video::GetMode();
    if (modeBeforeSixteenBit.width != 0 && (mode.bitsPerPixel != 16 || !IsSameModeButDepth(mode, modeBeforeSixteenBit)))
        modeBeforeSixteenBit = video::VideoMode{};
    if (AsksForSixteenBitColor(attributes)) {
        if (mode.bitsPerPixel != 32)
            return true;
        if (video::SetMode(mode.width, mode.height, 16, mode.refreshHz)) {
            modeBeforeSixteenBit = mode;
            return true;
        }
        debug::output::Print("OpenGL: no 16-bit mode at %d x %d; the colour buffers stay 32-bit\n", mode.width, mode.height);
        return video::SetMode(mode.width, mode.height, mode.bitsPerPixel, mode.refreshHz);
    }
    if (mode.bitsPerPixel == 32 || attributes.redBits + attributes.greenBits + attributes.blueBits == 0)
        return true;
    if (modeBeforeSixteenBit.width == 0) {
        debug::output::Print("OpenGL: the video mode is %d-bit, so the colour buffers are too (%d/%d/%d bits asked for)\n", mode.bitsPerPixel,
                             attributes.redBits, attributes.greenBits, attributes.blueBits);
        return true;
    }
    video::VideoMode before = modeBeforeSixteenBit;
    modeBeforeSixteenBit = video::VideoMode{};
    if (video::SetMode(before.width, before.height, before.bitsPerPixel, before.refreshHz))
        return true;
    debug::output::Print("OpenGL: the %d-bit mode at %d x %d could not be set again; the colour buffers stay %d-bit\n", before.bitsPerPixel,
                         before.width, before.height, mode.bitsPerPixel);
    return video::SetMode(mode.width, mode.height, mode.bitsPerPixel, mode.refreshHz);
}

// Puts back the video mode a context that failed changed (MatchVideoModeToColor), once the GPU is stopped again.
void RestoreVideoMode(const video::VideoMode &original)
{
    video::VideoMode changed = video::GetMode();
    if (changed.bitsPerPixel == original.bitsPerPixel || gpu::GetFramebufferBytes() != 0)
        return;
    if (video::SetMode(original.width, original.height, original.bitsPerPixel, original.refreshHz))
        modeBeforeSixteenBit = original.bitsPerPixel == 16 ? changed : video::VideoMode{};
}

// The framebuffers' colour format for the video mode's depth.
uint32_t ColorFormatOfVideoMode()
{
    switch (video::GetMode().bitsPerPixel) {
    case 16:
        return NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5;
    case 15:
        return NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5;
    default:
        return NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8;
    }
}

// Sets the framebuffers the GPU starts with; false when the GPU takes none of them.
bool ConfigureFramebuffers(const ContextAttributes &attributes, bool depthStencil)
{
    gpu::SetColorFormat(ColorFormatOfVideoMode());
    if (!gpu::SetFramebufferCount(attributes.framebufferCount) || !gpu::SetDepthBufferEnabled(depthStencil))
        return false;
    return !depthStencil || gpu::SetDepthFormat(DepthFormatOf(attributes));
}

// Every unit binds the default texture of each target (name 0).
void BindDefaultTextures(Context &context)
{
    for (TextureUnit &unit : context.state.texture.units) {
        for (int target = 0; target < TEXTURE_TARGETS; target++)
            unit.bound[target] = context.objects.defaultTextures[target].get();
    }
}

// The new context's framebuffer, memory and state, once the GPU runs; false when there is no memory for it.
bool SetUpContext(Context &context, int samples, bool depthStencil, uint32_t depthFormat, size_t stagingBytes)
{
    // On a page boundary: the ring shares no page with other memory (AllocateStaging keeps pages the GPU reads unwritten).
    context.staging.memory = static_cast<uint8_t *>(gpu::AllocateMemory(stagingBytes, 4096));
    if (context.staging.memory == nullptr)
        return false;
    context.staging.physicalAddress = gpu::PhysicalAddressOf(context.staging.memory);
    context.staging.bytes = stagingBytes;
    if (samples > 1 && !CreateMultisampleBuffers(context, samples, depthStencil, depthFormat))
        return false;
    context.attributes = FramebufferAttributes(samples, depthStencil, depthFormat, stagingBytes);
    InitializeState(context.state, static_cast<int>(gpu::GetFramebufferWidth()), static_cast<int>(gpu::GetFramebufferHeight()));
    SurfaceChanged(context);
    BindDefaultTextures(context);
    context.lastSwapVerticalBlank = gpu::GetVerticalBlankCount();
    // The GPU's last release (gpu::Shutdown) may have turned the video output off; the mode stays as it was.
    video::SetOutputEnabled(true);
    gpu::TargetBackBuffer();
    // The display shows the GPU's frames from the first swap on (the picture on screen stays until then): the video
    // mode's own framebuffer is idle after it and given back (the debug screen gets a new one if it draws).
    context.modeFramebufferHeld = !video::ReleaseFramebuffer();
    return true;
}

// Puts the frame's multisampled buffers into the back buffer once, before another client draws over the frame
// (gpu::ResolveFrame): the swap then skips its own copy. Draws after it in the same frame are not shown.
void ResolveFrameForOverlay(void *data)
{
    auto *context = static_cast<Context *>(data);
    if (context != currentContext || context->frameResolved)
        return;
    ResolveMultisampleBuffers(*context);
    context->frameResolved = true;
}

Context *Fail(ContextResult reason, ContextResult *result)
{
    if (result != nullptr)
        *result = reason;
    return nullptr;
}

// Frees the context's textures, buffers, display lists and palettes (the GPU is done with them).
void FreeObjects(Context &context)
{
    ObjectTables &objects = context.objects;
    FreeLists(context);
    for (auto &entry : objects.textures) {
        if (entry.second)
            FreeTexture(context, *entry.second);
    }
    for (std::unique_ptr<TextureObject> &texture : objects.defaultTextures)
        FreeTexture(context, *texture);
    for (auto &entry : objects.buffers) {
        if (entry.second)
            FreeBuffer(context, *entry.second);
    }
    FreeAfterUse(context, objects.sharedPaletteUse, objects.sharedPalette.memory);
    objects.sharedPalette = Palette{};
    FreeFramebuffers(context);
}

// --- Errors

// The places that recorded an error and said so (a function's name and a line), so that each says it once.
constexpr size_t REPORTED_PLACES = 64;
const char *reportedFunctions[REPORTED_PLACES];
uint32_t reportedLines[REPORTED_PLACES];
size_t reportedCount = 0;

const char *ErrorName(GLenum error)
{
    switch (error) {
    case GL_INVALID_ENUM:
        return "GL_INVALID_ENUM";
    case GL_INVALID_VALUE:
        return "GL_INVALID_VALUE";
    case GL_INVALID_OPERATION:
        return "GL_INVALID_OPERATION";
    case GL_STACK_OVERFLOW:
        return "GL_STACK_OVERFLOW";
    case GL_STACK_UNDERFLOW:
        return "GL_STACK_UNDERFLOW";
    case GL_OUT_OF_MEMORY:
        return "GL_OUT_OF_MEMORY";
    case GL_INVALID_FRAMEBUFFER_OPERATION_EXT:
        return "GL_INVALID_FRAMEBUFFER_OPERATION";
    default:
        return "an error";
    }
}

// Says that the function at where recorded error, once per place; the function's bare name, from the compiler's
// signature ("void glSecondaryColorPointer(GLint, ...)", "... gl::(anonymous namespace)::SetArray(...)").
void ReportError(GLenum error, const std::source_location &where)
{
    for (size_t index = 0; index < reportedCount; index++) {
        if (reportedLines[index] == where.line() && reportedFunctions[index] == where.function_name())
            return;
    }
    if (reportedCount == REPORTED_PLACES)
        return;
    reportedFunctions[reportedCount] = where.function_name();
    reportedLines[reportedCount] = where.line();
    reportedCount++;
    // The signature up to its parameters, "(anonymous namespace)" left out, then the last name in it.
    char text[128];
    size_t length = 0;
    constexpr std::string_view ANONYMOUS = "(anonymous namespace)";
    for (std::string_view signature = where.function_name(); !signature.empty() && length + 1 < sizeof(text);) {
        if (signature.starts_with(ANONYMOUS)) {
            signature.remove_prefix(ANONYMOUS.size());
            continue;
        }
        if (signature.front() == '(')
            break;
        text[length++] = signature.front();
        signature.remove_prefix(1);
    }
    std::string_view qualified(text, length);
    size_t start = qualified.find_last_of(": ");
    std::string_view name = start == std::string_view::npos ? qualified : qualified.substr(start + 1);
    debug::output::Print("OpenGL: %s in %.*s (line %u); the command did nothing%s\n", ErrorName(error), static_cast<int>(name.size()), name.data(),
                         static_cast<unsigned>(where.line()), reportedCount == REPORTED_PLACES ? " (no more places reported)" : "");
}

}  // namespace

// --- The context's objects

ObjectTables::ObjectTables() : lists(std::make_unique<DisplayListState>())
{
    for (int target = 0; target < TEXTURE_TARGETS; target++) {
        defaultTextures[target] = std::make_unique<TextureObject>();
        defaultTextures[target]->target = TargetName(static_cast<TextureTarget>(target));
        proxyTextures[target] = std::make_unique<TextureObject>();
        proxyTextures[target]->target = TargetName(static_cast<TextureTarget>(target));
    }
}

ObjectTables::~ObjectTables() = default;

Context::Context()
    : framebuffers(std::make_unique<FramebufferState>()), sync(std::make_unique<SyncState>()), savedForPass(std::make_unique<State>())
{}

Context::~Context() = default;

// --- The current context and errors

Context *CurrentContext()
{
    return currentContext;
}

void RecordError(Context &context, GLenum error, std::source_location where)
{
    // Running out of memory says so itself (RecordOutOfMemory).
    if (error != GL_OUT_OF_MEMORY)
        ReportError(error, where);
    if (context.error == GL_NO_ERROR)
        context.error = error;
}

void RecordOutOfMemory()
{
    debug::output::Print("OpenGL: out of memory: the command stops with GL_OUT_OF_MEMORY\n");
    profile::Mark("OpenGL out of memory");
    if (Context *context = currentContext)
        RecordError(*context, GL_OUT_OF_MEMORY);
}

void InitializeState(State &state, int width, int height)
{
    state = State{};
    TransformState &transform = state.transform;
    glm_mat4_identity(transform.modelView.Top());
    glm_mat4_identity(transform.projection.Top());
    for (auto &stack : transform.texture)
        glm_mat4_identity(stack.Top());
    for (auto &stack : transform.program)
        glm_mat4_identity(stack.Top());
    transform.viewport[2] = width;
    transform.viewport[3] = height;
    state.scissor.box[2] = width;
    state.scissor.box[3] = height;
    // The recorded capability GL starts with on (GL_MULTISAMPLE is MultisampleState's).
    state.recordedCapabilities = RecordedCapabilityBit(GL_DITHER);
    InitializeFixedFunctionState(state.fixedFunction);
}

// --- Contexts

const char *DescribeContextResult(ContextResult result)
{
    switch (result) {
    case ContextResult::SUCCESS:
        return "made";
    case ContextResult::CONTEXT_EXISTS:
        return "there is a context already: one at a time";
    case ContextResult::NO_VIDEO_MODE:
        return "no video mode is set";
    case ContextResult::GPU_NOT_STARTED:
        return "the GPU did not start";
    case ContextResult::FRAMEBUFFER_IN_USE:
        return "the GPU already runs without the depth buffer asked for";
    case ContextResult::UNSUPPORTED_ATTRIBUTES:
        return "the framebuffer asked for is more than the hardware has";
    case ContextResult::OUT_OF_MEMORY:
        return "not enough memory";
    }
    return "unknown result";
}

Context *CreateContext(const ContextAttributes &attributes, ContextResult *result)
{
    if (theContext != nullptr)
        return Fail(ContextResult::CONTEXT_EXISTS, result);
    if (!IsSupported(attributes))
        return Fail(ContextResult::UNSUPPORTED_ATTRIBUTES, result);
    if (video::GetMode().width == 0)
        return Fail(ContextResult::NO_VIDEO_MODE, result);
    // A GPU that runs already (SDL's renderer, the title's own drawing) keeps its framebuffers. Multisampled, the depth and
    // stencil are the multisampled buffers': the GPU needs no depth-stencil buffer of its own.
    bool depthStencil = attributes.depthBits > 0 || attributes.stencilBits > 0;
    int samples = SamplesOf(attributes);
    bool ownDepthStencil = depthStencil && samples == 0;
    bool gpuRunning = gpu::GetFramebufferBytes() != 0;
    video::VideoMode originalMode = video::GetMode();
    if (!gpuRunning && !MatchVideoModeToColor(attributes))
        return Fail(ContextResult::NO_VIDEO_MODE, result);
    if (!gpuRunning && !ConfigureFramebuffers(attributes, ownDepthStencil)) {
        RestoreVideoMode(originalMode);
        return Fail(ContextResult::UNSUPPORTED_ATTRIBUTES, result);
    }
    gpu::InitializeResult started = gpu::Acquire();
    if (started != gpu::InitializeResult::SUCCESS) {
        debug::output::Print("OpenGL: the GPU did not start: %s\n", gpu::DescribeInitializeResult(started));
        RestoreVideoMode(originalMode);
        return Fail(ContextResult::GPU_NOT_STARTED, result);
    }
    if (ownDepthStencil && !gpu::IsDepthBufferEnabled()) {
        gpu::Release();
        return Fail(ContextResult::FRAMEBUFFER_IN_USE, result);
    }
    Context *context = GuardAllocations<Context *>(nullptr, [] {
        return new Context;
    });
    if (context == nullptr || !SetUpContext(*context, samples, depthStencil, DepthFormatOf(attributes), StagingBytesOf(attributes))) {
        if (context != nullptr) {
            gpu::FreeMemory(context->staging.memory);
            FreeFramebuffers(*context);
        }
        delete context;
        gpu::Release();
        RestoreVideoMode(originalMode);
        return Fail(ContextResult::OUT_OF_MEMORY, result);
    }
    theContext = context;
    gpu::SetFrameResolveStep(ResolveFrameForOverlay, context);
    if (result != nullptr)
        *result = ContextResult::SUCCESS;
    return context;
}

void DestroyContext(Context *context)
{
    if (context == nullptr || context != theContext)
        return;
    if (currentContext == context)
        currentContext = nullptr;
    gpu::SetFrameResolveStep(nullptr, nullptr);
    // The GPU may still read the staging memory and the objects.
    if (!gpu::WaitForFence(FenceUses(*context), DESTROY_TIMEOUT_MILLISECONDS))
        debug::output::Print("OpenGL: the GPU did not finish within %u ms of destroying the context\n", DESTROY_TIMEOUT_MILLISECONDS);
    FreeObjects(*context);
    gpu::FreeMemory(context->staging.memory);
    // A later context may get the same address, and with it the same state owner.
    gpu::InvalidateState();
    delete context;
    theContext = nullptr;
    gpu::Release();
}

bool MakeCurrent(Context *context)
{
    if (context != nullptr && context != theContext)
        return false;
    currentContext = context;
    return true;
}

Context *GetCurrentContext()
{
    return currentContext;
}

ContextAttributes GetAttributes(const Context *context)
{
    if (context == nullptr)
        return ContextAttributes{};
    return context->attributes;
}

// --- Swapping frames

void SwapBuffers()
{
    Context *context = currentContext;
    if (context == nullptr)
        return;
    if (context->immediate.inside) {
        RecordError(*context, GL_INVALID_OPERATION);
        return;
    }
    // The previous frame stays on screen for the swap interval's vertical blanks (counted wrap-safe).
    profile::BeginWait("swap");
    uint32_t showUntil = context->lastSwapVerticalBlank + static_cast<uint32_t>(context->swapInterval);
    while (context->swapInterval > 0 && static_cast<int32_t>(gpu::GetVerticalBlankCount() - showUntil) < 0)
        gpu::WaitForVerticalBlank();
    // The multisampled buffers go into the back buffer first, unless an overlay had them put there before it drew.
    if (!context->frameResolved)
        ResolveMultisampleBuffers(*context);
    context->frameResolved = false;
    // One fence a frame tells the objects drawn with when the GPU is done with them.
    static_cast<void>(FenceUses(*context));
    // Every back buffer holds a frame waiting for its vertical blank: the thread sleeps until the next blank shows one and
    // frees a buffer, so other threads get the time a GPU-bound frame waits (a yield gave it only to threads of the same
    // priority, and the clock was read at each turn).
    auto deadline = std::chrono::steady_clock::now() + SWAP_TIMEOUT;
    while (!gpu::detail::FinishEngineFrame()) {
        if (std::chrono::steady_clock::now() > deadline) {
            debug::output::Print("OpenGL: no back buffer came free within 2 s; the frame is dropped\n");
            break;
        }
        gpu::WaitForVerticalBlank();
    }
    context->lastSwapVerticalBlank = gpu::GetVerticalBlankCount();
    FollowBackBuffer(*context);
    profile::EndWait("swap");
    RecordFrameForProfile(*context);
    profile::EndFrame();
    FinishCapturedFrame(*context);
    NoteWhatIfSwap(*context);
    if (context->modeFramebufferHeld)
        context->modeFramebufferHeld = !video::ReleaseFramebuffer();
    // FinishFrame targets the next back buffer, which sets the depth buffer's control word again: the context's goes
    // with its next draw, after its own render target (the multisampled buffers or a framebuffer object).
    context->MarkDirty(Dirty::SURFACE);
    context->MarkDirty(Dirty::VIEWPORT);
}

bool SetSwapInterval(int interval)
{
    Context *context = currentContext;
    if (context == nullptr || interval < -1)
        return false;
    context->swapInterval = interval < 0 ? 1 : interval;
    return true;
}

// The culling is sent with the stencil state (emit/fixed_function.cpp, WriteStencil), so that group is sent again.
bool SetWhatIf(uint32_t mask, uint32_t site)
{
    if (currentContext == nullptr)
        return false;
    profile::RequestWhatIf(mask, site);
    return true;
}

uint32_t GetWhatIf()
{
    return currentContext != nullptr ? profile::WhatIfMask() : 0;
}

bool SetVertexCacheSize(uint32_t entries)
{
    if (currentContext == nullptr || entries < 1 || entries > PROFILE_VERTEX_CACHE_MAX)
        return false;
    currentContext->vertexCacheSize = entries;
    return true;
}

uint32_t GetVertexCacheSize()
{
    return currentContext != nullptr ? currentContext->vertexCacheSize : 0;
}

bool SetDepthCullingEnabled(bool enabled)
{
    Context *context = currentContext;
    if (context == nullptr)
        return false;
    context->depthCulling = enabled;
    context->MarkDirty(Dirty::STENCIL);
    return true;
}

uint64_t GetDrawCount()
{
    Context *context = currentContext;
    return context != nullptr ? context->drawCount : 0;
}

StagingStatistics GetStagingStatistics()
{
    Context *context = currentContext;
    if (context == nullptr)
        return StagingStatistics{0, 0};
    return StagingStatistics{context->staging.waits, context->staging.waitCycles};
}

int GetSwapInterval()
{
    Context *context = currentContext;
    return context != nullptr ? context->swapInterval : 0;
}

}  // namespace xodk::graphics::gl
