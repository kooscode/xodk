// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// bitmap_font: turns a pixel font kept as a TrueType file (each pixel a square in its outlines) into a C++ table of
// one-bit glyphs: the characters 33 to 126 and 161 to 255, then the glyph for any other character ('?'); HEIGHT rows a
// glyph, one byte a row, bit 0 the leftmost pixel. The canvas's fonts are made this way (make canvas_fonts).
//
//     bitmap_font INPUT.ttf WIDTH HEIGHT NAME OUTPUT.inc

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

namespace {

// The characters in the table, in order, then the fallback.
std::vector<int> TableCharacters()
{
    std::vector<int> characters;
    for (int character = 33; character <= 126; character++)
        characters.push_back(character);
    for (int character = 161; character <= 255; character++)
        characters.push_back(character);
    characters.push_back('?');
    return characters;
}

// The glyph of character as HEIGHT rows of bits, sampled at each pixel's centre; empty when the font lacks it.
std::vector<uint8_t> RenderGlyph(const stbtt_fontinfo &font, int character, int width, int height)
{
    std::vector<uint8_t> rows(height, 0);
    if (stbtt_FindGlyphIndex(&font, character) == 0)
        return {};
    int ascent = 0;
    int descent = 0;
    int lineGap = 0;
    stbtt_GetFontVMetrics(&font, &ascent, &descent, &lineGap);
    const float scale = static_cast<float>(height) / static_cast<float>(ascent - descent);
    // Four times the size, so a pixel's centre is read from the middle of a 4 x 4 block, clear of the anti-aliased edges.
    constexpr int OVERSAMPLE = 4;
    const float bigScale = scale * OVERSAMPLE;
    const int bigWidth = width * OVERSAMPLE;
    const int bigHeight = height * OVERSAMPLE;
    std::vector<uint8_t> pixels(static_cast<size_t>(bigWidth) * bigHeight, 0);
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    stbtt_GetCodepointBitmapBox(&font, character, bigScale, bigScale, &x0, &y0, &x1, &y1);
    const int baseline = static_cast<int>(static_cast<float>(ascent) * bigScale + 0.5f);
    const int left = x0;
    const int top = baseline + y0;
    if (x1 > x0 && y1 > y0) {
        std::vector<uint8_t> glyph(static_cast<size_t>(x1 - x0) * (y1 - y0), 0);
        stbtt_MakeCodepointBitmap(&font, glyph.data(), x1 - x0, y1 - y0, x1 - x0, bigScale, bigScale, character);
        for (int y = 0; y < y1 - y0; y++) {
            for (int x = 0; x < x1 - x0; x++) {
                const int bigX = left + x;
                const int bigY = top + y;
                if (bigX >= 0 && bigX < bigWidth && bigY >= 0 && bigY < bigHeight)
                    pixels[static_cast<size_t>(bigY) * bigWidth + bigX] = glyph[static_cast<size_t>(y) * (x1 - x0) + x];
            }
        }
    }
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            const int sampleX = x * OVERSAMPLE + OVERSAMPLE / 2;
            const int sampleY = y * OVERSAMPLE + OVERSAMPLE / 2;
            if (pixels[static_cast<size_t>(sampleY) * bigWidth + sampleX] >= 128)
                rows[y] |= static_cast<uint8_t>(1 << x);
        }
    }
    return rows;
}

}  // namespace

int main(int argumentCount, char **arguments)
{
    if (argumentCount != 6) {
        std::fprintf(stderr, "usage: bitmap_font INPUT.ttf WIDTH HEIGHT NAME OUTPUT.inc\n");
        return 2;
    }
    std::ifstream input(arguments[1], std::ios::binary);
    const std::vector<unsigned char> data((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    stbtt_fontinfo font;
    if (data.empty() || !stbtt_InitFont(&font, data.data(), stbtt_GetFontOffsetForIndex(data.data(), 0))) {
        std::fprintf(stderr, "bitmap_font: cannot read %s\n", arguments[1]);
        return 1;
    }
    const int width = std::stoi(arguments[2]);
    const int height = std::stoi(arguments[3]);
    if (width < 1 || width > 8 || height < 1) {
        std::fprintf(stderr, "bitmap_font: glyphs must be 1 to 8 pixels wide\n");
        return 2;
    }
    const std::string name = arguments[4];
    const std::vector<int> characters = TableCharacters();
    const std::vector<uint8_t> fallback = RenderGlyph(font, '?', width, height);
    std::string table;
    int column = 0;
    for (int character : characters) {
        std::vector<uint8_t> rows = RenderGlyph(font, character, width, height);
        if (rows.empty())
            rows = fallback;
        for (uint8_t row : rows) {
            char text[8];
            std::snprintf(text, sizeof(text), "0x%02x,", row);
            table += column == 0 ? "    " : " ";
            table += text;
            if (++column == 16) {
                table += "\n";
                column = 0;
            }
        }
    }
    if (column != 0)
        table += "\n";
    std::FILE *output = std::fopen(arguments[5], "w");
    if (output == nullptr) {
        std::fprintf(stderr, "bitmap_font: cannot write %s\n", arguments[5]);
        return 1;
    }
    std::fprintf(output,
                 "// SPDX-License-Identifier: CC0-1.0\n"
                 "// SPDX-FileCopyrightText: 2009-2019 Jayvee Enaguas (HarvettFox96)\n"
                 "\n"
                 "// Generated by tools/bitmap_font (make canvas_fonts) from the Modern DOS %d x %d font (third_party/modern_dos): the glyphs of\n"
                 "// characters 33 to 126 and 161 to 255, then the glyph for any other character ('?'); %d rows each, bit 0 the\n"
                 "// leftmost pixel. A character the font lacks has the '?' glyph.\n"
                 "\n"
                 "constexpr int %s_GLYPHS = %zu;\n"
                 "constexpr int %s_HEIGHT = %d;\n"
                 "\n"
                 "constexpr uint8_t %s[%s_GLYPHS * %s_HEIGHT] = {\n%s};\n",
                 width, height, height, name.c_str(), characters.size(), name.c_str(), height, name.c_str(), name.c_str(),
                 name.c_str(), table.c_str());
    std::fclose(output);
    return 0;
}
