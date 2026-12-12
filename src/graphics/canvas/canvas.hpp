// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The canvas: fast 2D drawing straight on the GPU, without SDL's renderer or OpenGL: coloured and textured triangles,
// rectangles, lines, textures (0xAARRGGBB pixels, smooth or pixel-art sampling), text in the Modern DOS 8 x 8 and
// 8 x 16 fonts, a clip rectangle, a render scale, a logical size stretched over the screen and one frame per vertical
// blank. It draws as XODK's NV2A renderer for SDL (src/engines/sdl3/render/sdl_render_nv2a.cpp) does, so shapes and
// text look as they would through SDL_Renderer. XODK's widgets (<xodk/ui/ui.hpp>) draw with it; XODK Dash is built on
// both. The canvas owns the GPU while it is open: a title draws with the canvas, SDL's renderer or OpenGL, not two at
// once. The C API is <xodk/graphics/canvas.h>.
//
//     canvas::Open();                          // 1280 x 720 when the console offers it, else 640 x 480
//     canvas::SetLogicalSize(854, 480);        // draw in 854 x 480 units, stretched over the screen
//     for (;;) {
//         canvas::FillRects(&box, 1, canvas::Colour{0, 0.4f, 0, 1}, canvas::Blend::NONE);
//         canvas::DrawText(20, 20, canvas::Colour{1, 1, 1, 1}, "HELLO");
//         canvas::Present();                   // shows the frame at the next vertical blank
//     }
//     canvas::Close();                         // before launching another title
//
// Coordinates are the canvas's, times the render scale (SetScale), as SDL's are; the canvas is stretched over the
// screen as SDL_LOGICAL_PRESENTATION_STRETCH stretches it.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace xodk::graphics::canvas {

struct Point {
    float x;
    float y;
};

struct Rect {
    float x;
    float y;
    float w;
    float h;
};

// A clip rectangle, in the coordinates of the render scale it was set at.
struct ClipRect {
    int x;
    int y;
    int w;
    int h;
};

// Each channel 0 to 1.
struct Colour {
    float r;
    float g;
    float b;
    float a;
};

struct Vertex {
    Point position;
    Colour colour;
    Point textureCoordinate;  // 0 to 1 across the texture
};

enum class Blend : uint8_t {
    NONE,   // replaces what is there
    BLEND,  // over what is there, by alpha
    ADD,    // added to what is there, by alpha
};

// How a texture is sampled where it is drawn larger than it is.
enum class Filter : uint8_t {
    LINEAR,
    PIXEL_ART,  // sharp texel edges, softened within a screen pixel (SDL_SCALEMODE_PIXELART)
};

// A font: one of the two built in, Modern DOS (third_party/modern_dos, CC0) with every character 8 units wide, or one
// loaded from a TrueType or OpenType file (LoadFont), whose values come after them.
enum class Font : uint8_t {
    MODERN_DOS_8X8,   // 8 units tall
    MODERN_DOS_8X16,  // 16 units tall: the same letters with finer shapes
};
inline constexpr int FONT_COUNT = 2;

// A texture made with CreateTexture.
struct Texture;

// Sets the video mode (1280 x 720 when the console offers it, else 640 x 480) and starts the GPU. False when neither
// mode can be set or the GPU does not start (the reason is on the debug output).
[[nodiscard]] bool Open();

// Waits for the GPU, frees the canvas's memory and stops the GPU, so another title finds it stopped.
void Close();

[[nodiscard]] int GetOutputWidth();
[[nodiscard]] int GetOutputHeight();

// The canvas's size, stretched over the whole screen.
void SetLogicalSize(int width, int height);

// The logical size set (the output's size until one is).
[[nodiscard]] float GetLogicalWidth();
[[nodiscard]] float GetLogicalHeight();

// The render scale: what is drawn after it is that many times as large. The clip rectangle set before stays where it
// was set in the coordinates of its own scale (as SDL's does), and is taken at the new scale.
void SetScale(float scale);

// The clip rectangle (nullptr: none), in the coordinates of the current render scale.
void SetClip(const ClipRect *clip);

// The clip rectangle; false when there is none.
[[nodiscard]] bool GetClip(ClipRect *clip);

// Triangles: indexCount indexes into vertices (three a triangle). texture may be nullptr.
void DrawGeometry(const Texture *texture, const Vertex *vertices, int vertexCount, const int *indexes, int indexCount, Blend blend);

void FillRects(const Rect *rects, int count, Colour colour, Blend blend);

void DrawLine(float x1, float y1, float x2, float y2, Colour colour, Blend blend);

// A texture from width x height pixels of 0xAARRGGBB, or nullptr without memory for it.
[[nodiscard]] Texture *CreateTexture(int width, int height, const uint32_t *pixels, Filter filter);
void DestroyTexture(Texture *texture);

// Draws the whole texture into destination, its colour times colour.
void DrawTexture(const Texture *texture, const Rect &destination, Colour colour, Blend blend);

// A font's line height in canvas units (8 or 16 for the built-in ones; a loaded font's ascent and descent).
[[nodiscard]] float GetFontHeight(Font font);

// How wide text is in font, in canvas units at render scale 1: 8 units a character in the built-in fonts, each glyph's
// own width in a loaded one.
[[nodiscard]] float MeasureText(const char *text, Font font);

// Loads a TrueType or OpenType font (bytes of it at data, copied as needed) with glyphs height canvas units tall, drawn
// at the screen's own resolution so they stay sharp: load it after Open and SetLogicalSize. Characters 32 to 255 (ASCII
// and Latin-1) have their glyphs, any other draws as '?'. Nothing when the data is not a font FreeType reads or there
// is no GPU memory for its glyphs. A title that loads no font links no FreeType.
[[nodiscard]] std::optional<Font> LoadFont(const void *data, size_t bytes, float height);

// The same from a file ("D:\fonts\title.ttf").
[[nodiscard]] std::optional<Font> LoadFontFile(const char *path, float height);

// Frees a loaded font's glyphs (Close frees them all). The built-in fonts stay.
void UnloadFont(Font font);

// UTF-8 text from x, y (its top left), in colour, blended: characters 33 to 126 and 161 to 255 have their glyph, any
// other one a '?'. The render scale (SetScale) makes it larger; a loaded font is sharpest at scale 1.
void DrawText(float x, float y, Colour colour, const char *text, Font font = Font::MODERN_DOS_8X8);

// Shows what was drawn at the next vertical blank, and starts the next frame.
void Present();

}  // namespace xodk::graphics::canvas
