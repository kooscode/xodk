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
//     canvas::Open();                          // 1280 x 720 when the console offers it, else 640 x 480 (or the
//                                              // modes a title prefers: OpenSettings)
//     canvas::SetLogicalSize(854, 480);        // draw in 854 x 480 units, stretched over the screen
//     for (;;) {
//         canvas::FillRects(&box, 1, canvas::Colour{0, 0.4f, 0, 1}, canvas::Blend::NONE);
//         canvas::DrawText(20, 20, canvas::Colour{1, 1, 1, 1}, "HELLO");
//         canvas::Present();                   // shows the frame at the next vertical blank
//     }
//     canvas::Close();                         // before launching another title
//
// Over an OpenGL or SDL frame: canvas::OpenOverlay() once the window is up; each frame the scene, then the canvas's
// drawing, canvas::Present(), then the title's swap.
//
// Coordinates are the canvas's, times the render scale (SetScale), as SDL's are; the canvas is stretched over the
// screen as SDL_LOGICAL_PRESENTATION_STRETCH stretches it.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace xodk::graphics::image {

struct CompressedImage;  // <xodk/graphics/image.hpp>

}  // namespace xodk::graphics::image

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

// A video mode to open the canvas in. The AV pack and the console's video settings decide which ones a console offers
// (video::NextMode lists them): 720p needs the high definition AV pack and 720p on in the settings, and the same
// console offers its 640 x 480 mode either progressive (that pack on an NTSC console with 480p on, or the VGA pack)
// or interlaced (every other case), never both.
enum class OutputMode : uint8_t {
    AUTOMATIC,  // as Open() chooses: 1280 x 720 when the console offers it, else 640 x 480
    MODE_720P,  // 1280 x 720, progressive
    MODE_480P,  // 640 x 480, progressive
    MODE_480I,  // 640 x 480, interlaced
};

inline constexpr int PREFERRED_OUTPUT_MODES = 3;

// How Open opens the canvas.
struct OpenSettings {
    // The modes to try, in order: the first one the console offers and that can be set is taken. AUTOMATIC ends the
    // list, and is what is tried when none of the list could be set.
    OutputMode preferredModes[PREFERRED_OUTPUT_MODES] = {};
};

// As Open(), in the first of settings' modes the console offers:
//     canvas::Open(canvas::OpenSettings{.preferredModes = {canvas::OutputMode::MODE_480P, canvas::OutputMode::MODE_720P}});
// The logical size starts as the mode's size, 1280 x 720 or 640 x 480 units (SetLogicalSize changes it). The console's
// widescreen setting changes neither the mode nor the logical size: a TV set to widescreen stretches the 640 x 480
// picture to 16:9, so a title that wants round circles there draws in a wider logical size (854 x 480) when
// video::GetEncoderSettings() has ENCODER_WIDESCREEN, as XODK UI does. video::GetMode() and video::IsProgressive
// tell which mode was set.
[[nodiscard]] bool Open(const OpenSettings &settings);

// Opens the canvas over OpenGL or SDL's renderer, which started the GPU and keep the video mode, the screen and the
// frames: the canvas draws into the same back buffer, after the title's own drawing, and Present only ends its part of
// the frame (the title's swap shows it). For menus and HUDs over a 3D scene. False when nothing started the GPU yet.
[[nodiscard]] bool OpenOverlay();

// True while the canvas is open as an overlay (OpenOverlay).
[[nodiscard]] bool IsOverlay();

// Waits for the GPU, frees the canvas's memory and stops the GPU, so another title finds it stopped (an overlay leaves
// the GPU to the one that started it).
void Close();

[[nodiscard]] int GetOutputWidth();
[[nodiscard]] int GetOutputHeight();

// The canvas's size, stretched over the whole screen.
void SetLogicalSize(int width, int height);

// The logical size set (the output's size until one is).
[[nodiscard]] float GetLogicalWidth();
[[nodiscard]] float GetLogicalHeight();

// Output pixels left out at each edge of the screen (SetOutputInsets).
struct OutputInsets {
    int left;
    int top;
    int right;
    int bottom;
};

// Keeps the picture inside a TV's visible area (overscan): the whole logical area is stretched over the output inside
// the insets, given in output pixels (GetOutputWidth x GetOutputHeight), and everything drawn from then on lands
// there: shapes, textures, text, clip rectangles, the offset, XODK UI's widgets. The logical size stays as it is, so a
// layout needs no change. Nothing is drawn outside the insets: Present fills the output there black (one draw of 16
// vertices a frame while there are insets), and an overlay (OpenOverlay) leaves it to the title's own frame. It may
// change from frame to frame (a settings page that adjusts it while it shows); call it between Present and the next
// frame's first draw, as what the frame drew before the call keeps its place. Open starts with none: set them after
// Open or ui::Open. False, with the insets unchanged, for a negative inset, for insets that leave no area, or while
// the canvas is closed.
//
// Text: the built-in fonts are drawn again for the new size of a unit, on whole pixels. A loaded font's glyphs (LoadFont,
// LoadFontFile, a fallback font's) keep the pixels they were made at and are scaled with linear filtering, a few percent
// smaller and softer for typical insets: set the insets before loading fonts, or load them again, for one texel a pixel.
[[nodiscard]] bool SetOutputInsets(int left, int top, int right, int bottom);
[[nodiscard]] OutputInsets GetOutputInsets();

// The render scale: what is drawn after it is that many times as large. The clip rectangle set before stays where it
// was set in the coordinates of its own scale (as SDL's does), and is taken at the new scale.
void SetScale(float scale);

// The clip rectangle (nullptr: none), in the coordinates of the current render scale.
void SetClip(const ClipRect *clip);

// The clip rectangle; false when there is none.
[[nodiscard]] bool GetClip(ClipRect *clip);

// Moves what is drawn after it by x, y units (at render scale 1, whatever SetScale says), while the clip rectangle stays
// where it is: content that slides or scrolls inside a clipped area is drawn at its own coordinates. 0, 0 at the start.
void SetOffset(float x, float y);
[[nodiscard]] Point GetOffset();

// Triangles: indexCount indexes into vertices (three a triangle). texture may be nullptr.
void DrawGeometry(const Texture *texture, const Vertex *vertices, int vertexCount, const int *indexes, int indexCount, Blend blend);

void FillRects(const Rect *rects, int count, Colour colour, Blend blend);

// FillRects on whole output pixels, for a grid of small squares that must stay sharp and even where a unit is not a
// whole number of pixels (a QR code's modules at 854 units over 640 pixels): each rectangle's top left corner goes to
// the nearest pixel, and its width and height are rounded to whole pixels (one at least), so rectangles of one size
// are drawn at one size. FillRects itself fills the pixels whose centres a rectangle covers, which makes equal
// squares come out a pixel wider or narrower from one to the next. Squares at a pitch of whole pixels neither overlap
// nor leave gaps: GetPixelsPerLogicalUnit gives the pitch (a module of 3 pixels is 3 / GetPixelsPerLogicalUnit().x
// units wide). The same batching and cost as FillRects.
void FillRectsSnapped(const Rect *rects, int count, Colour colour, Blend blend);

// The output pixels a logical unit takes along x and along y at render scale 1: the output inside the insets over
// the logical size.
[[nodiscard]] Point GetPixelsPerLogicalUnit();

void DrawLine(float x1, float y1, float x2, float y2, Colour colour, Blend blend);

// A texture from width x height pixels of 0xAARRGGBB, or nullptr without memory for it.
[[nodiscard]] Texture *CreateTexture(int width, int height, const uint32_t *pixels, Filter filter);

// Replaces the pixels of a texture made with CreateTexture: all of them (pixels is the texture's width x height), or
// the width x height area at (x, y) with UpdateTextureArea. For a picture that changes while it is shown: a video's
// frame, a generated picture. The GPU may still be drawing with the old pixels, so the call first waits until it has
// finished what was sent (nothing, right after Present): update before the frame's draws, not between them. False
// for a compressed texture or an area outside the texture.
[[nodiscard]] bool UpdateTexture(Texture *texture, const uint32_t *pixels);
[[nodiscard]] bool UpdateTextureArea(Texture *texture, int x, int y, int width, int height, const uint32_t *pixels);

// A texture from a compressed image (a DDS file read with image::LoadDDS, or image::Compress's result): its DXT blocks
// are copied as they are, mipmap levels included, so a 256 x 256 DXT1 picture takes 32 KB of GPU memory against 256 KB
// as pixels. One image (no cube map) whose sides are powers of two; filtered linearly, from the nearest mipmap level
// where it is drawn smaller. It draws wherever a texture does. Nullptr for another image or without memory for it.
[[nodiscard]] Texture *CreateCompressedTexture(const image::CompressedImage &image);

// What a texture shows past its edges: its edge texels, or itself again.
enum class Wrap : uint8_t {
    CLAMP,
    REPEAT,
};

// How texture is addressed from its next draw on (CLAMP at first). Only a compressed texture repeats, as the GPU repeats
// textures with power-of-two sides only: false for REPEAT on a texture of pixels, which stays clamped. A repeating
// texture scrolls by moving the texture coordinates DrawGeometry is given past 0 to 1 (a rolling noise for smoke).
bool SetTextureWrap(Texture *texture, Wrap wrap);
void DestroyTexture(Texture *texture);

// Draws the whole texture into destination, its colour times colour.
void DrawTexture(const Texture *texture, const Rect &destination, Colour colour, Blend blend);

// Draws the part source of texture, in texels from its top left, stretched over destination: one picture of a sheet,
// a cover cropped to its box. A source that reaches past the texture is cut to the part inside it, which then fills
// destination; one wholly outside draws nothing. For a texture of pixels and a compressed one alike. A neighbouring
// texel blends in along the part's edges where it is drawn larger (linear filtering): leave a texel of margin between
// the pictures of a sheet. A repeating texture is scrolled with DrawGeometry's coordinates, not with a source here.
void DrawTextureRegion(const Texture *texture, const Rect &source, const Rect &destination, Colour colour, Blend blend);

// A texture's size in texels (0 for null).
[[nodiscard]] int GetTextureWidth(const Texture *texture);
[[nodiscard]] int GetTextureHeight(const Texture *texture);

// A font's line height in canvas units (8 or 16 for the built-in ones; a loaded font's ascent and descent).
[[nodiscard]] float GetFontHeight(Font font);

// How wide text is in font, in canvas units at render scale 1: 8 units a character in the built-in fonts, each glyph's
// own width in a loaded one.
[[nodiscard]] float MeasureText(const char *text, Font font);

// Loads a TrueType or OpenType font (bytes of it at data, copied as needed) with glyphs height canvas units tall, drawn
// at the screen's own resolution so they stay sharp: load it after Open and SetLogicalSize. Text is UTF-8: ASCII and
// Latin-1, Latin Extended-A (Central European letters), Greek, Cyrillic, dashes, curly quotes, the ellipsis and the
// euro sign have glyphs where the font has them; any other character draws as '?'. The built-in fonts have ASCII and
// Latin-1 only. Nothing when the data is not a font FreeType reads or there
// is no GPU memory for its glyphs. A title that loads no font links no FreeType.
[[nodiscard]] std::optional<Font> LoadFont(const void *data, size_t bytes, float height);

// The same from a file ("D:\fonts\title.ttf").
[[nodiscard]] std::optional<Font> LoadFontFile(const char *path, float height);

// Names a second font file for the characters font (a loaded font) has no glyph for, such as Japanese, Korean and
// Chinese beside a Latin font. The file is opened when the first such character is measured or drawn and stays open;
// each glyph is made when it is first drawn, at font's size, into an atlas with room for glyphCapacity of them, where
// the glyph unused the longest makes way (never one drawn in this frame or the last: a frame with more new characters
// than there is room draws the rest as '?'). The atlas takes about glyphCapacity x (1.3 x the glyph height in pixels)
// squared x 4 bytes of GPU memory, set aside at the first such character. A glyph costs a fraction of a millisecond to
// make: PrepareGlyphs makes a text's ahead of time. False when font is not a loaded font or there is no memory.
[[nodiscard]] bool SetFallbackFontFile(Font font, const char *path, int glyphCapacity = 256);

// Makes the fallback glyphs text needs now, behind a loading screen say, so that drawing it later makes none.
void PrepareGlyphs(Font font, const char *text);

// A glyph of a bitmap font: its top left corner in the picture and its width, in texels. Width 0: the font has none.
struct BitmapGlyph {
    uint16_t x;
    uint16_t y;
    uint16_t width;
};

// A font a title drew itself: a picture of its glyphs and a table of where each one is.
struct BitmapFont {
    const uint32_t *pixels;       // width x height of 0xAARRGGBB: white glyphs with their shape in alpha take the text's colour
    int width;
    int height;
    const BitmapGlyph *glyphs;    // the glyphs of firstCharacter and the characters after it
    int glyphCount;
    uint32_t firstCharacter = 32; // between 32 and 255
    int glyphHeight;              // texels every glyph is tall
    int gap;                      // texels between one glyph and the next
    int spaceWidth;               // texels a space is wide, and a character without a glyph
    // In place of pixels, width and height: the picture as a compressed image (DXT blocks; sides powers of two), kept
    // compressed on the GPU.
    const image::CompressedImage *compressedPicture = nullptr;
};

// Loads a bitmap font with glyphs height canvas units tall: the picture is copied into a texture and its glyphs are
// scaled to that height with linear filtering, so it is sharpest where a texel covers one pixel. A character the table
// has no glyph for draws nothing and is as wide as a space (give a font of capitals the same glyphs for a to z).
// Nothing without GPU memory for the picture.
[[nodiscard]] std::optional<Font> LoadBitmapFont(const BitmapFont &font, float height);

// Adds units canvas units of space after each letter of a loaded font, in what is measured and drawn from then on: a
// font whose capitals stand close (its T against F, T or A) set in capitals reads better a pixel apart. The space is
// taken as whole output pixels (0.7 units is a pixel at 480 and at 720 lines), so the glyphs stay sharp; 0, the
// default, is the font's own spacing, and a negative value brings the letters closer. The canvas applies no kerning:
// each glyph stands where the font's advance widths put it. False for a built-in font or a font not loaded.
bool SetLetterSpacing(Font font, float units);

// The letter spacing font has, in canvas units as it is applied (whole output pixels); 0 for a built-in font.
[[nodiscard]] float GetLetterSpacing(Font font);

// Frees a loaded font's glyphs (Close frees them all). The built-in fonts stay.
void UnloadFont(Font font);

// UTF-8 text from x, y (its top left), in colour, blended: characters 33 to 126 and 161 to 255 have their glyph, any
// other one a '?'. The render scale (SetScale) makes it larger; a loaded font is sharpest at scale 1.
void DrawText(float x, float y, Colour colour, const char *text, Font font = Font::MODERN_DOS_8X8);

// What the canvas sent the GPU in its last frame (up to the last Present): its draws and the vertices in them, for a
// title's per-second statistics.
struct FrameStatistics {
    int draws;
    int vertices;
};
[[nodiscard]] FrameStatistics GetFrameStatistics();

// Shows what was drawn at the next vertical blank, and starts the next frame. In an overlay (OpenOverlay) it only ends
// the canvas's drawing for the frame, without waiting: call it before the title's swap (SDL_GL_SwapWindow,
// SDL_RenderPresent).
void Present();

// Copies the frame on screen, the one the last Present showed, into pixels as width x height of 0xAARRGGBB in line
// order, alpha 0xFF: for a screenshot. width and height are the output's (GetOutputWidth, GetOutputHeight). What was
// drawn since that Present is not in it. It waits until the GPU has finished what was sent, and reads the buffer
// through the GPU's linear view of it (gpu::LinearViewOf), which is slow to read: for a screenshot now and then,
// never every frame. False for another size, a null pixels, before the first Present has shown a frame, or in an
// overlay, where the screen is the title's own (OpenGL's glReadPixels or SDL_RenderReadPixels read it there).
[[nodiscard]] bool ReadFrame(uint32_t *pixels, int width, int height);

}  // namespace xodk::graphics::canvas
