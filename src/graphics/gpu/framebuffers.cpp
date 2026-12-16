// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2007 Guillaume Lamonoca
// SPDX-FileCopyrightText: 2017 espes
// SPDX-FileCopyrightText: 2017-2020 Jannik Vogel
// SPDX-FileCopyrightText: 2018-2022 Stefan Schmidt
// SPDX-FileCopyrightText: 2019 Lucas Jansson
// SPDX-FileCopyrightText: 2021-2025 Erik Abair
// SPDX-FileCopyrightText: 2026 XODK contributors

// The framebuffers: one to three colour buffers (one on screen, the others drawn into in turn), a depth-stencil buffer
// (or none), and optional extra colour buffers. A render target is set with the surface methods: the colour and depth DMA
// objects cover all memory, and the surface offsets are the buffers' physical addresses, so switching targets is a few
// methods in order with the drawing. A finished frame is queued with a software method and shown by the interrupt at the
// next vertical blank; the GPU's flip counters stall the drawing of the next frame until its buffer has left the
// screen.

#include "graphics/gpu/driver.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <xodk/graphics/video.hpp>
#include <xodk/debug/screen.hpp>

namespace xodk::graphics::gpu {

namespace {

// The largest surface side and pitch the surface methods take.
constexpr uint32_t MAXIMUM_SURFACE_SIDE = 4096;
constexpr uint32_t MAXIMUM_PITCH = 0xFFFF;
constexpr uint32_t SURFACE_ALIGNMENT = 64;

// Words SetRenderTarget writes.
constexpr size_t RENDER_TARGET_WORDS = 16;

// The CRTC registers that hold the scan-out pitch in 8-byte units: bits 0-7 in CR13, bits 8-10 in CR19's bits 5-7, bit
// 11 in CR25's bit 5. CR1F unlocks the extended ones.
constexpr uint8_t CRTC_PITCH_LOW = 0x13;
constexpr uint8_t CRTC_PITCH_MIDDLE = 0x19;
constexpr uint8_t CRTC_PITCH_HIGH = 0x25;
constexpr uint8_t CRTC_LOCK = 0x1F;
constexpr uint8_t CRTC_UNLOCK_VALUE = 0x57;
constexpr uint8_t CRTC_PITCH_MIDDLE_BITS = 0xE0;
constexpr uint8_t CRTC_PITCH_HIGH_BIT = 0x20;

bool IsPowerOfTwo(uint32_t value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

uint32_t Log2(uint32_t value)
{
    return static_cast<uint32_t>(31 - __builtin_clz(value));
}

bool IsValidPitch(uint32_t pitch)
{
    return pitch != 0 && pitch <= MAXIMUM_PITCH && (pitch % SURFACE_ALIGNMENT) == 0;
}

uint32_t AntialiasingField(Antialiasing antialiasing)
{
    switch (antialiasing) {
    case Antialiasing::TWO_SAMPLES:
        return NV097_SET_SURFACE_FORMAT_ANTI_ALIASING_CENTER_CORNER_2;
    case Antialiasing::FOUR_SAMPLES:
        return NV097_SET_SURFACE_FORMAT_ANTI_ALIASING_SQUARE_OFFSET_4;
    case Antialiasing::NONE:
        break;
    }
    return NV097_SET_SURFACE_FORMAT_ANTI_ALIASING_CENTER_1;
}

uint32_t DepthBytesPerPixel(uint32_t format)
{
    return format == NV097_SET_SURFACE_FORMAT_ZETA_Z16 ? 2 : 4;
}

// The pitch a swizzled surface is given: its rows have none, but the GPU takes multiples of 64 only, as for textures.
uint32_t SwizzledPitch(uint32_t width, uint32_t bytesPerPixel)
{
    return std::max(width * bytesPerPixel, SURFACE_ALIGNMENT);
}

// The packed horizontal or vertical extent of a clear rectangle: last in bits 16-31, first in bits 0-15.
uint32_t ClearExtent(int first, int count)
{
    return (static_cast<uint32_t>(first + count - 1) << 16) | static_cast<uint32_t>(first);
}

// An A8R8G8B8 colour in the framebuffers' colour format.
uint32_t ColorInSurfaceFormat(uint32_t color)
{
    switch (driver.colorFormat) {
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5:
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_O1R5G5B5:
        return ((color >> 16) & 0x8000) | ((color >> 7) & 0x7C00) | ((color >> 5) & 0x03E0) | ((color >> 3) & 0x001F);
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5:
        return ((color >> 8) & 0xF800) | ((color >> 5) & 0x07E0) | ((color >> 3) & 0x001F);
    default:
        // A8R8G8B8 and the X8R8G8B8 formats.
        return color;
    }
}

uint32_t FloatBits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// A CRTC register; the vertical blank's DPC restores the index it finds, so these may be interrupted.
uint8_t ReadCrtc(uint8_t index)
{
    Register8(NV_PRMCIO_CRX__COLOR) = index;
    return Register8(NV_PRMCIO_CR__COLOR);
}

void WriteCrtc(uint8_t index, uint8_t value)
{
    Register8(NV_PRMCIO_CRX__COLOR) = index;
    Register8(NV_PRMCIO_CR__COLOR) = value;
}

}  // namespace

uint32_t GetScanoutPitch()
{
    WriteCrtc(CRTC_LOCK, CRTC_UNLOCK_VALUE);
    uint32_t units = ReadCrtc(CRTC_PITCH_LOW);
    units |= static_cast<uint32_t>(ReadCrtc(CRTC_PITCH_MIDDLE) & CRTC_PITCH_MIDDLE_BITS) << 3;
    units |= static_cast<uint32_t>(ReadCrtc(CRTC_PITCH_HIGH) & CRTC_PITCH_HIGH_BIT) << 6;
    return units * 8;
}

void SetScanoutPitch(uint32_t bytes)
{
    uint32_t units = bytes / 8;
    WriteCrtc(CRTC_LOCK, CRTC_UNLOCK_VALUE);
    WriteCrtc(CRTC_PITCH_LOW, static_cast<uint8_t>(units));
    uint8_t middle = ReadCrtc(CRTC_PITCH_MIDDLE) & static_cast<uint8_t>(~CRTC_PITCH_MIDDLE_BITS);
    WriteCrtc(CRTC_PITCH_MIDDLE, static_cast<uint8_t>(middle | ((units >> 3) & CRTC_PITCH_MIDDLE_BITS)));
    uint8_t high = ReadCrtc(CRTC_PITCH_HIGH) & static_cast<uint8_t>(~CRTC_PITCH_HIGH_BIT);
    WriteCrtc(CRTC_PITCH_HIGH, static_cast<uint8_t>(high | ((units >> 6) & CRTC_PITCH_HIGH_BIT)));
}

uint32_t ColorBytesPerPixel(uint32_t colorFormat)
{
    switch (colorFormat) {
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5:
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_O1R5G5B5:
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5:
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_G8B8:
        return 2;
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_B8:
        return 1;
    default:
        return 4;
    }
}

uint32_t SamplesAcross(Antialiasing antialiasing)
{
    return antialiasing == Antialiasing::NONE ? 1 : 2;
}

uint32_t SamplesDown(Antialiasing antialiasing)
{
    return antialiasing == Antialiasing::FOUR_SAMPLES ? 2 : 1;
}

bool SetRenderTarget(const RenderTarget &target)
{
    if (target.color == nullptr || target.width == 0 || target.height == 0 || target.width > MAXIMUM_SURFACE_SIDE
        || target.height > MAXIMUM_SURFACE_SIDE)
        return false;
    if (target.swizzled && (!IsPowerOfTwo(target.width) || !IsPowerOfTwo(target.height) || target.antialiasing != Antialiasing::NONE))
        return false;
    uint32_t colorAddress = gpu::PhysicalAddressOf(target.color);
    if ((colorAddress % SURFACE_ALIGNMENT) != 0)
        return false;
    // A line of samples: a multisampled target's lines hold 2 samples a pixel, while its clip stays in pixels
    // (nxdk_pgraph_tests' antialiasing tests).
    uint32_t colorBytes = ColorBytesPerPixel(target.colorFormat);
    uint32_t lineSamples = target.width * SamplesAcross(target.antialiasing);
    uint32_t colorPitch = target.colorPitch;
    if (target.swizzled)
        colorPitch = SwizzledPitch(target.width, colorBytes);
    else if (!IsValidPitch(colorPitch) || colorPitch < lineSamples * colorBytes)
        return false;

    // The depth-stencil buffer: the target's, the GPU's own when there is one and a linear target without multisampling
    // fits in it, or none (the colour buffer stands in, and the depth and stencil tests must be off).
    uint32_t depthAddress = colorAddress;
    uint32_t depthPitch = colorPitch;
    uint32_t depthFormat = target.depthFormat;
    bool hasDepthStencil = true;
    bool fitsOwnBuffer = !target.swizzled && target.antialiasing == Antialiasing::NONE && target.width <= driver.width && target.height <= driver.height;
    if (target.depthStencil != nullptr) {
        depthAddress = gpu::PhysicalAddressOf(target.depthStencil);
        depthPitch = target.depthPitch;
        if (target.swizzled)
            depthPitch = SwizzledPitch(target.width, DepthBytesPerPixel(depthFormat));
        bool validPitch = target.swizzled || (IsValidPitch(depthPitch) && depthPitch >= lineSamples * DepthBytesPerPixel(depthFormat));
        if ((depthAddress % SURFACE_ALIGNMENT) != 0 || !validPitch)
            return false;
    } else if (driver.depthStencil != 0 && fitsOwnBuffer) {
        depthAddress = driver.depthStencil & PHYSICAL_ADDRESS_MASK;
        depthPitch = driver.depthStencilPitch;
        depthFormat = driver.depthFormat;
    } else {
        hasDepthStencil = false;
        // The colour buffer in the depth buffer's place, as the depth format of its pixel size.
        depthFormat = colorBytes == 2 ? NV097_SET_SURFACE_FORMAT_ZETA_Z16 : NV097_SET_SURFACE_FORMAT_ZETA_Z24S8;
    }
    // Swizzled colour and depth pixels are the same size (nxdk_pgraph_tests' render-to-surface helper requires it of
    // swizzled pairs).
    if (target.swizzled && colorBytes != DepthBytesPerPixel(depthFormat))
        return false;

    uint32_t format = target.colorFormat | (depthFormat << 4) | (AntialiasingField(target.antialiasing) << 12);
    if (target.swizzled)
        format |= (NV097_SET_SURFACE_FORMAT_TYPE_SWIZZLE << 8) | (Log2(target.width) << 16) | (Log2(target.height) << 24);
    else
        format |= NV097_SET_SURFACE_FORMAT_TYPE_PITCH << 8;

    PushBuffer push = Reserve(RENDER_TARGET_WORDS);
    push.Method(NV097_SET_CONTEXT_DMA_COLOR, {COLOR_TARGET_HANDLE, DEPTH_TARGET_HANDLE})
        .Method(NV097_SET_SURFACE_PITCH, {(depthPitch << 16) | colorPitch, colorAddress, depthAddress})
        .Method(NV097_SET_SURFACE_CLIP_HORIZONTAL, {target.width << 16, target.height << 16})
        // CONTROL0 as every render target change leaves it: stencil writes, W depth and perspective-correct texturing on,
        // YCbCr conversion off.
        .SetControl0(true, false, true, true, false)
        .Method(NV097_SET_SURFACE_FORMAT, format);
    EndPush(push);
    driver.targetHasDepthStencil = hasDepthStencil;
    driver.targetWidth = target.width;
    driver.targetHeight = target.height;
    return true;
}

RenderTarget GetBackBufferTarget()
{
    RenderTarget target;
    target.color = reinterpret_cast<void *>(driver.framebuffers[driver.backIndex]);
    // Null when the GPU has no depth-stencil buffer.
    target.depthStencil = reinterpret_cast<void *>(driver.depthStencil);
    target.colorFormat = driver.colorFormat;
    target.depthFormat = driver.depthFormat;
    target.width = driver.width;
    target.height = driver.height;
    target.colorPitch = driver.pitch;
    target.depthPitch = driver.depthStencilPitch;
    return target;
}

uint32_t GetFramebufferWidth()
{
    return driver.width;
}

uint32_t GetFramebufferHeight()
{
    return driver.height;
}

uint32_t GetFramebufferPitch()
{
    return driver.pitch;
}

uint32_t *GetBackBuffer()
{
    return static_cast<uint32_t *>(LinearViewOf(reinterpret_cast<void *>(driver.framebuffers[driver.backIndex])));
}

// The buffer the CRTC scans out now: the flips go through PCRTC_START, so it is looked up there.
uint32_t *GetFrontBuffer()
{
    if (!driver.running)
        return nullptr;
    uint32_t scanout = Register32(PCRTC_START) & PHYSICAL_ADDRESS_MASK;
    for (uint32_t framebuffer : driver.framebuffers) {
        if (framebuffer != 0 && (framebuffer & PHYSICAL_ADDRESS_MASK) == scanout)
            return static_cast<uint32_t *>(LinearViewOf(reinterpret_cast<void *>(framebuffer)));
    }
    return nullptr;
}

uint32_t *GetExtraBuffer(int index)
{
    if (index < 0 || index >= driver.extraBufferCount)
        return nullptr;
    return static_cast<uint32_t *>(LinearViewOf(reinterpret_cast<void *>(driver.extraBuffers[index])));
}

void TargetBackBuffer()
{
    if (!SetRenderTarget(GetBackBufferTarget()))
        debug::screen::Print("GPU: the back buffer is not a valid render target\n");
}

void TargetExtraBuffer(int index)
{
    if (index < 0 || index >= driver.extraBufferCount) {
        debug::screen::Print("GPU: there is no extra buffer %d\n", index);
        return;
    }
    RenderTarget target = GetBackBufferTarget();
    target.color = reinterpret_cast<void *>(driver.extraBuffers[index]);
    if (!SetRenderTarget(target))
        debug::screen::Print("GPU: extra buffer %d is not a valid render target\n", index);
}

// The viewport transform maps clip space to pixel centres (the 0.53125 offset) and depth to the depth buffer's range,
// within the render target set last: a texture target larger than the screen takes a viewport larger than the screen.
void SetViewport(int x, int y, int width, int height, float zNear, float zFar)
{
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x + width > static_cast<int>(driver.targetWidth))
        width = static_cast<int>(driver.targetWidth) - x;
    if (y + height > static_cast<int>(driver.targetHeight))
        height = static_cast<int>(driver.targetHeight) - y;
    float left = 0.53125f + static_cast<float>(x);
    float top = 0.53125f + static_cast<float>(y);
    float halfWidth = 0.5f * static_cast<float>(width);
    float halfHeight = -0.5f * static_cast<float>(height);
    PushBuffer push = BeginPush();
    push.MethodFloats(NV20_TCL_PRIMITIVE_3D_VIEWPORT_OX, {left + halfWidth, top - halfHeight, zNear * driver.depthScale, 0.0f})
        .MethodFloats(NV20_TCL_PRIMITIVE_3D_VIEWPORT_PX_DIV2, {halfWidth, halfHeight, (zFar - zNear) * driver.depthScale, 0.0f})
        .Method(NV20_TCL_PRIMITIVE_3D_DEPTH_RANGE_NEAR, {FloatBits(zNear * driver.depthScale), FloatBits(zFar * driver.depthScale)});
    EndPush(push);
}

void Fill(int x, int y, int width, int height, uint32_t color)
{
    PushBuffer push = BeginPush();
    push.Method(NV20_TCL_PRIMITIVE_3D_CLEAR_VALUE_HORIZ, {ClearExtent(x, width), ClearExtent(y, height)})
        .Method(NV20_TCL_PRIMITIVE_3D_CLEAR_VALUE_DEPTH, {0, ColorInSurfaceFormat(color), 0xF0});
    EndPush(push);
}

// The farthest depth and stencil 0 (the clear the depth compression expects); Z16 has no stencil. Nothing when the
// target has no depth-stencil buffer, whose place the colour buffer takes.
void ClearDepthStencil(int x, int y, int width, int height)
{
    if (!driver.targetHasDepthStencil)
        return;
    bool depthOnly = driver.depthFormat == NV097_SET_SURFACE_FORMAT_ZETA_Z16;
    uint32_t value = depthOnly ? 0x0000FFFF : 0xFFFFFF00;
    uint32_t planes = depthOnly ? NV097_CLEAR_SURFACE_Z : NV097_CLEAR_SURFACE_Z | NV097_CLEAR_SURFACE_STENCIL;
    PushBuffer push = BeginPush();
    push.Method(NV20_TCL_PRIMITIVE_3D_CLEAR_VALUE_HORIZ, {ClearExtent(x, width), ClearExtent(y, height)})
        .Method(NV20_TCL_PRIMITIVE_3D_CLEAR_VALUE_DEPTH, {value, 0, planes});
    EndPush(push);
}

void FillDepthStencil(uint32_t depthFormat, uint32_t depth, uint8_t stencil, uint32_t left, uint32_t top, uint32_t width, uint32_t height)
{
    if (!driver.targetHasDepthStencil)
        return;
    uint32_t value = 0;
    if (depthFormat == NV097_SET_SURFACE_FORMAT_ZETA_Z16) {
        value = depth & 0xFFFF;
    } else {
        assert(depthFormat == NV097_SET_SURFACE_FORMAT_ZETA_Z24S8);
        value = ((depth & 0x00FFFFFF) << 8) | stencil;
    }
    PushBuffer push = BeginPush();
    push.Method(NV097_SET_CLEAR_RECT_HORIZONTAL, ((left + width - 1) << 16) | (left & 0xFFFF))
        .Method(NV097_SET_CLEAR_RECT_VERTICAL, ((top + height - 1) << 16) | (top & 0xFFFF))
        .Method(NV097_SET_ZSTENCIL_CLEAR_VALUE, value)
        .Method(NV097_CLEAR_SURFACE, NV097_CLEAR_SURFACE_Z | NV097_CLEAR_SURFACE_STENCIL);
    EndPush(push);
}

// With two or three buffers, the frame is queued by a software method once the GPU has drawn it, and the next back
// buffer is targeted at once: the GPU switches to it in order, after the queued frame's methods, and its flip stall holds
// the next frame's drawing until that buffer is off screen. With three buffers at most one frame waits for a vertical
// blank, so the next back buffer is never the one on screen: with two waiting, the flip stall let the GPU draw into the
// buffer on screen (a 1.6, a title drawing faster than the display: its frames blinked, and the CPU's writes after
// WaitForIdle went to the screen). With two buffers one frame waits, and the flip stall holds the next one. With one
// buffer the frame is already on screen: FinishFrame waits for the next vertical blank.
bool FinishFrame()
{
    uint32_t waitingAtMost = driver.framebufferCount > 2 ? static_cast<uint32_t>(driver.framebufferCount - 2) : 1;
    if (driver.framebufferCount > 1 && driver.framesFinished - driver.framesShown >= waitingAtMost)
        return false;
    // The frame's fence: memory freed with FreeMemoryAfter during the frame is reused once the GPU has drawn it.
    static_cast<void>(InsertFence());
    CollectFreedMemory();
    if (driver.framebufferCount == 1) {
        // The title draws into the buffer on screen, so a kept picture gives way at the first frame.
        if (driver.keepingPicture)
            ShowFrontBuffer();
        WaitForVerticalBlank();
        return true;
    }
    PushBuffer push = BeginPush();
    push.Method(NV097_FLIP_INCREMENT_WRITE, 0)
        .Method(NV097_NO_OPERATION, 0)
        .Method(NV097_WAIT_FOR_IDLE, 0)
        .Method(NV20_TCL_PRIMITIVE_3D_PARAMETER_A, static_cast<uint32_t>(driver.backIndex))
        .Method(NV20_TCL_PRIMITIVE_3D_FIRE_INTERRUPT, SOFTWARE_FRAME_FINISHED)
        .Method(NV097_FLIP_STALL, 0);
    EndPush(push);
    driver.framesFinished = driver.framesFinished + 1;
    driver.backIndex = (driver.backIndex + 1) % driver.framebufferCount;
    TargetBackBuffer();
    return true;
}

void ShowFrontBuffer()
{
    driver.keepingPicture = false;
    SetScanoutPitch(driver.pitch);
    Register32(PCRTC_START) = driver.framebuffers[driver.frontIndex] & PHYSICAL_ADDRESS_MASK;
    driver.showingOtherScreen = false;
}

void ShowDebugScreen()
{
    uint8_t *screen = video::GetFramebuffer();
    // Released by an OpenGL context and not to be made here (a DPC): the GPU's frames stay on the display.
    if (screen == nullptr)
        return;
    driver.keepingPicture = false;
    SetScanoutPitch(driver.savedScanoutPitch);
    Register32(PCRTC_START) = reinterpret_cast<uintptr_t>(screen) & 0x0FFFFFFF;
    driver.showingOtherScreen = true;
}

void ShowDepthBuffer()
{
    if (driver.depthStencil == 0)
        return;
    driver.keepingPicture = false;
    SetScanoutPitch(driver.depthStencilPitch);
    Register32(PCRTC_START) = driver.depthStencil & 0x0FFFFFFF;
    driver.showingOtherScreen = true;
}

void KeepPictureUntilNextFrame()
{
    // Initialize keeps the picture on screen by itself.
    if (!driver.running)
        return;
    driver.keptPicturePitch = GetScanoutPitch();
    // The vertical blank stops flipping first, then learns that the next queued frame ends the kept picture.
    driver.showingOtherScreen = true;
    driver.keepingPicture = true;
}

uint32_t WaitForVerticalBlank()
{
    NtWaitForSingleObject(driver.verticalBlankEvent, FALSE, nullptr);
    return driver.verticalBlankCount;
}

uint32_t GetVerticalBlankCount()
{
    return driver.verticalBlankCount;
}

}  // namespace xodk::graphics::gpu
