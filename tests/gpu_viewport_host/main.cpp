// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The viewport SetViewport sends and the window clip the video player's picture renderer sends (src/graphics/gpu/
// viewport.h), on the build machine: the transform at the screen's size as it always was, a texture target larger than
// the screen taking the whole target (DrawFrameToTexture at 1280 x 720 on a 640 x 480 screen drew only the top left
// 640 x 480 of it, 614,400 pixels short), a smaller target, cuts at the edges, the screen's size before any target is
// set, and the window clip's words. Each check prints "gpu_viewport_host: PASS name" or "gpu_viewport_host: FAIL name:
// why"; the exit status is the number of failures.

#include "graphics/gpu/viewport.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace gpu = xodk::graphics::gpu;

namespace {

int failures = 0;

void Check(bool passed, const char *name, const char *detail)
{
    if (passed) {
        std::printf("gpu_viewport_host: PASS %s (%s)\n", name, detail);
        return;
    }
    failures++;
    std::printf("gpu_viewport_host: FAIL %s: %s\n", name, detail);
}

constexpr uint32_t SCREEN_WIDTH = 640;
constexpr uint32_t SCREEN_HEIGHT = 480;
// A 24-bit depth buffer's largest value.
constexpr float DEPTH_RANGE = 16777215.0f;

// The pixels a quad over all of clip space covers: those whose centres (0.53125 in from their corner, as the NV2A
// samples) fall inside the viewport, and inside the window clip (inclusive maximum, minimum 0) and the target.
uint64_t CoveredPixels(const gpu::ViewportTransform &transform, const gpu::WindowClipWords &clip, uint32_t targetWidth, uint32_t targetHeight)
{
    const float left = transform.centerX - transform.halfWidth;
    const float right = transform.centerX + transform.halfWidth;
    const float top = transform.centerY + transform.halfHeight;
    const float bottom = transform.centerY - transform.halfHeight;
    const uint32_t clipRight = std::min(clip.horizontal >> 16, targetWidth - 1);
    const uint32_t clipBottom = std::min(clip.vertical >> 16, targetHeight - 1);
    uint64_t covered = 0;
    for (uint32_t y = 0; y <= clipBottom; y++) {
        const float centerY = static_cast<float>(y) + 0.53125f;
        if (centerY < top || centerY >= bottom)
            continue;
        for (uint32_t x = 0; x <= clipRight; x++) {
            const float centerX = static_cast<float>(x) + 0.53125f;
            if (centerX >= left && centerX < right)
                covered++;
        }
    }
    return covered;
}

// The viewport over the whole screen with no target set, as SetDefaultRenderState sends it at start-up: the same values
// as before targets were taken into account.
void TestScreenViewport()
{
    const gpu::ViewportLimit limit = gpu::LimitForTarget(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
    const gpu::ViewportTransform transform = gpu::TransformForViewport(0, 0, 640, 480, 0.0f, 1.0f, limit, DEPTH_RANGE);
    const bool same = transform.centerX == 320.53125f && transform.centerY == 240.53125f && transform.halfWidth == 320.0f
                      && transform.halfHeight == -240.0f && transform.depthOffset == 0.0f && transform.depthScale == DEPTH_RANGE
                      && transform.depthNear == 0.0f && transform.depthFar == DEPTH_RANGE;
    char detail[160];
    std::snprintf(detail, sizeof(detail), "centre (%g, %g), half size (%g, %g), depth %g + %g", static_cast<double>(transform.centerX),
                  static_cast<double>(transform.centerY), static_cast<double>(transform.halfWidth), static_cast<double>(transform.halfHeight),
                  static_cast<double>(transform.depthOffset), static_cast<double>(transform.depthScale));
    Check(same, "screen viewport with no target", detail);
}

// A 1280 x 720 texture target on a 640 x 480 screen: the viewport covers the whole target, and with the window clip
// over it, every one of its 921,600 pixels is drawn.
void TestLargerTarget()
{
    constexpr uint32_t WIDTH = 1280;
    constexpr uint32_t HEIGHT = 720;
    const gpu::ViewportLimit limit = gpu::LimitForTarget(WIDTH, HEIGHT, SCREEN_WIDTH, SCREEN_HEIGHT);
    const gpu::ViewportTransform transform = gpu::TransformForViewport(0, 0, WIDTH, HEIGHT, 0.0f, 1.0f, limit, DEPTH_RANGE);
    char detail[160];
    std::snprintf(detail, sizeof(detail), "limit %u x %u, half size (%g, %g)", limit.width, limit.height, static_cast<double>(transform.halfWidth),
                  static_cast<double>(transform.halfHeight));
    Check(limit.width == WIDTH && limit.height == HEIGHT && transform.halfWidth == 640.0f && transform.halfHeight == -360.0f,
          "1280 x 720 target on a 640 x 480 screen", detail);

    const uint64_t covered = CoveredPixels(transform, gpu::WindowClipForTarget(WIDTH, HEIGHT), WIDTH, HEIGHT);
    std::snprintf(detail, sizeof(detail), "%llu of %u pixels", static_cast<unsigned long long>(covered), WIDTH * HEIGHT);
    Check(covered == static_cast<uint64_t>(WIDTH) * HEIGHT, "1280 x 720 target drawn whole", detail);

    // The screen's window clip, which OpenGL and the canvas leave behind, cuts the same draw to the screen.
    const uint64_t underScreenClip = CoveredPixels(transform, gpu::WindowClipForTarget(SCREEN_WIDTH, SCREEN_HEIGHT), WIDTH, HEIGHT);
    std::snprintf(detail, sizeof(detail), "%llu pixels, %llu short", static_cast<unsigned long long>(underScreenClip),
                  static_cast<unsigned long long>(static_cast<uint64_t>(WIDTH) * HEIGHT - underScreenClip));
    Check(underScreenClip == static_cast<uint64_t>(SCREEN_WIDTH) * SCREEN_HEIGHT, "screen's window clip cuts it", detail);
}

// A 160 x 120 target: a viewport over the screen is cut to the target, and one over the target covers it.
void TestSmallerTarget()
{
    const gpu::ViewportLimit limit = gpu::LimitForTarget(160, 120, SCREEN_WIDTH, SCREEN_HEIGHT);
    const gpu::ViewportTransform screenSized = gpu::TransformForViewport(0, 0, 640, 480, 0.0f, 1.0f, limit, DEPTH_RANGE);
    const gpu::ViewportTransform targetSized = gpu::TransformForViewport(0, 0, 160, 120, 0.0f, 1.0f, limit, DEPTH_RANGE);
    char detail[160];
    std::snprintf(detail, sizeof(detail), "half sizes (%g, %g) and (%g, %g)", static_cast<double>(screenSized.halfWidth),
                  static_cast<double>(screenSized.halfHeight), static_cast<double>(targetSized.halfWidth), static_cast<double>(targetSized.halfHeight));
    Check(screenSized.halfWidth == 80.0f && screenSized.halfHeight == -60.0f && targetSized.halfWidth == 80.0f && targetSized.halfHeight == -60.0f
              && CoveredPixels(targetSized, gpu::WindowClipForTarget(160, 120), 160, 120) == 160u * 120u,
          "160 x 120 target", detail);
}

// A viewport starting left of and above the target starts at its corner; one running past its right and bottom edges
// stops there.
void TestEdges()
{
    const gpu::ViewportLimit limit = gpu::LimitForTarget(1280, 720, SCREEN_WIDTH, SCREEN_HEIGHT);
    const gpu::ViewportTransform negative = gpu::TransformForViewport(-20, -10, 100, 50, 0.0f, 1.0f, limit, DEPTH_RANGE);
    const gpu::ViewportTransform past = gpu::TransformForViewport(1200, 700, 200, 100, 0.0f, 1.0f, limit, DEPTH_RANGE);
    char detail[200];
    std::snprintf(detail, sizeof(detail), "from the corner: centre (%g, %g), half size (%g, %g); past the edge: centre (%g, %g), half size (%g, %g)",
                  static_cast<double>(negative.centerX), static_cast<double>(negative.centerY), static_cast<double>(negative.halfWidth),
                  static_cast<double>(negative.halfHeight), static_cast<double>(past.centerX), static_cast<double>(past.centerY),
                  static_cast<double>(past.halfWidth), static_cast<double>(past.halfHeight));
    Check(negative.centerX == 50.53125f && negative.centerY == 25.53125f && negative.halfWidth == 50.0f && negative.halfHeight == -25.0f
              && past.centerX == 1240.53125f && past.centerY == 710.53125f && past.halfWidth == 40.0f && past.halfHeight == -10.0f,
          "cut at the target's edges", detail);
}

// A depth range other than 0 to 1: the offset, scale and range in the depth buffer's units.
void TestDepth()
{
    const gpu::ViewportLimit limit = gpu::LimitForTarget(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
    const gpu::ViewportTransform transform = gpu::TransformForViewport(0, 0, 640, 480, 0.25f, 0.75f, limit, 65535.0f);
    char detail[120];
    std::snprintf(detail, sizeof(detail), "offset %g, scale %g, range %g to %g", static_cast<double>(transform.depthOffset),
                  static_cast<double>(transform.depthScale), static_cast<double>(transform.depthNear), static_cast<double>(transform.depthFar));
    Check(transform.depthOffset == 16383.75f && transform.depthScale == 32767.5f && transform.depthNear == 16383.75f && transform.depthFar == 49151.25f,
          "depth 0.25 to 0.75 of a 16-bit buffer", detail);
}

// No target (width or height 0): the screen's size, as after the GPU starts at a new mode.
void TestNoTarget()
{
    const gpu::ViewportLimit none = gpu::LimitForTarget(0, 0, 1280, 720);
    const gpu::ViewportLimit noHeight = gpu::LimitForTarget(1920, 0, 720, 480);
    char detail[120];
    std::snprintf(detail, sizeof(detail), "%u x %u and %u x %u", none.width, none.height, noHeight.width, noHeight.height);
    Check(none.width == 1280 && none.height == 720 && noHeight.width == 720 && noHeight.height == 480, "screen size with no target", detail);
}

// The window clip's words: the last pixel in the high half, 0 in the low.
void TestWindowClip()
{
    const gpu::WindowClipWords large = gpu::WindowClipForTarget(1280, 720);
    const gpu::WindowClipWords screen = gpu::WindowClipForTarget(640, 480);
    char detail[120];
    std::snprintf(detail, sizeof(detail), "1280 x 720: 0x%08X 0x%08X; 640 x 480: 0x%08X 0x%08X", large.horizontal, large.vertical, screen.horizontal,
                  screen.vertical);
    Check(large.horizontal == 0x04FF0000u && large.vertical == 0x02CF0000u && screen.horizontal == 0x027F0000u && screen.vertical == 0x01DF0000u,
          "window clip words", detail);
}

}  // namespace

int main()
{
    TestScreenViewport();
    TestLargerTarget();
    TestSmallerTarget();
    TestEdges();
    TestDepth();
    TestNoTarget();
    TestWindowClip();
    std::printf("gpu_viewport_host: done, %d failed\n", failures);
    return failures;
}
