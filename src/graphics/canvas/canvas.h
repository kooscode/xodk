// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/graphics/canvas.hpp>: fast 2D drawing straight on the GPU (triangles, rectangles, lines, textures,
// text in the Modern DOS fonts, a clip rectangle, a render scale, a logical size). Each function calls its C++ twin.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <xodk/graphics/image.h>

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

// A video mode to open the canvas in (canvas.hpp's OutputMode).
typedef enum xodk_canvas_output_mode {
    XODK_CANVAS_OUTPUT_MODE_AUTOMATIC = 0,  // 1280 x 720 when the console offers it, else 640 x 480
    XODK_CANVAS_OUTPUT_MODE_720P = 1,
    XODK_CANVAS_OUTPUT_MODE_480P = 2,       // 640 x 480, progressive
    XODK_CANVAS_OUTPUT_MODE_480I = 3,       // 640 x 480, interlaced
} xodk_canvas_output_mode;

#define XODK_CANVAS_PREFERRED_OUTPUT_MODES 3

// The modes to try, in order; XODK_CANVAS_OUTPUT_MODE_AUTOMATIC ends the list (canvas.hpp's OpenSettings).
typedef struct xodk_canvas_open_settings {
    uint8_t preferred_modes[XODK_CANVAS_PREFERRED_OUTPUT_MODES];  // xodk_canvas_output_mode values
} xodk_canvas_open_settings;

bool xodk_canvas_open(void);
// In the first of settings' modes the console offers, else as xodk_canvas_open.
bool xodk_canvas_open_with_settings(const xodk_canvas_open_settings *settings);
// Over OpenGL or SDL's renderer, which keep the screen; xodk_canvas_present then only ends the canvas's drawing.
bool xodk_canvas_open_overlay(void);
bool xodk_canvas_is_overlay(void);
void xodk_canvas_close(void);
int xodk_canvas_get_output_width(void);
int xodk_canvas_get_output_height(void);
void xodk_canvas_set_logical_size(int width, int height);
float xodk_canvas_get_logical_width(void);
float xodk_canvas_get_logical_height(void);
// Output pixels left out at each edge of the screen.
typedef struct xodk_canvas_output_insets {
    int left;
    int top;
    int right;
    int bottom;
} xodk_canvas_output_insets;
// Stretches the logical area over the output inside the insets, for a TV's overscan (canvas.hpp's SetOutputInsets); the
// output outside them is black. False for a negative inset or insets that leave no area.
bool xodk_canvas_set_output_insets(int left, int top, int right, int bottom);
xodk_canvas_output_insets xodk_canvas_get_output_insets(void);
void xodk_canvas_set_scale(float scale);
// clip: null for none.
void xodk_canvas_set_clip(const xodk_canvas_clip_rect *clip);
bool xodk_canvas_get_clip(xodk_canvas_clip_rect *clip);
// Moves what is drawn after it (canvas.hpp, SetOffset); the clip stays.
void xodk_canvas_set_offset(float x, float y);
void xodk_canvas_get_offset(float *x, float *y);
// texture may be null.
void xodk_canvas_draw_geometry(const xodk_canvas_texture *texture, const xodk_canvas_vertex *vertices, int vertex_count, const int *indexes,
                               int index_count, xodk_canvas_blend blend);
void xodk_canvas_fill_rects(const xodk_canvas_rect *rects, int count, xodk_canvas_colour colour, xodk_canvas_blend blend);
// xodk_canvas_fill_rects on whole output pixels (canvas.hpp's FillRectsSnapped), and the output pixels a logical unit
// takes along x and y.
void xodk_canvas_fill_rects_snapped(const xodk_canvas_rect *rects, int count, xodk_canvas_colour colour, xodk_canvas_blend blend);
void xodk_canvas_get_pixels_per_logical_unit(float *x, float *y);
void xodk_canvas_draw_line(float x1, float y1, float x2, float y2, xodk_canvas_colour colour, xodk_canvas_blend blend);
// pixels: width x height of 0xAARRGGBB. Null without memory for it.
xodk_canvas_texture *xodk_canvas_create_texture(int width, int height, const uint32_t *pixels, xodk_canvas_filter filter);
// Replaces all of a texture's pixels (width x height of it), or the area at (x, y); waits first until the GPU has
// finished the draws already sent (canvas.hpp's UpdateTexture). False for a compressed texture or an area outside it.
bool xodk_canvas_update_texture(xodk_canvas_texture *texture, const uint32_t *pixels);
bool xodk_canvas_update_texture_area(xodk_canvas_texture *texture, int x, int y, int width, int height, const uint32_t *pixels);
// A texture of the compressed image's DXT blocks with their mipmap levels (canvas.hpp's CreateCompressedTexture).
xodk_canvas_texture *xodk_canvas_create_compressed_texture(const xodk_compressed_image *image);
// Whether a compressed texture repeats past its edges (canvas.hpp's SetTextureWrap); false for a texture of pixels.
bool xodk_canvas_set_texture_repeat(xodk_canvas_texture *texture, bool repeat);
void xodk_canvas_destroy_texture(xodk_canvas_texture *texture);
void xodk_canvas_draw_texture(const xodk_canvas_texture *texture, const xodk_canvas_rect *destination, xodk_canvas_colour colour,
                              xodk_canvas_blend blend);
// The part source of texture, in texels, stretched over destination (canvas.hpp's DrawTextureRegion); a source past the
// texture is cut to the part inside it.
void xodk_canvas_draw_texture_region(const xodk_canvas_texture *texture, const xodk_canvas_rect *source, const xodk_canvas_rect *destination,
                                     xodk_canvas_colour colour, xodk_canvas_blend blend);
int xodk_canvas_get_texture_width(const xodk_canvas_texture *texture);
int xodk_canvas_get_texture_height(const xodk_canvas_texture *texture);
float xodk_canvas_get_font_height(xodk_canvas_font font);
float xodk_canvas_measure_text(const char *text, xodk_canvas_font font);
// A loaded font's value in font; false when it could not be loaded.
bool xodk_canvas_load_font(const void *data, size_t bytes, float height, xodk_canvas_font *font);
bool xodk_canvas_load_font_file(const char *path, float height, xodk_canvas_font *font);
// Space after each letter of a loaded font, in canvas units, taken as whole output pixels; 0 is the font's own.
bool xodk_canvas_set_letter_spacing(xodk_canvas_font font, float units);
float xodk_canvas_get_letter_spacing(xodk_canvas_font font);
// A bitmap font (canvas.hpp's LoadBitmapFont): pixels is width x height of 0xAARRGGBB, glyphs has glyph_count entries from
// first_character on, and every glyph is glyph_height texels tall.
typedef struct xodk_canvas_bitmap_glyph {
    uint16_t x;
    uint16_t y;
    uint16_t width;
} xodk_canvas_bitmap_glyph;
typedef struct xodk_canvas_bitmap_font {
    const uint32_t *pixels;
    int width;
    int height;
    const xodk_canvas_bitmap_glyph *glyphs;
    int glyph_count;
    uint32_t first_character;
    int glyph_height;
    int gap;
    int space_width;
    const xodk_compressed_image *compressed_picture;  // in place of pixels, width and height; null for pixels
} xodk_canvas_bitmap_font;
bool xodk_canvas_load_bitmap_font(const xodk_canvas_bitmap_font *bitmap, float height, xodk_canvas_font *font);
// Names a second font file for the characters font (a loaded font) has no glyph for; its glyphs are made as they are
// first drawn, into an atlas with room for glyph_capacity of them (xodk::graphics::canvas::SetFallbackFontFile).
bool xodk_canvas_set_fallback_font_file(xodk_canvas_font font, const char *path, int glyph_capacity);
// Makes the fallback glyphs text needs now.
void xodk_canvas_prepare_glyphs(xodk_canvas_font font, const char *text);
void xodk_canvas_unload_font(xodk_canvas_font font);
void xodk_canvas_draw_text(float x, float y, xodk_canvas_colour colour, const char *text, xodk_canvas_font font);
typedef struct xodk_canvas_frame_statistics {
    int draws;
    int vertices;
} xodk_canvas_frame_statistics;

xodk_canvas_frame_statistics xodk_canvas_get_frame_statistics(void);
void xodk_canvas_present(void);
// Copies the frame on screen into pixels, width x height of 0xAARRGGBB (the output's size); slow, for a screenshot
// (canvas.hpp's ReadFrame). False for another size or before the first frame was shown.
bool xodk_canvas_read_frame(uint32_t *pixels, int width, int height);

#ifdef __cplusplus
}
#endif
