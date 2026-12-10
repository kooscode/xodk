// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/graphics/gl/transitions.hpp>: transitions from one picture to the next in OpenGL titles. Each
// function calls its C++ twin.

#pragma once

#include <stdbool.h>
#include <xodk/graphics/video.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xodk_gl_transition xodk_gl_transition;

// xodk::graphics::gl::TransitionEffect.
typedef enum xodk_gl_transition_effect {
    XODK_GL_TRANSITION_FADE_THROUGH_BLACK,
    XODK_GL_TRANSITION_CROSSFADE,
    XODK_GL_TRANSITION_WIPE_LEFT,
    XODK_GL_TRANSITION_WIPE_RIGHT,
    XODK_GL_TRANSITION_WIPE_UP,
    XODK_GL_TRANSITION_WIPE_DOWN,
    XODK_GL_TRANSITION_MELT,
    XODK_GL_TRANSITION_SLIDE_LEFT,
    XODK_GL_TRANSITION_FLIP,
    XODK_GL_TRANSITION_IRIS,
    XODK_GL_TRANSITION_PIXELATE,
    XODK_GL_TRANSITION_SMEAR,
    XODK_GL_TRANSITION_RIPPLE,
    XODK_GL_TRANSITION_SWIRL,
    XODK_GL_TRANSITION_DUST_TO_DUST,
    XODK_GL_TRANSITION_SHATTER_AND_REASSEMBLE,
    XODK_GL_TRANSITION_EXPLODE_TO_PIXELS_AND_REASSEMBLE,
} xodk_gl_transition_effect;

#define XODK_GL_TRANSITION_EFFECT_COUNT 17

const char *xodk_gl_describe_transition_effect(xodk_gl_transition_effect effect);
// Null without a current context or GPU memory.
xodk_gl_transition *xodk_gl_create_transition(void);
void xodk_gl_destroy_transition(xodk_gl_transition *transition);
void xodk_gl_begin_old_screen(xodk_gl_transition *transition);
void xodk_gl_begin_new_screen(xodk_gl_transition *transition);
void xodk_gl_end_screen(xodk_gl_transition *transition);
bool xodk_gl_set_old_screen_from_previous_title(xodk_gl_transition *transition, const xodk_video_previous_title_frame *frame);
void xodk_gl_draw_transition(xodk_gl_transition *transition, xodk_gl_transition_effect effect, float progress);

#ifdef __cplusplus
}
#endif
