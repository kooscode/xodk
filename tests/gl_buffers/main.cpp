// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The OpenGL vertex path tests on the native context API: the same grid of coloured quads drawn by immediate mode,
// client arrays (glDrawArrays, glDrawElements, glDrawRangeElements, glMultiDrawArrays, glInterleavedArrays), buffer
// objects (with glBufferSubData and glMapBuffer), display lists, and arrays of every type GL converts (GL_DOUBLE,
// GL_INT, GL_SHORT, GL_BYTE, GL_FIXED, three-byte colours) must give the same image, pixel for pixel; every primitive
// mode drawn from arrays matches immediate mode; draws at and beyond vertex index 65535 (the NV2A rejects indices above
// it) match immediate mode; a draw larger than the staging ring splits; and each path's frame rate on a heavy scene is
// logged. Each check prints "gl_buffers: PASS ..." or "gl_buffers: FAIL ..." to the debug output; the title then keeps
// drawing the grid. While the checks run the display shows the status screen (tests/common/test_status.hpp) in place of
// the GPU's frames; the frames drawn afterwards carry the status's name, counts and verdict at the top.

#include <GL/gl.h>
#include <GL/glext.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <xodk.hpp>
#include <vector>

#include "test_status.hpp"

namespace status = tests::status;
using namespace xodk::graphics;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

int passed = 0;
int failed = 0;

void Report(bool ok, const char *check, const char *detail = "")
{
    if (ok)
        passed++;
    else
        failed++;
    status::Report(ok ? status::Verdict::PASS : status::Verdict::FAIL, "gl_buffers: %s %s (%s)\n", ok ? "PASS" : "FAIL", check, detail);
}

// --- The grid: COLUMNS x ROWS quads of 14 pixels, 16 apart, each of one colour, as two triangles each

constexpr int COLUMNS = 32;
constexpr int ROWS = 24;
constexpr int QUADS = COLUMNS * ROWS;
constexpr int VERTICES = QUADS * 6;

struct Vertex {
    float position[3];
    uint8_t color[4];
};

std::vector<Vertex> gridVertices;
std::vector<uint16_t> gridIndices;
// The four corners of each quad, for the indexed draws.
std::vector<Vertex> gridCorners;

void BuildGrid()
{
    for (int row = 0; row < ROWS; row++) {
        for (int column = 0; column < COLUMNS; column++) {
            auto x = static_cast<float>(column * 16 + 32);
            auto y = static_cast<float>(row * 16 + 32);
            Vertex corners[4] = {{{x, y, 0}, {}}, {{x + 14, y, 0}, {}}, {{x + 14, y + 14, 0}, {}}, {{x, y + 14, 0}, {}}};
            for (Vertex &corner : corners) {
                corner.color[0] = static_cast<uint8_t>(column * 8);
                corner.color[1] = static_cast<uint8_t>(row * 10);
                corner.color[2] = 160;
                corner.color[3] = 255;
            }
            const int order[6] = {0, 1, 2, 0, 2, 3};
            auto base = static_cast<uint16_t>(gridCorners.size());
            for (int index : order) {
                gridVertices.push_back(corners[index]);
                gridIndices.push_back(static_cast<uint16_t>(base + index));
            }
            gridCorners.insert(gridCorners.end(), corners, corners + 4);
        }
    }
}

// A projection of window coordinates (x 0 to 640, y 0 to 480 up), cleared to dark grey.
void BeginScene()
{
    glViewport(0, 0, WIDTH, HEIGHT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, WIDTH, 0.0, HEIGHT, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void DisableArrays()
{
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

// An FNV-1a hash of the scene's pixels (read with glReadPixels, which waits for the GPU).
uint32_t HashScene()
{
    static std::vector<uint8_t> pixels(static_cast<size_t>(WIDTH) * HEIGHT * 4);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    uint32_t hash = 2166136261u;
    for (uint8_t byte : pixels) {
        hash ^= byte;
        hash *= 16777619u;
    }
    return hash;
}

uint32_t reference = 0;

// Draws the grid with draw (after clearing) and checks the image against immediate mode's.
template <typename Draw>
void CheckPath(const char *path, Draw draw)
{
    BeginScene();
    draw();
    DisableArrays();
    uint32_t hash = HashScene();
    char detail[64];
    std::snprintf(detail, sizeof(detail), "hash %08X, immediate mode %08X", hash, reference);
    char check[96];
    std::snprintf(check, sizeof(check), "%s draws the same image", path);
    Report(hash == reference, check, detail);
}

// --- The paths

void DrawImmediate()
{
    glBegin(GL_TRIANGLES);
    for (const Vertex &vertex : gridVertices) {
        glColor4ubv(vertex.color);
        glVertex3fv(vertex.position);
    }
    glEnd();
}

void PointAtClientArrays(const Vertex *vertices)
{
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof(Vertex), vertices->position);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), vertices->color);
}

void DrawClientArrays()
{
    PointAtClientArrays(gridVertices.data());
    glDrawArrays(GL_TRIANGLES, 0, VERTICES);
}

void DrawClientElements()
{
    PointAtClientArrays(gridCorners.data());
    glDrawElements(GL_TRIANGLES, VERTICES, GL_UNSIGNED_SHORT, gridIndices.data());
}

void DrawClientRangeElements()
{
    PointAtClientArrays(gridCorners.data());
    glDrawRangeElements(GL_TRIANGLES, 0, static_cast<GLuint>(gridCorners.size() - 1), VERTICES, GL_UNSIGNED_SHORT, gridIndices.data());
}

void DrawMultiArrays()
{
    PointAtClientArrays(gridVertices.data());
    // One draw per row.
    std::vector<GLint> firsts;
    std::vector<GLsizei> counts;
    for (int row = 0; row < ROWS; row++) {
        firsts.push_back(row * COLUMNS * 6);
        counts.push_back(COLUMNS * 6);
    }
    glMultiDrawArrays(GL_TRIANGLES, firsts.data(), counts.data(), ROWS);
}

void DrawInterleaved()
{
    // GL_C4UB_V3F is colour bytes then three floats: built from the grid.
    static std::vector<uint8_t> interleaved;
    if (interleaved.empty()) {
        for (const Vertex &vertex : gridVertices) {
            interleaved.insert(interleaved.end(), vertex.color, vertex.color + 4);
            const auto *position = reinterpret_cast<const uint8_t *>(vertex.position);
            interleaved.insert(interleaved.end(), position, position + sizeof(vertex.position));
        }
    }
    glInterleavedArrays(GL_C4UB_V3F, 0, interleaved.data());
    glDrawArrays(GL_TRIANGLES, 0, VERTICES);
}

// The corners' positions padded to 16 bytes and their colours in an array of their own, as titles that keep vectors in
// four floats lay them out (each array is copied for the draw as one block, padding and all).
std::vector<float> paddedPositions;
std::vector<uint8_t> separateColors;
// The same colours, inverted, in another array.
std::vector<uint8_t> invertedColors;

void BuildSeparateArrays()
{
    for (const Vertex &corner : gridCorners) {
        paddedPositions.insert(paddedPositions.end(), {corner.position[0], corner.position[1], corner.position[2], 0.0f});
        separateColors.insert(separateColors.end(), corner.color, corner.color + 4);
        invertedColors.insert(invertedColors.end(), {static_cast<uint8_t>(255 - corner.color[0]), static_cast<uint8_t>(255 - corner.color[1]),
                                                     static_cast<uint8_t>(255 - corner.color[2]), 255});
    }
}

void PointAtSeparateArrays(const std::vector<uint8_t> &colors)
{
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 16, paddedPositions.data());
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, colors.data());
}

void DrawSeparateRange()
{
    glDrawRangeElements(GL_TRIANGLES, 0, static_cast<GLuint>(gridCorners.size() - 1), VERTICES, GL_UNSIGNED_SHORT, gridIndices.data());
}

void DrawSeparateArrays()
{
    PointAtSeparateArrays(separateColors);
    DrawSeparateRange();
}

// Three draws of the same arrays inside glLockArraysEXT give the same image as unlocked draws.
void DrawLockedPasses()
{
    PointAtSeparateArrays(separateColors);
    glLockArraysEXT(0, static_cast<GLsizei>(gridCorners.size()));
    for (int pass = 0; pass < 3; pass++)
        DrawSeparateRange();
    glUnlockArraysEXT();
}

// Inside one lock, a draw after the colour array was pointed elsewhere reads the new array, not the earlier copy.
void DrawLockedThenRepointed()
{
    PointAtSeparateArrays(separateColors);
    glLockArraysEXT(0, static_cast<GLsizei>(gridCorners.size()));
    DrawSeparateRange();
    PointAtSeparateArrays(invertedColors);
    DrawSeparateRange();
    glUnlockArraysEXT();
}

// A multi-pass renderer's arrays (a shader's stages): the positions locked with glLockArraysEXT, then the colours
// enabled and written again into one buffer for each pass, pointed at the same address each time. Only arrays enabled
// at the lock are locked (EXT_compiled_vertex_array), so each pass must read its own colours. Float colours, as the
// GPU reads them as they are: such arrays are copied in blocks a locked draw can reuse (byte RGBA ones are converted).
std::vector<float> passPositions;
std::vector<float> passColors;

void DrawPassesRefillingColors(bool locked)
{
    if (passPositions.empty()) {
        for (const Vertex &vertex : gridVertices)
            passPositions.insert(passPositions.end(), vertex.position, vertex.position + 3);
        passColors.resize(gridVertices.size() * 4);
    }
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, passPositions.data());
    if (locked)
        glLockArraysEXT(0, VERTICES);
    glEnableClientState(GL_COLOR_ARRAY);
    for (int pass = 0; pass < 2; pass++) {
        for (size_t index = 0; index < gridVertices.size(); index++) {
            for (int channel = 0; channel < 4; channel++) {
                uint8_t value = gridVertices[index].color[channel];
                passColors[index * 4 + channel] = static_cast<float>(pass == 0 || channel == 3 ? value : 255 - value) / 255.0f;
            }
        }
        glColorPointer(4, GL_FLOAT, 0, passColors.data());
        glDrawArrays(GL_TRIANGLES, 0, VERTICES);
    }
    if (locked)
        glUnlockArraysEXT();
}

GLuint vertexBuffer = 0;
GLuint cornerBuffer = 0;
GLuint indexBuffer = 0;

void MakeBuffers()
{
    glGenBuffers(1, &vertexBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, vertexBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(gridVertices.size() * sizeof(Vertex)), gridVertices.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &cornerBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, cornerBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(gridCorners.size() * sizeof(Vertex)), gridCorners.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &indexBuffer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexBuffer);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(gridIndices.size() * sizeof(uint16_t)), gridIndices.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

// The arrays from buffer (offsets of a Vertex).
void PointAtBuffer(GLuint buffer)
{
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, position)));
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, color)));
}

void DrawBufferArrays()
{
    PointAtBuffer(vertexBuffer);
    glDrawArrays(GL_TRIANGLES, 0, VERTICES);
}

void DrawBufferElements()
{
    PointAtBuffer(cornerBuffer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexBuffer);
    glDrawElements(GL_TRIANGLES, VERTICES, GL_UNSIGNED_SHORT, nullptr);
}

// The grid drawn from a buffer of the wrong colours, then rewritten with glMapBuffer while the GPU may still read it,
// then drawn again over the first (the second draw must see the new data).
void DrawMappedBuffer()
{
    static GLuint buffer = 0;
    if (buffer == 0)
        glGenBuffers(1, &buffer);
    std::vector<Vertex> wrong(gridVertices);
    for (Vertex &vertex : wrong)
        vertex.color[2] = 0;
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(wrong.size() * sizeof(Vertex)), wrong.data(), GL_DYNAMIC_DRAW);
    PointAtBuffer(buffer);
    glDrawArrays(GL_TRIANGLES, 0, VERTICES);
    void *mapped = glMapBuffer(GL_ARRAY_BUFFER, GL_WRITE_ONLY);
    if (mapped != nullptr)
        std::memcpy(mapped, gridVertices.data(), gridVertices.size() * sizeof(Vertex));
    glUnmapBuffer(GL_ARRAY_BUFFER);
    glDrawArrays(GL_TRIANGLES, 0, VERTICES);
}

// The same with glBufferSubData of half the buffer, then the other half.
// ARB_map_buffer_range: the grid streamed through a buffer smaller than it, CHUNK vertices a draw, each chunk written
// after the last with an unsynchronized map, and the buffer invalidated (renamed) whenever the next chunk does not fit.
constexpr int CHUNK = 384;
constexpr GLsizeiptr STREAM_BYTES = 16 * 1024;

void DrawStreamedChunks()
{
    static GLuint buffer = 0;
    if (buffer == 0) {
        glGenBuffers(1, &buffer);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glBufferData(GL_ARRAY_BUFFER, STREAM_BYTES, nullptr, GL_STREAM_DRAW);
    }
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    GLintptr offset = 0;
    for (int first = 0; first < VERTICES; first += CHUNK) {
        auto bytes = static_cast<GLsizeiptr>(CHUNK * sizeof(Vertex));
        GLbitfield access = GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT;
        if (first == 0 || offset + bytes > STREAM_BYTES) {
            offset = 0;
            access = GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT;
        }
        void *written = glMapBufferRange(GL_ARRAY_BUFFER, offset, bytes, access);
        if (written == nullptr)
            return;
        std::memcpy(written, &gridVertices[static_cast<size_t>(first)], static_cast<size_t>(bytes));
        glUnmapBuffer(GL_ARRAY_BUFFER);
        glVertexPointer(3, GL_FLOAT, sizeof(Vertex), reinterpret_cast<const void *>(offset + static_cast<GLintptr>(offsetof(Vertex, position))));
        glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), reinterpret_cast<const void *>(offset + static_cast<GLintptr>(offsetof(Vertex, color))));
        glDrawArrays(GL_TRIANGLES, 0, CHUNK);
        offset += bytes;
    }
}

// The classic GL 1.5 streaming idiom: the buffer respecified with no data (orphaned) and mapped for writing, a chunk a
// draw; the buffer takes memory the GPU is done with (its spares) instead of waiting. Returns the distinct addresses the
// maps gave.
int DrawOrphanedChunks()
{
    static GLuint buffer = 0;
    if (buffer == 0)
        glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    std::vector<void *> addresses;
    for (int first = 0; first < VERTICES; first += CHUNK) {
        auto bytes = static_cast<GLsizeiptr>(CHUNK * sizeof(Vertex));
        glBufferData(GL_ARRAY_BUFFER, bytes, nullptr, GL_STREAM_DRAW);
        void *written = glMapBuffer(GL_ARRAY_BUFFER, GL_WRITE_ONLY);
        if (written == nullptr)
            return 0;
        if (std::find(addresses.begin(), addresses.end(), written) == addresses.end())
            addresses.push_back(written);
        std::memcpy(written, &gridVertices[static_cast<size_t>(first)], static_cast<size_t>(bytes));
        glUnmapBuffer(GL_ARRAY_BUFFER);
        glVertexPointer(3, GL_FLOAT, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, position)));
        glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), reinterpret_cast<const void *>(offsetof(Vertex, color)));
        glDrawArrays(GL_TRIANGLES, 0, CHUNK);
    }
    return static_cast<int>(addresses.size());
}

// glMapBufferRange's errors (GL 3.0): no read or write bit, a read with an unsynchronized or invalidating map, a range
// past the buffer, a zero length; and the extension named.
// A draw whose range runs a stack array past the stack's top is skipped with GL_INVALID_OPERATION: copying it would read
// unmapped memory and stop the console (bug check 0x1E inside the staging copy).
[[gnu::noinline]] void CheckDrawPastStackTop()
{
    DisableArrays();
    while (glGetError() != GL_NO_ERROR) {
    }
    float positions[12] = {};
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, positions);
    // 65 536 vertices of 12 bytes: 768 KB, more than any thread's stack above this frame.
    glDrawArrays(GL_POINTS, 0, 65536);
    GLenum error = glGetError();
    glDisableClientState(GL_VERTEX_ARRAY);
    char detail[64];
    std::snprintf(detail, sizeof(detail), "error 0x%04x", static_cast<unsigned>(error));
    Report(error == GL_INVALID_OPERATION, "a draw reading a stack array past the stack's top is skipped", detail);
}

void CheckMapBufferRangeErrors()
{
    static GLuint buffer = 0;
    if (buffer == 0)
        glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, 1024, nullptr, GL_STREAM_DRAW);
    while (glGetError() != GL_NO_ERROR) {
    }
    struct Case {
        GLintptr offset;
        GLsizeiptr length;
        GLbitfield access;
        GLenum error;
    };
    const Case cases[] = {
        {0, 16, 0, GL_INVALID_OPERATION},
        {0, 16, GL_MAP_READ_BIT | GL_MAP_UNSYNCHRONIZED_BIT, GL_INVALID_OPERATION},
        {0, 16, GL_MAP_READ_BIT | GL_MAP_INVALIDATE_BUFFER_BIT, GL_INVALID_OPERATION},
        {1000, 100, GL_MAP_WRITE_BIT, GL_INVALID_VALUE},
        {0, 0, GL_MAP_WRITE_BIT, GL_INVALID_VALUE},
    };
    int wrong = 0;
    for (const Case &test : cases) {
        void *mapped = glMapBufferRange(GL_ARRAY_BUFFER, test.offset, test.length, test.access);
        GLenum error = glGetError();
        if (mapped != nullptr || error != test.error)
            wrong++;
        if (mapped != nullptr)
            glUnmapBuffer(GL_ARRAY_BUFFER);
    }
    void *mapped = glMapBufferRange(GL_ARRAY_BUFFER, 512, 512, GL_MAP_WRITE_BIT | GL_MAP_FLUSH_EXPLICIT_BIT);
    glFlushMappedBufferRange(GL_ARRAY_BUFFER, 0, 512);
    bool flushed = mapped != nullptr && glGetError() == GL_NO_ERROR && glUnmapBuffer(GL_ARRAY_BUFFER) == GL_TRUE;
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    const char *extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    bool named = extensions != nullptr && std::strstr(extensions, "GL_ARB_map_buffer_range") != nullptr;
    char detail[64];
    std::snprintf(detail, sizeof(detail), "%d of 5 error cases wrong, flush %s, extension %s", wrong, flushed ? "ok" : "failed", named ? "named" : "missing");
    Report(wrong == 0 && flushed && named, "glMapBufferRange checks its arguments", detail);
}

void DrawSubDataBuffer()
{
    static GLuint buffer = 0;
    if (buffer == 0)
        glGenBuffers(1, &buffer);
    std::vector<Vertex> wrong(gridVertices.size());
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(wrong.size() * sizeof(Vertex)), wrong.data(), GL_STREAM_DRAW);
    PointAtBuffer(buffer);
    glDrawArrays(GL_TRIANGLES, 0, VERTICES);
    size_t half = gridVertices.size() / 2 * sizeof(Vertex);
    glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(half), gridVertices.data());
    glBufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(half), static_cast<GLsizeiptr>(gridVertices.size() * sizeof(Vertex) - half),
                    reinterpret_cast<const uint8_t *>(gridVertices.data()) + half);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, VERTICES);
}

GLuint immediateList = 0;
GLuint arrayList = 0;

void MakeLists()
{
    immediateList = glGenLists(2);
    arrayList = immediateList + 1;
    glNewList(immediateList, GL_COMPILE);
    DrawImmediate();
    glEndList();
    glNewList(arrayList, GL_COMPILE);
    DrawClientArrays();
    glEndList();
    DisableArrays();
}

// --- Converted types

// The positions as type (exact integers fit every type), the colours as given.
template <typename Value>
std::vector<Value> PositionsAs(double scale)
{
    std::vector<Value> positions;
    for (const Vertex &vertex : gridVertices) {
        for (float coordinate : vertex.position)
            positions.push_back(static_cast<Value>(coordinate * scale));
    }
    return positions;
}

std::vector<uint8_t> ColorBytes(int components)
{
    std::vector<uint8_t> colors;
    for (const Vertex &vertex : gridVertices)
        colors.insert(colors.end(), vertex.color, vertex.color + components);
    return colors;
}

std::vector<float> ColorFloats()
{
    std::vector<float> colors;
    for (const Vertex &vertex : gridVertices) {
        for (uint8_t channel : vertex.color)
            colors.push_back(static_cast<float>(channel) / 255.0f);
    }
    return colors;
}

void DrawConverted(GLenum positionType, const void *positions, GLint colorSize, GLenum colorType, const void *colors)
{
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, positionType, 0, positions);
    glColorPointer(colorSize, colorType, 0, colors);
    glDrawArrays(GL_TRIANGLES, 0, VERTICES);
}

void TestConversions()
{
    std::vector<double> doubles = PositionsAs<double>(1.0);
    std::vector<int32_t> ints = PositionsAs<int32_t>(1.0);
    std::vector<int16_t> shorts = PositionsAs<int16_t>(1.0);
    std::vector<int32_t> fixed = PositionsAs<int32_t>(65536.0);
    std::vector<uint8_t> bytes4 = ColorBytes(4);
    std::vector<uint8_t> bytes3 = ColorBytes(3);
    std::vector<float> floats = ColorFloats();
    CheckPath("GL_DOUBLE positions", [&] {
        DrawConverted(GL_DOUBLE, doubles.data(), 4, GL_UNSIGNED_BYTE, bytes4.data());
    });
    CheckPath("GL_INT positions", [&] {
        DrawConverted(GL_INT, ints.data(), 4, GL_UNSIGNED_BYTE, bytes4.data());
    });
    CheckPath("GL_SHORT positions", [&] {
        DrawConverted(GL_SHORT, shorts.data(), 4, GL_UNSIGNED_BYTE, bytes4.data());
    });
    CheckPath("GL_FIXED positions", [&] {
        DrawConverted(GL_FIXED, fixed.data(), 4, GL_UNSIGNED_BYTE, bytes4.data());
    });
    CheckPath("three-byte colours", [&] {
        DrawConverted(GL_FLOAT, PositionsAs<float>(1.0).data(), 3, GL_UNSIGNED_BYTE, bytes3.data());
    });
    CheckPath("float colours", [&] {
        DrawConverted(GL_FLOAT, PositionsAs<float>(1.0).data(), 4, GL_FLOAT, floats.data());
    });
    // GL_BYTE positions (-128 to 127) through a scale matrix: the grid's corners divided by 4.
    std::vector<int8_t> small;
    for (const Vertex &vertex : gridVertices) {
        for (float coordinate : vertex.position)
            small.push_back(static_cast<int8_t>(coordinate / 4.0f - 64.0f));
    }
    bool exact = true;
    for (const Vertex &vertex : gridVertices) {
        for (float coordinate : vertex.position)
            exact = exact && static_cast<int>(coordinate) % 4 == 0;
    }
    if (exact) {
        CheckPath("GL_BYTE positions", [&] {
            glMatrixMode(GL_MODELVIEW);
            glScalef(4.0f, 4.0f, 1.0f);
            glTranslatef(64.0f, 64.0f, 0.0f);
            DrawConverted(GL_BYTE, small.data(), 4, GL_UNSIGNED_BYTE, bytes4.data());
            glLoadIdentity();
        });
    }
}

// --- Primitive modes

// count vertices of mode around a circle, drawn from client arrays or immediately; the two images must match.
void TestModes()
{
    const GLenum modes[] = {GL_POINTS, GL_LINES, GL_LINE_LOOP, GL_LINE_STRIP, GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN, GL_QUADS, GL_QUAD_STRIP,
                            GL_POLYGON};
    const char *names[] = {"GL_POINTS", "GL_LINES", "GL_LINE_LOOP", "GL_LINE_STRIP", "GL_TRIANGLES", "GL_TRIANGLE_STRIP", "GL_TRIANGLE_FAN",
                           "GL_QUADS", "GL_QUAD_STRIP", "GL_POLYGON"};
    // A strip-friendly zig-zag of 24 vertices.
    std::vector<float> positions;
    for (int vertex = 0; vertex < 24; vertex++) {
        positions.push_back(static_cast<float>(100 + vertex * 18));
        positions.push_back(static_cast<float>(vertex % 2 == 0 ? 150 : 250 + (vertex % 4) * 10));
    }
    for (size_t mode = 0; mode < std::size(modes); mode++) {
        BeginScene();
        glColor3ub(250, 200, 40);
        glBegin(modes[mode]);
        for (size_t vertex = 0; vertex < positions.size(); vertex += 2)
            glVertex2f(positions[vertex], positions[vertex + 1]);
        glEnd();
        uint32_t immediate = HashScene();
        BeginScene();
        glEnableClientState(GL_VERTEX_ARRAY);
        glVertexPointer(2, GL_FLOAT, 0, positions.data());
        glDrawArrays(modes[mode], 0, 24);
        glDisableClientState(GL_VERTEX_ARRAY);
        uint32_t arrays = HashScene();
        char check[64];
        std::snprintf(check, sizeof(check), "%s from arrays as immediately", names[mode]);
        char detail[48];
        std::snprintf(detail, sizeof(detail), "%08X, %08X", arrays, immediate);
        Report(arrays == immediate, check, detail);
    }
}

// --- A draw larger than half the staging ring (split into parts) against the same from a buffer

void TestLargeDraw()
{
    // 120000 vertices of 3 floats and 4 colour bytes: 1.9 MB, more than half the 2 MB ring.
    constexpr int TRIANGLES = 40000;
    std::vector<Vertex> vertices;
    vertices.reserve(TRIANGLES * 3);
    for (int triangle = 0; triangle < TRIANGLES; triangle++) {
        auto x = static_cast<float>(40 + (triangle % 200) * 3);
        auto y = static_cast<float>(40 + (triangle / 200) * 2);
        auto shade = static_cast<uint8_t>(triangle % 251);
        Vertex corners[3] = {{{x, y, 0}, {shade, 255, 0, 255}}, {{x + 3, y, 0}, {shade, 255, 0, 255}}, {{x, y + 2, 0}, {shade, 255, 0, 255}}};
        vertices.insert(vertices.end(), corners, corners + 3);
    }
    BeginScene();
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(Vertex)), vertices.data(), GL_STATIC_DRAW);
    PointAtBuffer(buffer);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
    DisableArrays();
    uint32_t fromBuffer = HashScene();
    BeginScene();
    PointAtClientArrays(vertices.data());
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
    DisableArrays();
    uint32_t fromClient = HashScene();
    char detail[48];
    std::snprintf(detail, sizeof(detail), "%08X, %08X", fromClient, fromBuffer);
    Report(fromClient == fromBuffer && glGetError() == GL_NO_ERROR, "120000 client vertices drawn in parts as from a buffer", detail);
    glDeleteBuffers(1, &buffer);
}

// --- The vertex index limit: the NV2A rejects a draw that names a vertex index above 0xFFFF, so draws that reach
// further must start again at index 0. Each check prints "running" first: on a console that halts with a GPU error, the
// last line names the draw.

constexpr int MANY_VERTICES = 70000;

// A zig-zag of small triangles over the screen (any three vertices in a row make one), each vertex of its own colour.
std::vector<Vertex> ManyVertices()
{
    std::vector<Vertex> vertices(MANY_VERTICES);
    for (int index = 0; index < MANY_VERTICES; index++) {
        int column = index / 2 % 290;
        int row = index / 580;
        Vertex &vertex = vertices[static_cast<size_t>(index)];
        vertex.position[0] = static_cast<float>(30 + column * 2);
        vertex.position[1] = static_cast<float>(20 + (row % 110) * 4 + (index % 2) * 3);
        vertex.position[2] = 0.0f;
        vertex.color[0] = static_cast<uint8_t>(index % 251);
        vertex.color[1] = static_cast<uint8_t>(index / 251 % 256);
        vertex.color[2] = static_cast<uint8_t>(64 + index % 128);
        vertex.color[3] = 255;
    }
    return vertices;
}

// The vertices order names, drawn as mode in immediate mode: the reference image.
uint32_t HashImmediate(GLenum mode, const std::vector<Vertex> &vertices, const std::vector<uint32_t> &order)
{
    BeginScene();
    glBegin(mode);
    for (uint32_t index : order) {
        glColor4ubv(vertices[index].color);
        glVertex3fv(vertices[index].position);
    }
    glEnd();
    return HashScene();
}

std::vector<uint32_t> Sequence(uint32_t first, uint32_t count)
{
    std::vector<uint32_t> order(count);
    for (uint32_t index = 0; index < count; index++)
        order[index] = first + index;
    return order;
}

// Draws with draw (after clearing) and checks the image against mode drawn immediately from the vertices order names.
template <typename Draw>
void CheckAgainstImmediate(const char *check, GLenum mode, const std::vector<Vertex> &vertices, const std::vector<uint32_t> &order, Draw draw)
{
    std::printf("gl_buffers: running %s\n", check);
    uint32_t expected = HashImmediate(mode, vertices, order);
    BeginScene();
    draw();
    DisableArrays();
    uint32_t hash = HashScene();
    GLenum error = glGetError();
    char detail[64];
    std::snprintf(detail, sizeof(detail), "hash %08X, immediate mode %08X, error 0x%04X", hash, expected, error);
    Report(hash == expected && error == GL_NO_ERROR, check, detail);
}

void TestIndexLimit()
{
    std::vector<Vertex> vertices = ManyVertices();
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(Vertex)), vertices.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    struct ArraysDraw {
        const char *check;
        GLenum mode;
        uint32_t first;
        uint32_t count;
    };
    const ArraysDraw bufferDraws[] = {
        {"buffer glDrawArrays from vertex 65534", GL_TRIANGLES, 65534, 6},
        {"buffer glDrawArrays from vertex 65535", GL_TRIANGLES, 65535, 6},
        {"buffer glDrawArrays from vertex 65536", GL_TRIANGLES, 65536, 6},
        {"buffer glDrawArrays of vertices 65000 to 66199", GL_TRIANGLES, 65000, 1200},
        {"buffer glDrawArrays of 69999 vertices", GL_TRIANGLES, 0, 69999},
        {"buffer glDrawArrays of a 70000-vertex strip", GL_TRIANGLE_STRIP, 0, 70000},
        {"buffer glDrawArrays of a 70000-vertex fan", GL_TRIANGLE_FAN, 0, 70000},
        {"buffer glDrawArrays of a 70000-vertex line loop", GL_LINE_LOOP, 0, 70000},
    };
    for (const ArraysDraw &draw : bufferDraws) {
        CheckAgainstImmediate(draw.check, draw.mode, vertices, Sequence(draw.first, draw.count), [&] {
            PointAtBuffer(buffer);
            glDrawArrays(draw.mode, static_cast<GLint>(draw.first), static_cast<GLsizei>(draw.count));
        });
    }
    CheckAgainstImmediate("client glDrawArrays of 69999 vertices", GL_TRIANGLES, vertices, Sequence(0, 69999), [&] {
        PointAtClientArrays(vertices.data());
        glDrawArrays(GL_TRIANGLES, 0, 69999);
    });

    // 32-bit indices: all above 65535; in order over 0 to 69998 (parts, each from its own lowest index); and triangles
    // from both ends of the buffer (gathered).
    std::vector<uint32_t> high = Sequence(66000, 999);
    std::vector<uint32_t> ordered = Sequence(0, 69999);
    std::vector<uint32_t> bothEnds;
    for (uint32_t triangle = 0; triangle < 300; triangle++) {
        for (uint32_t corner = 0; corner < 3; corner++)
            bothEnds.push_back(triangle % 2 == 0 ? triangle * 3 + corner : MANY_VERTICES - 3 - triangle * 3 + corner);
    }
    struct ElementsDraw {
        const char *check;
        const std::vector<uint32_t> *indices;
    };
    const ElementsDraw elementDraws[] = {
        {"glDrawElements of 32-bit indices 66000 to 66998", &high},
        {"glDrawElements of 32-bit indices 0 to 69998", &ordered},
        {"glDrawElements of 32-bit indices at both ends", &bothEnds},
    };
    for (const ElementsDraw &draw : elementDraws) {
        CheckAgainstImmediate(draw.check, GL_TRIANGLES, vertices, *draw.indices, [&] {
            PointAtBuffer(buffer);
            glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(draw.indices->size()), GL_UNSIGNED_INT, draw.indices->data());
        });
    }
    CheckAgainstImmediate("client glDrawElements of 32-bit indices at both ends", GL_TRIANGLES, vertices, bothEnds, [&] {
        PointAtClientArrays(vertices.data());
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(bothEnds.size()), GL_UNSIGNED_INT, bothEnds.data());
    });
    glDeleteBuffers(1, &buffer);
}

// --- Frame rates: the grid drawn 8 times a frame for 30 frames, swap interval 0

template <typename Draw>
void LogFrameRate(const char *path, Draw draw)
{
    constexpr int FRAMES = 30;
    static_cast<void>(gl::SetSwapInterval(0));
    Clock::time_point start = Clock::now();
    for (int frame = 0; frame < FRAMES; frame++) {
        BeginScene();
        for (int copy = 0; copy < 8; copy++)
            draw();
        DisableArrays();
        gl::SwapBuffers();
    }
    float seconds = std::chrono::duration<float>(Clock::now() - start).count();
    std::printf("gl_buffers: fps %s %.1f (%d triangles a frame)\n", path, static_cast<double>(FRAMES / seconds), QUADS * 2 * 8);
    static_cast<void>(gl::SetSwapInterval(1));
}

}  // namespace

int main()
{
    if (!video::SetMode(WIDTH, HEIGHT, 32, video::DEFAULT_REFRESH_HZ))
        return 1;
    gl::ContextResult result = gl::ContextResult::SUCCESS;
    gl::Context *context = gl::CreateContext(gl::ContextAttributes{}, &result);
    if (context == nullptr || !gl::MakeCurrent(context)) {
        std::printf("gl_buffers: no context: %s\n", gl::DescribeContextResult(result));
        return 1;
    }
    std::printf("gl_buffers: start\n");
    status::Start("gl_buffers", 6, status::Display::OVER_GPU);
    status::Begin("draw paths");
    BuildGrid();
    BeginScene();
    DrawImmediate();
    reference = HashScene();
    MakeBuffers();
    MakeLists();
    CheckPath("client arrays (glDrawArrays)", DrawClientArrays);
    CheckPath("client arrays (glDrawElements)", DrawClientElements);
    CheckPath("client arrays (glDrawRangeElements)", DrawClientRangeElements);
    CheckPath("glMultiDrawArrays", DrawMultiArrays);
    CheckPath("glInterleavedArrays", DrawInterleaved);
    BuildSeparateArrays();
    CheckPath("padded positions and a colour array of their own", DrawSeparateArrays);
    CheckPath("three passes inside glLockArraysEXT", DrawLockedPasses);
    {
        BeginScene();
        PointAtSeparateArrays(invertedColors);
        DrawSeparateRange();
        DisableArrays();
        uint32_t inverted = HashScene();
        BeginScene();
        DrawLockedThenRepointed();
        DisableArrays();
        uint32_t repointed = HashScene();
        char detail[64];
        std::snprintf(detail, sizeof(detail), "hash %08X, unlocked %08X", repointed, inverted);
        Report(repointed == inverted && inverted != reference, "a colour array pointed elsewhere inside a lock is read anew", detail);
        // The second pass's colours, written into the same buffer after the lock, must be the ones drawn.
        BeginScene();
        DrawPassesRefillingColors(false);
        DisableArrays();
        uint32_t unlockedPasses = HashScene();
        BeginScene();
        DrawPassesRefillingColors(true);
        DisableArrays();
        uint32_t lockedPasses = HashScene();
        std::snprintf(detail, sizeof(detail), "hash %08X, unlocked %08X", lockedPasses, unlockedPasses);
        Report(lockedPasses == unlockedPasses && unlockedPasses != reference, "a colour array enabled after the lock is read anew for each pass", detail);
    }
    CheckPath("buffer object (glDrawArrays)", DrawBufferArrays);
    CheckPath("buffer objects (glDrawElements)", DrawBufferElements);
    CheckPath("buffer rewritten with glMapBuffer", DrawMappedBuffer);
    CheckPath("buffer rewritten with glBufferSubData", DrawSubDataBuffer);
    CheckPath("chunks streamed through glMapBufferRange", DrawStreamedChunks);
    {
        int addresses = 0;
        CheckPath("chunks streamed through an orphaned buffer", [&addresses] {
            addresses = DrawOrphanedChunks();
        });
        status::Report(status::Verdict::INFO, "gl_buffers: INFO an orphaned buffer used %d blocks for %d chunks\n", addresses, VERTICES / CHUNK);
    }
    CheckMapBufferRangeErrors();
    CheckDrawPastStackTop();
    CheckPath("display list of immediate mode", [] {
        glCallList(immediateList);
    });
    CheckPath("display list of glDrawArrays", [] {
        glCallList(arrayList);
    });
    status::Begin("conversions");
    TestConversions();
    status::Begin("modes");
    TestModes();
    status::Begin("index limit");
    TestIndexLimit();
    status::Begin("large draw");
    TestLargeDraw();
    status::Begin("bindings");
    GLint binding = -1;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &binding);
    Report(binding == 0 && glIsBuffer(vertexBuffer) == GL_TRUE && glIsList(immediateList) == GL_TRUE && glGetError() == GL_NO_ERROR,
           "bindings, names and no error");
    std::printf("gl_buffers: done, %d passed, %d failed\n", passed, failed);
    status::Finish();

    LogFrameRate("immediate", DrawImmediate);
    LogFrameRate("client arrays", DrawClientArrays);
    LogFrameRate("buffer object", DrawBufferElements);
    LogFrameRate("display list", [] {
        glCallList(immediateList);
    });
    for (;;) {
        BeginScene();
        DrawBufferElements();
        DisableArrays();
        status::DrawOverFrame();
        gl::SwapBuffers();
    }
}
