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
#include <new>
#include <string>
#include <unordered_map>
#include <vector>
#include <xodk/debug/output.hpp>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_ADVANCES_H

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
    font.sizePixels = static_cast<float>(pixels);
    font.ascent = FromFixed(face->size->metrics.ascender) / pixelsPerUnit;
    font.height = FromFixed(face->size->metrics.ascender - face->size->metrics.descender) / pixelsPerUnit;
    std::vector<uint8_t> coverage;
    int atlasHeight = 0;
    int penX = GLYPH_SPACE;
    int penY = GLYPH_SPACE;
    int rowHeight = 0;
    // Renders character's glyph into the atlas; false when the font has none.
    auto place = [&](uint32_t character, LoadedGlyph &glyph) {
        if (FT_Load_Char(face, character, FT_LOAD_RENDER) != 0)
            return false;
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
        return true;
    };
    for (uint32_t character = FIRST_LOADED_CHARACTER; character <= LAST_LOADED_CHARACTER; character++)
        static_cast<void>(place(character, font.glyphs[character - FIRST_LOADED_CHARACTER]));
    // Past Latin-1, only the characters the font has (a font without Greek takes no room for it).
    for (const CharacterRange &range : EXTRA_CHARACTER_RANGES) {
        for (uint32_t character = range.first; character <= range.last; character++) {
            LoadedGlyph glyph{};
            if (FT_Get_Char_Index(face, character) == 0 || !place(character, glyph))
                continue;
            font.extraCharacters.push_back(character);
            font.extraGlyphs.push_back(glyph);
        }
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

// --- Fallback glyphs made on demand

struct FallbackGlyphs {
    std::string path;
    FT_UInt pixels = 0;
    int capacity = 0;
    // Opening the file failed: it is not tried again.
    bool failed = false;
    FT_Face face = nullptr;
    // The atlas: cells of cellSize pixels, columns a row, one glyph each with a pixel of space around it.
    Texture *atlas = nullptr;
    int cellSize = 0;
    int columns = 0;
    struct Slot {
        uint32_t character = 0;
        uint32_t lastFrame = 0;
        LoadedGlyph glyph{};
    };
    std::vector<Slot> slots;
    std::unordered_map<uint32_t, int> slotOf;
    // Each character's advance in pixels as it was asked for; negative: the file has no glyph for it.
    std::unordered_map<uint32_t, float> advances;
    std::vector<uint32_t> cell;
};

namespace {

// Opens the fallback's file and makes its atlas the first time; false when either cannot be done.
bool OpenFallback(FallbackGlyphs *fallback)
{
    if (fallback->face != nullptr)
        return true;
    if (fallback->failed)
        return false;
    fallback->failed = true;
    if (FT_New_Face(library, fallback->path.c_str(), 0, &fallback->face) != 0) {
        fallback->face = nullptr;
        debug::output::Print("canvas: the fallback font %s is not a font FreeType reads\n", fallback->path.c_str());
        return false;
    }
    // A glyph of these scripts fills the em square; a quarter more holds the marks that reach past it.
    fallback->cellSize = static_cast<int>(fallback->pixels) + static_cast<int>(fallback->pixels) / 4 + 2 * GLYPH_SPACE;
    fallback->columns = std::max(1, ATLAS_WIDTH / fallback->cellSize);
    int rows = (fallback->capacity + fallback->columns - 1) / fallback->columns;
    int width = fallback->columns * fallback->cellSize;
    int height = rows * fallback->cellSize;
    std::vector<uint32_t> empty(static_cast<size_t>(width) * height, 0x00FFFFFF);
    fallback->atlas = FT_Set_Pixel_Sizes(fallback->face, 0, fallback->pixels) == 0 ? CreateTexture(width, height, empty.data(), Filter::LINEAR) : nullptr;
    if (fallback->atlas == nullptr) {
        debug::output::Print("canvas: no %d x %d atlas for the fallback font %s at %u pixels\n", width, height, fallback->path.c_str(), fallback->pixels);
        FT_Done_Face(fallback->face);
        fallback->face = nullptr;
        return false;
    }
    fallback->slots.resize(static_cast<size_t>(rows) * fallback->columns);
    fallback->cell.resize(static_cast<size_t>(fallback->cellSize) * fallback->cellSize);
    fallback->failed = false;
    return true;
}

// The slot for a new glyph: an empty one, else the one unused the longest that neither this frame nor the last drew
// (the GPU may still read last frame's); -1 when every glyph is that recent.
int ChooseSlot(const FallbackGlyphs &fallback, uint32_t frame)
{
    int chosen = -1;
    for (size_t index = 0; index < fallback.slots.size(); index++) {
        const FallbackGlyphs::Slot &slot = fallback.slots[index];
        if (slot.character == 0)
            return static_cast<int>(index);
        bool recent = slot.lastFrame + 1 >= frame;
        if (!recent && (chosen < 0 || slot.lastFrame < fallback.slots[static_cast<size_t>(chosen)].lastFrame))
            chosen = static_cast<int>(index);
    }
    return chosen;
}

// Draws character into slot's cell of the atlas; false when FreeType cannot draw it.
bool MakeGlyph(FallbackGlyphs *fallback, uint32_t character, int slotIndex)
{
    if (FT_Load_Char(fallback->face, character, FT_LOAD_RENDER) != 0)
        return false;
    const FT_GlyphSlot drawn = fallback->face->glyph;
    const FT_Bitmap &bitmap = drawn->bitmap;
    int room = fallback->cellSize - 2 * GLYPH_SPACE;
    int width = std::min(static_cast<int>(bitmap.width), room);
    int rows = std::min(static_cast<int>(bitmap.rows), room);
    std::fill(fallback->cell.begin(), fallback->cell.end(), 0x00FFFFFF);
    for (int row = 0; row < rows; row++) {
        for (int column = 0; column < width; column++) {
            fallback->cell[static_cast<size_t>(row + GLYPH_SPACE) * fallback->cellSize + column + GLYPH_SPACE] =
                (static_cast<uint32_t>(bitmap.buffer[row * bitmap.pitch + column]) << 24) | 0x00FFFFFF;
        }
    }
    int cellX = (slotIndex % fallback->columns) * fallback->cellSize;
    int cellY = (slotIndex / fallback->columns) * fallback->cellSize;
    WriteTexels(fallback->atlas, cellX, cellY, fallback->cellSize, fallback->cellSize, fallback->cell.data());
    FallbackGlyphs::Slot &slot = fallback->slots[static_cast<size_t>(slotIndex)];
    if (slot.character != 0)
        fallback->slotOf.erase(slot.character);
    slot.character = character;
    slot.glyph = LoadedGlyph{static_cast<float>(cellX + GLYPH_SPACE), static_cast<float>(cellY + GLYPH_SPACE), static_cast<float>(width),
                             static_cast<float>(rows), static_cast<float>(drawn->bitmap_left), static_cast<float>(drawn->bitmap_top),
                             FromFixed(drawn->advance.x)};
    fallback->slotOf[character] = slotIndex;
    return true;
}

// LoadedFont::findFallbackGlyph.
bool FindFallbackGlyph(FallbackGlyphs *fallback, uint32_t character, uint32_t frame, bool draw, FallbackGlyph *found)
{
    auto known = fallback->advances.find(character);
    if (known != fallback->advances.end() && known->second < 0)
        return false;
    if (!OpenFallback(fallback))
        return false;
    if (known == fallback->advances.end()) {
        FT_Fixed advance = 0;
        bool has = FT_Get_Char_Index(fallback->face, character) != 0 &&
                   FT_Get_Advance(fallback->face, FT_Get_Char_Index(fallback->face, character), FT_LOAD_DEFAULT, &advance) == 0;
        // FT_Get_Advance gives 16.16 pixels.
        known = fallback->advances.emplace(character, has ? static_cast<float>(advance) / 65536.0f : -1.0f).first;
        if (!has)
            return false;
    }
    *found = FallbackGlyph{nullptr, LoadedGlyph{0, 0, 0, 0, 0, 0, known->second}};
    if (!draw)
        return true;
    auto placed = fallback->slotOf.find(character);
    int slotIndex = placed != fallback->slotOf.end() ? placed->second : ChooseSlot(*fallback, frame);
    if (slotIndex < 0 || (placed == fallback->slotOf.end() && !MakeGlyph(fallback, character, slotIndex)))
        return false;
    FallbackGlyphs::Slot &slot = fallback->slots[static_cast<size_t>(slotIndex)];
    slot.lastFrame = frame;
    *found = FallbackGlyph{fallback->atlas, slot.glyph};
    return true;
}

// LoadedFont::freeFallbackGlyphs.
void FreeFallbackGlyphs(FallbackGlyphs *fallback)
{
    if (fallback->face != nullptr)
        FT_Done_Face(fallback->face);
    DestroyTexture(fallback->atlas);
    delete fallback;
}

}  // namespace

bool SetFallbackFontFile(Font font, const char *path, int glyphCapacity)
{
    LoadedFont *loaded = FindLoadedFontToChange(font);
    if (loaded == nullptr || path == nullptr || glyphCapacity <= 0 || library == nullptr)
        return false;
    auto *fallback = new (std::nothrow) FallbackGlyphs;
    if (fallback == nullptr)
        return false;
    fallback->path = path;
    fallback->capacity = glyphCapacity;
    float size = loaded->sizePixels > 0 ? loaded->sizePixels : loaded->height * loaded->pixelsPerUnit;
    fallback->pixels = static_cast<FT_UInt>(std::max(1.0f, std::round(size)));
    if (loaded->fallback != nullptr)
        loaded->freeFallbackGlyphs(loaded->fallback);
    loaded->fallback = fallback;
    loaded->findFallbackGlyph = FindFallbackGlyph;
    loaded->freeFallbackGlyphs = FreeFallbackGlyphs;
    return true;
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
