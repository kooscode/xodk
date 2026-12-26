// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The viewport and the window clip worked out from the render target, with no GPU state: SetViewport
// (framebuffers.cpp) sends the transform, and the video player's picture renderer (media/video/picture_renderer.cpp)
// the window clip. tests/gpu_viewport_host checks both on the build machine.

#pragma once

#include <cstdint>

namespace xodk::graphics::gpu {

// The size the viewport is cut to: the render target set last, or the screen's before one is set (SetDefaultRenderState
// sets the first viewport before TargetBackBuffer sets the first target). A texture target larger than the screen
// (DrawFrameToTexture at 1280 x 720 on a 640 x 480 screen) takes a viewport larger than the screen.
struct ViewportLimit {
    uint32_t width = 0;
    uint32_t height = 0;
};

[[nodiscard]] constexpr ViewportLimit LimitForTarget(uint32_t targetWidth, uint32_t targetHeight, uint32_t screenWidth, uint32_t screenHeight)
{
    if (targetWidth == 0 || targetHeight == 0)
        return ViewportLimit{screenWidth, screenHeight};
    return ViewportLimit{targetWidth, targetHeight};
}

// The viewport transform's values: the centre and half size in pixels (half height negative, as clip space's Y points
// up), and the depth offset and scale and range in the depth buffer's units.
struct ViewportTransform {
    float centerX = 0.0f;
    float centerY = 0.0f;
    float halfWidth = 0.0f;
    float halfHeight = 0.0f;
    float depthOffset = 0.0f;
    float depthScale = 0.0f;
    float depthNear = 0.0f;
    float depthFar = 0.0f;
};

// Pixels x to x + width, y to y + height, cut to limit, and depth zNear to zFar (0 to 1) times depthRange (the depth
// buffer's largest value). Clip space maps to pixel centres: the NV2A samples pixels 0.53125 in from their corner.
[[nodiscard]] constexpr ViewportTransform TransformForViewport(int x, int y, int width, int height, float zNear, float zFar, ViewportLimit limit,
                                                               float depthRange)
{
    constexpr float PIXEL_CENTER_OFFSET = 0.53125f;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x + width > static_cast<int>(limit.width))
        width = static_cast<int>(limit.width) - x;
    if (y + height > static_cast<int>(limit.height))
        height = static_cast<int>(limit.height) - y;
    const float left = PIXEL_CENTER_OFFSET + static_cast<float>(x);
    const float top = PIXEL_CENTER_OFFSET + static_cast<float>(y);
    ViewportTransform transform;
    transform.halfWidth = 0.5f * static_cast<float>(width);
    transform.halfHeight = -0.5f * static_cast<float>(height);
    transform.centerX = left + transform.halfWidth;
    transform.centerY = top - transform.halfHeight;
    transform.depthOffset = zNear * depthRange;
    transform.depthScale = (zFar - zNear) * depthRange;
    transform.depthNear = zNear * depthRange;
    transform.depthFar = zFar * depthRange;
    return transform;
}

// NV097_SET_WINDOW_CLIP_HORIZONTAL's and VERTICAL's words for a window clip over a whole target, the type left
// inclusive (0): the maximum in the high half is the last pixel, not one past it.
struct WindowClipWords {
    uint32_t horizontal = 0;
    uint32_t vertical = 0;
};

[[nodiscard]] constexpr WindowClipWords WindowClipForTarget(uint32_t targetWidth, uint32_t targetHeight)
{
    return WindowClipWords{(targetWidth - 1) << 16, (targetHeight - 1) << 16};
}

}  // namespace xodk::graphics::gpu
