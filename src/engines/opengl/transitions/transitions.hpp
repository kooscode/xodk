// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Transitions in OpenGL titles: from one screen to the next with an effect, between two scenes of a title or from the
// title (or dashboard) that started this one. The transition keeps two screen-sized render targets: the title draws its
// old scene into one once, and its new scene into the other each frame (it may keep moving), then DrawTransition draws
// the effect from the two into the window. Everything stays on the GPU. The C API is <xodk/graphics/gl/transitions.h>.
//
//     gl::Transition *transition = gl::CreateTransition();  // once, at start-up: it makes GPU memory
//     ...
//     gl::BeginOldScreen(transition);    // when the scene changes: the last frame of the old scene
//     DrawOldScene();
//     gl::EndScreen(transition);
//     for (float progress = 0; progress < 1; progress += std::min(frameSeconds, 0.1f) / seconds) {
//         gl::BeginNewScreen(transition);
//         DrawNewScene();
//         gl::EndScreen(transition);
//         gl::DrawTransition(transition, gl::TransitionEffect::IRIS, progress);
//         SDL_GL_SwapWindow(window);
//     }
//
// From the title that started this one: video::TakePreviousTitleFrame before the window (docs/system.md), then
// SetOldScreenFromPreviousTitle once the transition is made, and video::ReleasePreviousTitleFrame.
//
// The progress is the title's to step, so the length (and pausing, or running backwards) is its choice. Effects with
// random parts (melt, dust, shatter, explode) take a new pattern each time BeginOldScreen or
// SetOldScreenFromPreviousTitle starts a transition, and keep it until the next one. A transition
// costs a full-screen layer or two of fill for most effects, a few thousand point sprites for the specks of
// DUST_TO_DUST and EXPLODE_TO_PIXELS_AND_REASSEMBLE, and the two targets' memory: 7.2 MB at 720p, 2.4 MB at 640 x
// 480, with one depth buffer for both.

#pragma once

#include <cstdint>
#include <xodk/graphics/video.hpp>

namespace xodk::graphics::gl {

// How the old screen gives way to the new one.
enum class TransitionEffect : uint32_t {
    FADE_THROUGH_BLACK,                // the old screen fades to black, the new one fades in
    CROSSFADE,                         // the old screen fades into the new one
    WIPE_LEFT,                         // a soft edge sweeps from right to left, uncovering the new screen
    WIPE_RIGHT,                        // from left to right
    WIPE_UP,                           // from the bottom up
    WIPE_DOWN,                         // from the top down
    MELT,                              // the old screen runs down in ragged columns, uncovering the new one behind it
    SLIDE_LEFT,                        // the new screen pushes the old one out to the left
    FLIP,                              // the old screen on a thin slab with rounded grey sides turns over to the new one
    IRIS,                              // the new screen opens in a circle from the centre
    PIXELATE,                          // the old screen breaks into ever bigger blocks, the new one sharpens out of them
    SMEAR,                             // both screens smeared sideways while one fades into the other
    RIPPLE,                            // rings of waves run through the screens while they cross
    SWIRL,                             // the old screen twists into a whirl and untwists as the new one
    DUST_TO_DUST,                      // the old screen erodes into ash until the screen is black; the new one re-forms from ash
    SHATTER_AND_REASSEMBLE,            // the old screen breaks into tiles that fly apart, turn over and come back as the new one
    EXPLODE_TO_PIXELS_AND_REASSEMBLE,  // the old screen overloads and bursts into sparks; the new one's swirl in and settle
};

inline constexpr int TRANSITION_EFFECT_COUNT = 17;

// The effect's name for menus and logs ("Iris"; "Unknown" for a value outside the list).
[[nodiscard]] const char *DescribeTransitionEffect(TransitionEffect effect);

// The two screens' render targets and what drawing the effects needs (CreateTransition).
struct Transition;

// Makes a transition for the window's size: two colour targets and a depth buffer (24 bits and stencil) for scenes
// drawn with depth. Make it at start-up, with the context current, and keep it for every transition: making GPU memory
// mid-frame stalls. Null without a current context or GPU memory.
[[nodiscard]] Transition *CreateTransition();

// Deletes the transition's targets and frees it, with its context current. Null does nothing.
void DestroyTransition(Transition *transition);

// The title's draws go into the old screen (BeginOldScreen) or the new one (BeginNewScreen) until EndScreen, as they
// would into the window: the framebuffer object is bound and the viewport set to the whole screen.
void BeginOldScreen(Transition *transition);
void BeginNewScreen(Transition *transition);

// The title's draws go into the window again.
void EndScreen(Transition *transition);

// Takes frame (the previous title's last frame, video::TakePreviousTitleFrame, of any size and depth) as the old
// screen, stretched over it. The pixels are copied: release the frame afterwards. False when there is no GPU memory.
[[nodiscard]] bool SetOldScreenFromPreviousTitle(Transition *transition, const video::PreviousTitleFrame &frame);

// Draws the effect's frame at progress into the window, from 0 (the old screen) to 1 (the new one), over the whole of
// it. Call it after EndScreen and before the swap; every GL state the title set is as it was afterwards. Does nothing
// without a current context or inside glBegin and glEnd, and is not recorded in a display list.
void DrawTransition(Transition *transition, TransitionEffect effect, float progress);

}  // namespace xodk::graphics::gl
