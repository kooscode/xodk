// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/graphics/canvas.hpp>: fast 2D drawing straight on the GPU (triangles, rectangles, lines, textures,
// text in the Modern DOS fonts, a clip rectangle, a render scale, a logical size). Each function calls its C++ twin.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xodk_canvas_point {
    float x;
    float y;
} xodk_canvas_point;

typedef struct xodk_canvas_rect {
    float x;
    float y;
    float w;
    float h;
} xodk_canvas_rect;

// A clip rectangle, in the coordinates of the render scale it was set at.
typedef struct xodk_canvas_clip_rect {
    int x;
    int y;
    int w;
    int h;
} xodk_canvas_clip_rect;

// Each channel 0 to 1.
typedef struct xodk_canvas_colour {
    float r;
    float g;
    float b;
    float a;
} xodk_canvas_colour;

typedef struct xodk_canvas_vertex {
    xodk_canvas_point position;
    xodk_canvas_colour colour;
    xodk_canvas_point texture_coordinate;  // 0 to 1 across the texture
} xodk_canvas_vertex;

typedef enum xodk_canvas_blend {
    XODK_CANVAS_BLEND_NONE = 0,   // replaces what is there
    XODK_CANVAS_BLEND_BLEND = 1,  // over what is there, by alpha
    XODK_CANVAS_BLEND_ADD = 2,    // added to what is there, by alpha
} xodk_canvas_blend;

typedef enum xodk_canvas_filter {
    XODK_CANVAS_FILTER_LINEAR = 0,
    XODK_CANVAS_FILTER_PIXEL_ART = 1,  // sharp texel edges, softened within a screen pixel
} xodk_canvas_filter;

typedef enum xodk_canvas_font {
    XODK_CANVAS_FONT_MODERN_DOS_8X8 = 0,
    XODK_CANVAS_FONT_MODERN_DOS_8X16 = 1,
} xodk_canvas_font;

typedef struct xodk_canvas_texture xodk_canvas_texture;

bool xodk_canvas_open(void);
void xodk_canvas_close(void);
int xodk_canvas_get_output_width(void);
int xodk_canvas_get_output_height(void);
void xodk_canvas_set_logical_size(int width, int height);
float xodk_canvas_get_logical_width(void);
float xodk_canvas_get_logical_height(void);
void xodk_canvas_set_scale(float scale);
// clip: null for none.
void xodk_canvas_set_clip(const xodk_canvas_clip_rect *clip);
bool xodk_canvas_get_clip(xodk_canvas_clip_rect *clip);
// texture may be null.
void xodk_canvas_draw_geometry(const xodk_canvas_texture *texture, const xodk_canvas_vertex *vertices, int vertex_count, const int *indexes,
                               int index_count, xodk_canvas_blend blend);
void xodk_canvas_fill_rects(const xodk_canvas_rect *rects, int count, xodk_canvas_colour colour, xodk_canvas_blend blend);
void xodk_canvas_draw_line(float x1, float y1, float x2, float y2, xodk_canvas_colour colour, xodk_canvas_blend blend);
// pixels: width x height of 0xAARRGGBB. Null without memory for it.
xodk_canvas_texture *xodk_canvas_create_texture(int width, int height, const uint32_t *pixels, xodk_canvas_filter filter);
void xodk_canvas_destroy_texture(xodk_canvas_texture *texture);
void xodk_canvas_draw_texture(const xodk_canvas_texture *texture, const xodk_canvas_rect *destination, xodk_canvas_colour colour,
                              xodk_canvas_blend blend);
float xodk_canvas_get_font_height(xodk_canvas_font font);
float xodk_canvas_measure_text(const char *text, xodk_canvas_font font);
// A loaded font's value in font; false when it could not be loaded.
bool xodk_canvas_load_font(const void *data, size_t bytes, float height, xodk_canvas_font *font);
bool xodk_canvas_load_font_file(const char *path, float height, xodk_canvas_font *font);
void xodk_canvas_unload_font(xodk_canvas_font font);
void xodk_canvas_draw_text(float x, float y, xodk_canvas_colour colour, const char *text, xodk_canvas_font font);
void xodk_canvas_present(void);

#ifdef __cplusplus
}
#endif
