// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Stress test of the canvas's vertex memory (<xodk/graphics/canvas.hpp>) in xemu or on a console: frames of several
// hundred small draws in alternating vertex layouts, each filling one cell of a grid with a colour of its own, are
// read back (canvas::ReadFrame) and every cell is checked. A draw whose vertices the GPU read from anything but what
// the canvas wrote shows as a cell in the wrong colour. While it draws, the title allocates and frees large blocks, as
// a title that loads does: every such change of the page tables flushes xemu's address translations, which is when
// xemu 0.8.136 missed writes to a vertex page it was copying for draws already sent (21 of the 2 500 frames read in
// 5 000 came out wrong, the first at frame 350, before the canvas kept such pages unwritten). Each check prints
//     canvas_vertex_pages: PASS|FAIL <check> (<detail>)
// then "canvas_vertex_pages: done, P passed, F failed". A console takes 13 minutes over the frames it reads back, so a
// line every 100 frames says how far the run is.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <utility>
#include <vector>
#include <xodk.hpp>

namespace canvas = xodk::graphics::canvas;

namespace {

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    std::printf("canvas_vertex_pages: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

// The grid: cells of CELL output pixels, as many as fit a 1280 x 720 output (fewer are used on a smaller one).
constexpr int CELL = 40;
constexpr int COLUMNS = 32;
constexpr int ROWS = 18;
constexpr int CELLS = COLUMNS * ROWS;
constexpr int TEXTURES = 16;
constexpr int TEXTURE_SIZE = 16;
// The frames drawn, the frames between two that are read back, and the draws between two allocations.
constexpr int FRAMES = 2000;
constexpr int READ_EVERY = 2;
constexpr int PROGRESS_EVERY = 100;  // frames between progress lines: under a minute on a console, where a read takes 0.8 s
constexpr int ALLOCATE_EVERY = 16;
constexpr size_t ALLOCATION_BYTES = 512 * 1024;
constexpr canvas::Colour WHITE{1, 1, 1, 1};

uint32_t seed = 0x1234567;

uint32_t Random()
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

uint32_t RandomColour()
{
    return 0xFF000000 | (Random() & 0x00FFFFFF);
}

canvas::Colour ColourOf(uint32_t pixel)
{
    return canvas::Colour{static_cast<float>((pixel >> 16) & 0xFF) / 255.0f, static_cast<float>((pixel >> 8) & 0xFF) / 255.0f,
                          static_cast<float>(pixel & 0xFF) / 255.0f, 1.0f};
}

// Whether two pixels are the same colour, a step of rounding in each channel apart at most.
bool IsNear(uint32_t first, uint32_t second)
{
    for (int shift = 0; shift < 24; shift += 8) {
        int difference = static_cast<int>((first >> shift) & 0xFF) - static_cast<int>((second >> shift) & 0xFF);
        if (difference > 2 || difference < -2)
            return false;
    }
    return true;
}

struct SolidTexture {
    canvas::Texture *texture = nullptr;
    uint32_t colour = 0;
};

enum class Kind : uint8_t {
    FILLED_RECTANGLE,   // a quad of colour vertices
    COLOUR_TRIANGLES,   // two triangles of colour vertices
    TEXTURE,            // a quad of textured vertices
    TEXTURED_GEOMETRY,  // the same through DrawGeometry
};

// One cell filled in colour by a draw of kind; the textured kinds draw solid, whose colour it is.
void DrawCell(int cell, Kind kind, uint32_t colour, const SolidTexture &solid)
{
    auto x = static_cast<float>((cell % COLUMNS) * CELL);
    auto y = static_cast<float>((cell / COLUMNS) * CELL);
    canvas::Rect area{x, y, CELL, CELL};
    if (kind == Kind::FILLED_RECTANGLE) {
        canvas::FillRects(&area, 1, ColourOf(colour), canvas::Blend::NONE);
        return;
    }
    if (kind == Kind::TEXTURE) {
        canvas::DrawTexture(solid.texture, area, WHITE, canvas::Blend::NONE);
        return;
    }
    bool textured = kind == Kind::TEXTURED_GEOMETRY;
    canvas::Colour tint = textured ? WHITE : ColourOf(colour);
    const canvas::Vertex vertices[4] = {{{x, y}, tint, {0.5f, 0.5f}},
                                        {{x + CELL, y}, tint, {0.5f, 0.5f}},
                                        {{x + CELL, y + CELL}, tint, {0.5f, 0.5f}},
                                        {{x, y + CELL}, tint, {0.5f, 0.5f}}};
    // The quad's own order for the textured kind; another for the triangles, so they stay triangles.
    static constexpr int QUAD[6] = {0, 1, 2, 0, 2, 3};
    static constexpr int TRIANGLES[6] = {0, 1, 3, 1, 2, 3};
    canvas::DrawGeometry(textured ? solid.texture : nullptr, vertices, 4, textured ? QUAD : TRIANGLES, 6, canvas::Blend::BLEND);
}

// What a frame's read found: the cells whose pixels are not the colour drawn, and the first of them.
struct FrameResult {
    int wrongCells = 0;
    int firstCell = -1;
    uint32_t expected = 0;
    uint32_t found = 0;
};

FrameResult CheckFrame(const std::vector<uint32_t> &pixels, int width, int columns, int rows, const uint32_t *expected)
{
    // The cell's middle and a point near each corner.
    static constexpr int POINTS[5][2] = {{20, 20}, {3, 3}, {36, 3}, {3, 36}, {36, 36}};
    FrameResult result;
    for (int cell = 0; cell < CELLS; cell++) {
        if (cell % COLUMNS >= columns || cell / COLUMNS >= rows)
            continue;
        int x = (cell % COLUMNS) * CELL;
        int y = (cell / COLUMNS) * CELL;
        for (const auto &point : POINTS) {
            uint32_t pixel = pixels[static_cast<size_t>(y + point[1]) * static_cast<size_t>(width) + static_cast<size_t>(x + point[0])];
            if (IsNear(pixel, expected[cell]))
                continue;
            if (result.firstCell < 0) {
                result.firstCell = cell;
                result.expected = expected[cell];
                result.found = pixel;
            }
            result.wrongCells++;
            break;
        }
    }
    return result;
}

}  // namespace

int main()
{
    std::printf("canvas_vertex_pages: start\n");
    if (!canvas::Open()) {
        std::printf("canvas_vertex_pages: FAIL the canvas opens ()\ncanvas_vertex_pages: done, 0 passed, 1 failed\n");
        return 1;
    }
    int width = canvas::GetOutputWidth();
    int height = canvas::GetOutputHeight();
    int columns = width / CELL;
    int rows = height / CELL;
    std::vector<uint32_t> pixels(static_cast<size_t>(width) * static_cast<size_t>(height));
    std::vector<uint32_t> texels(TEXTURE_SIZE * TEXTURE_SIZE);
    SolidTexture textures[TEXTURES];
    for (SolidTexture &solid : textures) {
        solid.colour = RandomColour();
        texels.assign(texels.size(), solid.colour);
        solid.texture = canvas::CreateTexture(TEXTURE_SIZE, TEXTURE_SIZE, texels.data(), canvas::Filter::LINEAR);
    }
    static uint32_t expected[CELLS];
    static int order[CELLS];
    for (int index = 0; index < CELLS; index++)
        order[index] = index;

    int wrongFrames = 0;
    int framesRead = 0;
    int firstWrongFrame = -1;
    FrameResult firstWrong;
    canvas::FrameStatistics statistics{};
    for (int frame = 0; frame < FRAMES; frame++) {
        uint32_t background = RandomColour();
        canvas::Rect all{0, 0, static_cast<float>(width), static_cast<float>(height)};
        canvas::FillRects(&all, 1, ColourOf(background), canvas::Blend::NONE);
        // The cells in another order each frame, so each cell's vertices are somewhere else in the arena.
        for (int index = CELLS - 1; index > 0; index--)
            std::swap(order[index], order[Random() % static_cast<uint32_t>(index + 1)]);
        for (int index = 0; index < CELLS; index++) {
            int cell = order[index];
            if (cell % COLUMNS >= columns || cell / COLUMNS >= rows)
                continue;
            if (index % ALLOCATE_EVERY == 0) {
                // A block this large comes from the system and goes back to it: the page tables change both times.
                auto *block = static_cast<volatile char *>(std::malloc(ALLOCATION_BYTES));
                if (block != nullptr) {
                    block[0] = 1;
                    std::free(const_cast<char *>(block));
                }
            }
            auto kind = static_cast<Kind>(Random() & 3);
            const SolidTexture &solid = textures[Random() % TEXTURES];
            bool textured = kind == Kind::TEXTURE || kind == Kind::TEXTURED_GEOMETRY;
            expected[cell] = textured ? solid.colour : RandomColour();
            DrawCell(cell, kind, expected[cell], solid);
        }
        canvas::Present();
        statistics = canvas::GetFrameStatistics();
        if ((frame + 1) % PROGRESS_EVERY == 0 && frame + 1 < FRAMES)
            std::printf("canvas_vertex_pages: frame %d of %d, %d read, %d wrong\n", frame + 1, FRAMES, framesRead, wrongFrames);
        if (frame % READ_EVERY != 0 || !canvas::ReadFrame(pixels.data(), width, height))
            continue;
        framesRead++;
        FrameResult result = CheckFrame(pixels, width, columns, rows, expected);
        if (result.wrongCells != 0) {
            // A read that came before the flip is the frame before: only a second read that agrees counts.
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            if (canvas::ReadFrame(pixels.data(), width, height))
                result = CheckFrame(pixels, width, columns, rows, expected);
        }
        if (result.wrongCells == 0)
            continue;
        wrongFrames++;
        if (firstWrongFrame < 0) {
            firstWrongFrame = frame;
            firstWrong = result;
        }
    }
    char detail[200];
    if (wrongFrames == 0) {
        std::snprintf(detail, sizeof(detail), "%d frames read of %d, %d draws and %d vertices a frame", framesRead, FRAMES, statistics.draws,
                      statistics.vertices);
    } else {
        std::snprintf(detail, sizeof(detail), "%d of %d frames read are wrong; the first is frame %d: %d cells, cell %d is %08lX, drawn %08lX", wrongFrames,
                      framesRead, firstWrongFrame, firstWrong.wrongCells, firstWrong.firstCell, static_cast<unsigned long>(firstWrong.found),
                      static_cast<unsigned long>(firstWrong.expected));
    }
    Report(wrongFrames == 0, "every cell of every frame read is the colour its draw gave it", detail);
    std::printf("canvas_vertex_pages: done, %d passed, %d failed\n", passed, failed);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
