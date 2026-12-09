// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The text helper (text.hpp): the font texture made through the GL, and strings drawn as one GL_QUADS draw of client
// arrays (interleaved positions, texture coordinates and colour bytes) in a state of their own (state/own_state.h).

#include <xodk/graphics/gl/text.hpp>

#include "engines/opengl/state/own_state.h"
#include "engines/opengl/text/text_layout.h"

#include <GL/gl.h>
#include <GL/glext.h>
#include <cstdio>
#include <memory>
#include <new>
#include <vector>
#include <xodk/debug/output.hpp>

namespace xodk::graphics::gl {

struct TextFont {
    GLuint texture = 0;
    // The corners of the string being drawn, kept from one call to the next so that a draw rarely allocates.
    std::vector<GlyphVertex> vertices;
    // The title's state while the text draws.
    std::unique_ptr<State> saved;
};

namespace {

// The glyphs the corner array holds from the start: a few lines of HUD text.
constexpr size_t RESERVED_GLYPHS = 512;
// The longest text PrintString formats, with its terminating zero.
constexpr size_t PRINT_BYTES = 1024;

// The font texture's texels while it is made.
struct FontImage {
    uint8_t texels[FONT_TEXTURE_HEIGHT][FONT_TEXTURE_WIDTH];
};

}  // namespace

TextFont *CreateTextFont()
{
    Context *context = CurrentContext();
    if (context == nullptr || context->immediate.inside)
        return nullptr;
    auto *font = new (std::nothrow) TextFont;
    if (font == nullptr)
        return nullptr;
    font->saved.reset(new (std::nothrow) State);
    std::unique_ptr<FontImage> image(new (std::nothrow) FontImage);
    if (font->saved == nullptr || image == nullptr) {
        delete font;
        return nullptr;
    }
    MakeFontTexels(image->texels);
    GLenum titleError = context->error;
    context->error = GL_NO_ERROR;
    GuardAllocations([&] {
        font->vertices.reserve(RESERVED_GLYPHS * 8);
        InOwnState(*context, *font->saved, [&] {
            glGenTextures(1, &font->texture);
            glBindTexture(GL_TEXTURE_2D, font->texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA8, FONT_TEXTURE_WIDTH, FONT_TEXTURE_HEIGHT, 0, GL_ALPHA, GL_UNSIGNED_BYTE, image->texels);
        });
    });
    // A failure here is the font's, not the title's: the title's own error stays as it was.
    GLenum error = context->error;
    context->error = titleError;
    if (error != GL_NO_ERROR || font->texture == 0) {
        debug::output::Print("OpenGL: the text font was not made (GL error 0x%04X)\n", error);
        DestroyTextFont(font);
        return nullptr;
    }
    return font;
}

void DestroyTextFont(TextFont *font)
{
    if (font == nullptr)
        return;
    if (font->texture != 0 && CurrentContext() != nullptr)
        glDeleteTextures(1, &font->texture);
    delete font;
}

void DrawString(TextFont *font, float x, float y, const char *text, const TextStyle &style)
{
    Context *context = CurrentContext();
    if (font == nullptr || text == nullptr || context == nullptr || context->immediate.inside)
        return;
    font->vertices.clear();
    GuardAllocations([&] {
        LayOutText(text, x, y, style, font->vertices);
    });
    if (font->vertices.empty())
        return;
    const GlyphVertex *corners = font->vertices.data();
    auto count = static_cast<GLsizei>(font->vertices.size());
    InOwnState(*context, *font->saved, [&] {
        glBindTexture(GL_TEXTURE_2D, font->texture);
        glEnable(GL_TEXTURE_2D);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
        glVertexPointer(2, GL_FLOAT, sizeof(GlyphVertex), &corners->x);
        glTexCoordPointer(2, GL_FLOAT, sizeof(GlyphVertex), &corners->u);
        glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(GlyphVertex), corners->color);
        glDrawArrays(GL_QUADS, 0, count);
    });
}

void PrintStringArguments(TextFont *font, float x, float y, const TextStyle &style, const char *format, va_list arguments)
{
    char text[PRINT_BYTES];
    std::vsnprintf(text, sizeof(text), format, arguments);
    DrawString(font, x, y, text, style);
}

void PrintString(TextFont *font, float x, float y, const TextStyle &style, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    PrintStringArguments(font, x, y, style, format, arguments);
    va_end(arguments);
}

}  // namespace xodk::graphics::gl
