// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profiler's pictures of a frame's draws (draw_picture.h).

#include "engines/opengl/statistics/draw_picture.h"

#include "engines/opengl/state/state.h"
#include <algorithm>
#include <xodk/graphics/gpu.hpp>
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

// A picture's width: the render target's, divided by a whole number to about this.
constexpr uint32_t PICTURE_WIDTH = 160;
// How long the GPU may take to finish the draw before the picture is left out.
constexpr uint32_t IDLE_TIMEOUT_MILLISECONDS = 1000;

// A pixel's offset in a swizzled surface of power-of-two sides: its coordinates' bits interleaved, x's lowest first
// (gpu/swizzle.hpp), while both sides still have bits.
uint32_t SwizzledOffset(uint32_t x, uint32_t y, uint32_t width, uint32_t height)
{
    uint32_t offset = 0;
    uint32_t bit = 0;
    for (uint32_t mask = 1; mask < width || mask < height; mask <<= 1) {
        if (mask < width) {
            offset |= ((x & mask) != 0 ? 1u : 0u) << bit;
            bit++;
        }
        if (mask < height) {
            offset |= ((y & mask) != 0 ? 1u : 0u) << bit;
            bit++;
        }
    }
    return offset;
}

// A pixel of the target's colour format as RGB565.
uint16_t ToRgb565(uint32_t pixel, uint32_t colorFormat)
{
    switch (colorFormat) {
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5:
        return static_cast<uint16_t>(pixel);
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5:
    case NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_O1R5G5B5:
        // Red and green move up a bit; green's lowest bit copies its highest.
        return static_cast<uint16_t>(((pixel & 0x7C00) << 1) | ((pixel & 0x03E0) << 1) | ((pixel & 0x0200) >> 4) | (pixel & 0x001F));
    default:
        return static_cast<uint16_t>(((pixel >> 8) & 0xF800) | ((pixel >> 5) & 0x07E0) | ((pixel >> 3) & 0x001F));
    }
}

// A depth as a grey RGB565 pixel, near black and far white: a target without a colour buffer (a shadow map) has its
// depth buffer in the colour buffer's place, Z24S8 (depth in the top 24 bits) or Z16.
uint16_t DepthToRgb565(uint32_t pixel, bool sixteen)
{
    uint32_t grey = sixteen ? (pixel >> 8) & 0xFF : (pixel >> 24) & 0xFF;
    return static_cast<uint16_t>(((grey >> 3) << 11) | ((grey >> 2) << 5) | (grey >> 3));
}

bool IsSixteenBits(uint32_t colorFormat)
{
    return colorFormat == NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5 || colorFormat == NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_Z1R5G5B5
           || colorFormat == NV097_SET_SURFACE_FORMAT_COLOR_LE_X1R5G5B5_O1R5G5B5;
}

}  // namespace

void TakeDrawPicture(Context &context, uint32_t drawEvent)
{
    if (!profile::CapturesPictures() || drawEvent == profile::NO_EVENT)
        return;
    gpu::RenderTarget target = gpu::GetRenderTarget();
    if (target.color == nullptr || target.width == 0 || target.height == 0)
        return;
    // The draw finishes before its pixels are read.
    gpu::PushBuffer push = gpu::Reserve(2);
    push.WaitForIdle();
    gpu::EndPush(push);
    if (!gpu::WaitForFence(gpu::InsertFence(), IDLE_TIMEOUT_MILLISECONDS))
        return;
    uint32_t step = std::max<uint32_t>(1, (target.width + PICTURE_WIDTH - 1) / PICTURE_WIDTH);
    uint32_t width = target.width / step;
    uint32_t height = target.height / step;
    uint32_t offset = 0;
    uint16_t *picture = profile::NextPicture(width, height, &offset);
    if (picture == nullptr)
        return;
    const auto *memory = static_cast<const uint8_t *>(gpu::GetCpuView(target.color));
    bool sixteen = IsSixteenBits(target.colorFormat);
    bool depthOnly = context.surface.colorStandIn;
    uint32_t bytes = sixteen ? 2 : 4;
    // A multisampled target's lines hold 2 samples a pixel, and 4 samples take 2 lines: the first sample is read.
    uint32_t across = target.antialiasing == gpu::Antialiasing::NONE ? 1 : 2;
    uint32_t down = target.antialiasing == gpu::Antialiasing::FOUR_SAMPLES ? 2 : 1;
    for (uint32_t row = 0; row < height; row++) {
        uint32_t y = row * step;
        for (uint32_t column = 0; column < width; column++) {
            uint32_t x = column * step;
            size_t at = target.swizzled ? static_cast<size_t>(SwizzledOffset(x, y, target.width, target.height)) * bytes
                                            : static_cast<size_t>(y) * down * target.colorPitch + static_cast<size_t>(x) * across * bytes;
            uint32_t pixel = sixteen ? *reinterpret_cast<const volatile uint16_t *>(memory + at)
                                     : *reinterpret_cast<const volatile uint32_t *>(memory + at);
            picture[static_cast<size_t>(row) * width + column] = depthOnly ? DepthToRgb565(pixel, sixteen) : ToRgb565(pixel, target.colorFormat);
        }
    }
    // A framebuffer object's first line is GL's bottom row (state.h, Surface::bottomUp).
    profile::RecordDrawPicture(drawEvent, offset, !context.surface.bottomUp);
}

}  // namespace xodk::graphics::gl
