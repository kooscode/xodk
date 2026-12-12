// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// TrueType and OpenType fonts loaded with FreeType (third_party/freetype, the SDK's bundled copy) into an atlas of
// glyphs the canvas draws (canvas.hpp, LoadFont). Each glyph is drawn at the screen's own resolution, so text is one
// texel a pixel; the canvas places them by FreeType's metrics (its bitmap's left and top from the pen, its advance).

#include <xodk/graphics/canvas.hpp>

#include "graphics/canvas/loaded_fonts.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>
#include <xodk/debug/output.hpp>

#include <ft2build.h>
#include FT_FREETYPE_H

namespace xodk::graphics::canvas {

namespace {

// The atlas's width in texels; rows of glyphs fill it down, a texel of space around each.
constexpr int ATLAS_WIDTH = 512;
constexpr int GLYPH_SPACE = 1;

// FreeType's library, made at the first load and kept.
FT_Library library = nullptr;

// FreeType's 26.6 fixed point as a float.
float FromFixed(FT_Pos value)
{
    return static_cast<float>(value) / 64.0f;
}

}  // namespace

std::optional<Font> LoadFont(const void *data, size_t bytes, float height)
{
    if (data == nullptr || bytes == 0 || height <= 0)
        return std::nullopt;
    if (library == nullptr && FT_Init_FreeType(&library) != 0) {
        debug::output::Print("canvas: FreeType did not start\n");
        library = nullptr;
        return std::nullopt;
    }
    FT_Face face = nullptr;
    if (FT_New_Memory_Face(library, static_cast<const FT_Byte *>(data), static_cast<FT_Long>(bytes), 0, &face) != 0) {
        debug::output::Print("canvas: the data is not a font FreeType reads\n");
        return std::nullopt;
    }
    float pixelsPerUnit = GetPixelsPerUnit();
    auto pixels = static_cast<FT_UInt>(std::max(1.0f, std::round(height * pixelsPerUnit)));
    if (FT_Set_Pixel_Sizes(face, 0, pixels) != 0) {
        FT_Done_Face(face);
        debug::output::Print("canvas: the font has no size of %u pixels\n", pixels);
        return std::nullopt;
    }

    // Each glyph rendered as coverage and placed on rows of the atlas; the atlas grows down as rows are added.
    LoadedFont font{};
    font.pixelsPerUnit = pixelsPerUnit;
    font.ascent = FromFixed(face->size->metrics.ascender) / pixelsPerUnit;
    font.height = FromFixed(face->size->metrics.ascender - face->size->metrics.descender) / pixelsPerUnit;
    std::vector<uint8_t> coverage;
    int atlasHeight = 0;
    int penX = GLYPH_SPACE;
    int penY = GLYPH_SPACE;
    int rowHeight = 0;
    for (uint32_t character = FIRST_LOADED_CHARACTER; character <= LAST_LOADED_CHARACTER; character++) {
        LoadedGlyph &glyph = font.glyphs[character - FIRST_LOADED_CHARACTER];
        if (FT_Load_Char(face, character, FT_LOAD_RENDER) != 0)
            continue;
        const FT_Bitmap &bitmap = face->glyph->bitmap;
        int width = static_cast<int>(bitmap.width);
        int rows = static_cast<int>(bitmap.rows);
        if (penX + width + GLYPH_SPACE > ATLAS_WIDTH) {
            penX = GLYPH_SPACE;
            penY += rowHeight + GLYPH_SPACE;
            rowHeight = 0;
        }
        if (penY + rows + GLYPH_SPACE > atlasHeight) {
            atlasHeight = penY + rows + GLYPH_SPACE;
            coverage.resize(static_cast<size_t>(ATLAS_WIDTH) * atlasHeight, 0);
        }
        for (int row = 0; row < rows; row++) {
            for (int column = 0; column < width; column++)
                coverage[static_cast<size_t>(penY + row) * ATLAS_WIDTH + penX + column] = bitmap.buffer[row * bitmap.pitch + column];
        }
        glyph = LoadedGlyph{static_cast<float>(penX), static_cast<float>(penY), static_cast<float>(width), static_cast<float>(rows),
                            static_cast<float>(face->glyph->bitmap_left), static_cast<float>(face->glyph->bitmap_top), FromFixed(face->glyph->advance.x)};
        penX += width + GLYPH_SPACE;
        rowHeight = std::max(rowHeight, rows);
    }
    FT_Done_Face(face);
    if (atlasHeight == 0)
        atlasHeight = 1;

    // White texels whose alpha is the coverage, so the text's colour modulates them.
    std::vector<uint32_t> texels(static_cast<size_t>(ATLAS_WIDTH) * atlasHeight, 0);
    for (size_t index = 0; index < coverage.size(); index++)
        texels[index] = (static_cast<uint32_t>(coverage[index]) << 24) | 0x00FFFFFF;
    font.atlas = CreateTexture(ATLAS_WIDTH, atlasHeight, texels.data(), Filter::LINEAR);
    if (font.atlas == nullptr) {
        debug::output::Print("canvas: no GPU memory for a font's %d x %d glyphs\n", ATLAS_WIDTH, atlasHeight);
        return std::nullopt;
    }
    std::optional<Font> added = AddLoadedFont(font);
    if (!added)
        DestroyTexture(font.atlas);
    return added;
}

std::optional<Font> LoadFontFile(const char *path, float height)
{
    std::FILE *file = std::fopen(path, "rb");
    if (file == nullptr) {
        debug::output::Print("canvas: cannot open the font %s\n", path);
        return std::nullopt;
    }
    std::vector<uint8_t> data;
    uint8_t buffer[16 * 1024];
    for (size_t read = std::fread(buffer, 1, sizeof(buffer), file); read > 0; read = std::fread(buffer, 1, sizeof(buffer), file))
        data.insert(data.end(), buffer, buffer + read);
    std::fclose(file);
    return LoadFont(data.data(), data.size(), height);
}

}  // namespace xodk::graphics::canvas
