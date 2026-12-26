// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/graphics/video.hpp>: the video output. Each function calls its C++ twin.

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xodk_video_mode {
    int width;
    int height;
    int bits_per_pixel;
    int refresh_hz;
} xodk_video_mode;

typedef struct xodk_gamma_ramp_entry {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
} xodk_gamma_ramp_entry;

// Where xodk_video_next_mode is in the list of modes; start with {0}.
typedef struct xodk_video_mode_list_position {
    size_t next;
} xodk_video_mode_list_position;

#define XODK_VIDEO_DEFAULT_REFRESH_HZ 0
#define XODK_VIDEO_DEFAULT_BITS_PER_PIXEL 0
#define XODK_VIDEO_GAMMA_RAMP_ENTRIES 256

#define XODK_VIDEO_ENCODER_AV_PACK 0x000000FFu
#define XODK_VIDEO_ENCODER_STANDARD 0x0000FF00u
#define XODK_VIDEO_ENCODER_WIDESCREEN 0x00010000u
#define XODK_VIDEO_ENCODER_720P 0x00020000u
#define XODK_VIDEO_ENCODER_1080I 0x00040000u
#define XODK_VIDEO_ENCODER_480P 0x00080000u
#define XODK_VIDEO_ENCODER_LETTERBOX 0x00100000u
#define XODK_VIDEO_ENCODER_60HZ 0x00400000u
#define XODK_VIDEO_ENCODER_50HZ 0x00800000u

typedef enum xodk_video_av_pack {
    XODK_VIDEO_AV_PACK_NONE = 0,
    XODK_VIDEO_AV_PACK_COMPOSITE = 1,
    XODK_VIDEO_AV_PACK_RF = 2,
    XODK_VIDEO_AV_PACK_SCART = 3,
    XODK_VIDEO_AV_PACK_COMPONENT = 4,
    XODK_VIDEO_AV_PACK_VGA = 5,
    XODK_VIDEO_AV_PACK_S_VIDEO = 6,
} xodk_video_av_pack;

xodk_video_av_pack xodk_video_get_av_pack(void);
const char *xodk_video_describe_av_pack(xodk_video_av_pack pack);
bool xodk_video_set_mode(int width, int height, int bits_per_pixel, int refresh_hz);
// As xodk_video_set_mode, with the new framebuffer starting as a copy of the picture on screen (StartPicture::KEEP).
bool xodk_video_set_mode_keeping_picture(int width, int height, int bits_per_pixel, int refresh_hz);
xodk_video_mode xodk_video_get_mode(void);
bool xodk_video_next_mode(xodk_video_mode_list_position *position, int bits_per_pixel, int refresh_hz, xodk_video_mode *mode);
// Whether mode is shown progressively on this console's AV pack and settings (video.hpp, IsProgressive).
bool xodk_video_is_progressive(const xodk_video_mode *mode);
uint32_t xodk_video_get_encoder_settings(void);
uint32_t xodk_video_get_av_mode(void);
// The framebuffer's lines are packed: the pitch is the mode's width times its bytes a pixel, in every mode.
uint8_t *xodk_video_get_framebuffer(void);
void xodk_video_set_framebuffer(uint8_t *framebuffer);
void xodk_video_release_framebuffer(void);
void xodk_video_flush_framebuffer(void);
void xodk_video_set_flicker_filter(int level);
void xodk_video_set_soften_filter(bool enabled);
void xodk_video_set_output_enabled(bool enabled);
void xodk_video_set_gamma_ramp(size_t first, const xodk_gamma_ramp_entry *entries, size_t count);
void xodk_video_wait_for_vertical_blank(void);

// The previous title's last frame (xodk::graphics::video::PreviousTitleFrame).
typedef struct xodk_video_previous_title_frame {
    const uint8_t *pixels;
    uint32_t pitch;
    int width;
    int height;
    int bits_per_pixel;
} xodk_video_previous_title_frame;

bool xodk_video_take_previous_title_frame(xodk_video_previous_title_frame *picture);
void xodk_video_release_previous_title_frame(void);

#ifdef __cplusplus
}
#endif
