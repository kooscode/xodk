// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Bitmap fonts (<xodk/graphics/canvas.hpp>): a title's own picture of glyphs with a table of where each one is, kept as
// a loaded font whose atlas is the picture. No FreeType is involved.

#include <algorithm>
#include <xodk/debug/output.hpp>
#include "graphics/canvas/loaded_fonts.h"
#include "graphics/canvas/textures.h"

namespace xodk::graphics::canvas {

std::optional<Font> AddBitmapFont(Texture *atlas, int pictureWidth, int pictureHeight, const BitmapFont &bitmap, float height)
{
    if (atlas == nullptr)
        return std::nullopt;
    if (bitmap.glyphs == nullptr || bitmap.glyphCount <= 0 || bitmap.glyphHeight <= 0 || height <= 0) {
        DestroyTexture(atlas);
        return std::nullopt;
    }

    // The picture's texels stand for output pixels: the scale from one to the other is the font's own.
    LoadedFont font{};
    font.pixelsPerUnit = static_cast<float>(bitmap.glyphHeight) / height;
    font.ascent = height;
    font.height = height;
    auto glyphHeight = static_cast<float>(bitmap.glyphHeight);
    for (uint32_t character = FIRST_LOADED_CHARACTER; character <= LAST_LOADED_CHARACTER; character++) {
        LoadedGlyph &glyph = font.glyphs[character - FIRST_LOADED_CHARACTER];
        glyph = LoadedGlyph{0, 0, 0, 0, 0, glyphHeight, static_cast<float>(bitmap.spaceWidth)};
        if (character < bitmap.firstCharacter || character - bitmap.firstCharacter >= static_cast<uint32_t>(bitmap.glyphCount))
            continue;
        const BitmapGlyph &source = bitmap.glyphs[character - bitmap.firstCharacter];
        bool inPicture = source.x + source.width <= pictureWidth && source.y + bitmap.glyphHeight <= pictureHeight;
        if (source.width == 0 || !inPicture)
            continue;
        glyph.x = static_cast<float>(source.x);
        glyph.y = static_cast<float>(source.y);
        glyph.width = static_cast<float>(source.width);
        glyph.height = glyphHeight;
        glyph.advance = static_cast<float>(source.width + bitmap.gap);
    }
    font.atlas = atlas;
    std::optional<Font> added = AddLoadedFont(font);
    if (!added)
        DestroyTexture(atlas);
    return added;
}

std::optional<Font> LoadBitmapFont(const BitmapFont &bitmap, float height)
{
    if (bitmap.compressedPicture != nullptr) {
        image::CompressedImageView picture = image::ViewOf(*bitmap.compressedPicture);
        return AddBitmapFont(MakeCompressedTexture(picture), static_cast<int>(picture.width), static_cast<int>(picture.height), bitmap, height);
    }
    if (bitmap.pixels == nullptr || bitmap.width <= 0 || bitmap.height <= 0)
        return std::nullopt;
    Texture *atlas = CreateTexture(bitmap.width, bitmap.height, bitmap.pixels, Filter::LINEAR);
    if (atlas == nullptr)
        debug::output::Print("canvas: no GPU memory for a bitmap font's %d x %d picture\n", bitmap.width, bitmap.height);
    return AddBitmapFont(atlas, bitmap.width, bitmap.height, bitmap, height);
}

}  // namespace xodk::graphics::canvas
