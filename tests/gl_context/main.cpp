// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The first OpenGL tests, through SDL_GL_*: the context and its attributes, SDL_GL_GetProcAddress, GL's errors and
// state queries, glClear (whole, scissor-limited, through the colour mask) and triangles from immediate mode and client
// arrays, read back from the back buffer, the depth test, culling, the viewport, an immediate-mode strip longer than
// one batch, the swap intervals 0, 1 and 2 counted in vertical blanks, a GL window made and destroyed 100 times with
// the heaps back where they started, what a context costs (its framebuffers, the staging ring XODK_GL_STAGING_BYTES
// sets, the push buffer, little else: not the video mode's own framebuffer), R5G6B5 colour with a Z16 depth buffer when
// SDL's GL attributes ask for them (dithered, shown on screen), 4x multisampling asked for through SDL's attributes
// (32- and 16-bit), and the cost of each setup at 640 x 480 and, where an HDTV pack allows it, at 720p. Each check
// prints "gl_context: PASS ..." or "gl_context: FAIL ..." to the debug output; the title then keeps drawing a frame for
// a screenshot. While the checks run the display shows the status screen (tests/common/test_status.hpp) in place of the
// GPU's frames; the frames drawn afterwards carry the status's name, counts and verdict at the top.

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <thread>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;
using namespace xodk::graphics;

namespace {

int failures = 0;

void Report(bool passed, const char *check, const char *detail = "")
{
    if (!passed)
        failures++;
    status::Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, "gl_context: %s %s %s\n", passed ? "PASS" : "FAIL", check, detail);
}

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

// --- Reading pixels back

struct Rgb {
    int red;
    int green;
    int blue;
};

// The back buffer's pixel at GL window coordinates (origin bottom left), once the GPU has drawn everything.
Rgb PixelAt(int x, int y)
{
    const auto *pixels = reinterpret_cast<const volatile uint32_t *>(gpu::GetBackBuffer());
    uint32_t pitch = gpu::GetFramebufferPitch() / sizeof(uint32_t);
    uint32_t value = pixels[static_cast<uint32_t>(HEIGHT - 1 - y) * pitch + static_cast<uint32_t>(x)];
    return Rgb{static_cast<int>((value >> 16) & 0xFF), static_cast<int>((value >> 8) & 0xFF), static_cast<int>(value & 0xFF)};
}

bool Near(const Rgb &pixel, int red, int green, int blue)
{
    return std::abs(pixel.red - red) <= 3 && std::abs(pixel.green - green) <= 3 && std::abs(pixel.blue - blue) <= 3;
}

// Checks the pixel at (x, y) against a colour.
void CheckPixel(const char *check, int x, int y, int red, int green, int blue)
{
    Rgb pixel = PixelAt(x, y);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "(%d, %d) is %d %d %d, expected %d %d %d", x, y, pixel.red, pixel.green, pixel.blue, red, green, blue);
    Report(Near(pixel, red, green, blue), check, detail);
}

// A projection of window coordinates: x 0 to 640, y 0 to 480 (up), z -1 to 1.
void UseWindowProjection()
{
    glViewport(0, 0, WIDTH, HEIGHT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, WIDTH, 0.0, HEIGHT, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

void ClearToBlack()
{
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

// --- The context and its attributes

SDL_Window *CreateGlWindow(SDL_GLContext *context)
{
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_Window *window = SDL_CreateWindow("gl_context", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    if (window == nullptr) {
        std::printf("gl_context: window: %s\n", SDL_GetError());
        return nullptr;
    }
    *context = SDL_GL_CreateContext(window);
    if (*context == nullptr) {
        std::printf("gl_context: context: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        return nullptr;
    }
    return window;
}

void TestAttributes()
{
    int depth = 0;
    int stencil = 0;
    int red = 0;
    int doubleBuffer = 0;
    bool read = SDL_GL_GetAttribute(SDL_GL_DEPTH_SIZE, &depth) && SDL_GL_GetAttribute(SDL_GL_STENCIL_SIZE, &stencil) &&
                SDL_GL_GetAttribute(SDL_GL_RED_SIZE, &red) && SDL_GL_GetAttribute(SDL_GL_DOUBLEBUFFER, &doubleBuffer);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "depth %d, stencil %d, red %d, double buffer %d", depth, stencil, red, doubleBuffer);
    Report(read && depth == 24 && stencil == 8 && red == 8 && doubleBuffer == 1, "SDL_GL_GetAttribute", detail);
    const auto *version = reinterpret_cast<const char *>(glGetString(GL_VERSION));
    Report(version != nullptr && std::strncmp(version, "1.5", 3) == 0, "GL_VERSION", version != nullptr ? version : "(null)");
    Report(gpu::GetFramebufferCount() == 3 && gpu::IsDepthBufferEnabled(), "triple buffering with a depth buffer");
    int interval = -5;
    Report(SDL_GL_GetSwapInterval(&interval) && interval == 1, "default swap interval 1");
}

void TestProcedures()
{
    Report(SDL_GL_GetProcAddress("glBegin") == reinterpret_cast<SDL_FunctionPointer>(&glBegin), "SDL_GL_GetProcAddress(glBegin)");
    Report(SDL_GL_GetProcAddress("glClear") == reinterpret_cast<SDL_FunctionPointer>(&glClear), "SDL_GL_GetProcAddress(glClear)");
    Report(SDL_GL_GetProcAddress("glBindTexture") != nullptr, "SDL_GL_GetProcAddress(glBindTexture)");
    Report(SDL_GL_GetProcAddress("glNoSuchFunction") == nullptr, "SDL_GL_GetProcAddress of an unknown name is null");
}

// --- Errors and state queries

void TestErrors()
{
    Report(glGetError() == GL_NO_ERROR, "no error at first");
    glEnable(0x1234);
    GLenum invalidEnum = glGetError();
    Report(invalidEnum == GL_INVALID_ENUM && glGetError() == GL_NO_ERROR, "glEnable of an unknown capability: GL_INVALID_ENUM, then none");
    glBegin(GL_TRIANGLES);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnd();
    Report(glGetError() == GL_INVALID_OPERATION, "glClear between glBegin and glEnd: GL_INVALID_OPERATION");
    glEnd();
    Report(glGetError() == GL_INVALID_OPERATION, "glEnd without glBegin: GL_INVALID_OPERATION");
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    Report(glGetError() == GL_STACK_UNDERFLOW, "glPopMatrix at the bottom: GL_STACK_UNDERFLOW");
    glClear(0x80000000);
    Report(glGetError() == GL_INVALID_VALUE, "glClear of an unknown bit: GL_INVALID_VALUE");
}

void TestQueries()
{
    glViewport(10, 20, 300, 200);
    GLint viewport[4] = {};
    glGetIntegerv(GL_VIEWPORT, viewport);
    Report(viewport[0] == 10 && viewport[1] == 20 && viewport[2] == 300 && viewport[3] == 200, "GL_VIEWPORT");
    glViewport(0, 0, WIDTH, HEIGHT);

    glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
    GLfloat clear[4] = {};
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
    Report(clear[0] == 0.25f && clear[1] == 0.5f && clear[2] == 0.75f && clear[3] == 1.0f, "GL_COLOR_CLEAR_VALUE");

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glPushMatrix();
    glTranslatef(1.0f, 2.0f, 3.0f);
    GLint depth = 0;
    glGetIntegerv(GL_MODELVIEW_STACK_DEPTH, &depth);
    GLfloat matrix[16] = {};
    glGetFloatv(GL_MODELVIEW_MATRIX, matrix);
    glPopMatrix();
    Report(depth == 2 && matrix[12] == 1.0f && matrix[13] == 2.0f && matrix[14] == 3.0f && matrix[0] == 1.0f, "glPushMatrix and glTranslatef");

    GLboolean depthTest = GL_TRUE;
    glGetBooleanv(GL_DEPTH_TEST, &depthTest);
    GLint bits[2] = {};
    glGetIntegerv(GL_DEPTH_BITS, &bits[0]);
    glGetIntegerv(GL_STENCIL_BITS, &bits[1]);
    Report(depthTest == GL_FALSE && bits[0] == 24 && bits[1] == 8, "GL_DEPTH_TEST off at first, 24 depth and 8 stencil bits");
    Report(glGetError() == GL_NO_ERROR, "no error after the queries");
}

// --- Clears

void TestClears()
{
    glClearColor(0.0f, 0.5f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glFinish();
    CheckPixel("glClear colour, centre", 320, 240, 0, 128, 255);
    CheckPixel("glClear colour, a corner", 0, 0, 0, 128, 255);
    CheckPixel("glClear colour, the other corner", WIDTH - 1, HEIGHT - 1, 0, 128, 255);

    // The scissor box counts from the bottom left.
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 100, 50);
    glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    glFinish();
    CheckPixel("scissored clear inside", 50, 25, 255, 0, 0);
    CheckPixel("scissored clear right of the box", 150, 25, 0, 0, 255);
    CheckPixel("scissored clear above the box", 50, 100, 0, 0, 255);
    CheckPixel("scissored clear at the top left (not the box)", 50, HEIGHT - 26, 0, 0, 255);

    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_FALSE, GL_FALSE, GL_TRUE);
    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glFinish();
    CheckPixel("clear through the colour mask (red only)", 320, 240, 255, 0, 0);
}

// --- Triangles

void TestImmediateTriangle()
{
    UseWindowProjection();
    ClearToBlack();
    glBegin(GL_TRIANGLES);
    glColor3f(1.0f, 0.0f, 0.0f);
    glVertex2f(100.0f, 100.0f);
    glVertex2f(300.0f, 100.0f);
    glVertex2f(200.0f, 300.0f);
    glEnd();
    // A smooth-shaded one: red, green and blue corners.
    glBegin(GL_TRIANGLES);
    glColor3f(1.0f, 0.0f, 0.0f);
    glVertex2i(400, 100);
    glColor3f(0.0f, 1.0f, 0.0f);
    glVertex2i(600, 100);
    glColor3f(0.0f, 0.0f, 1.0f);
    glVertex2i(500, 300);
    glEnd();
    glFinish();
    CheckPixel("immediate triangle inside", 200, 166, 255, 0, 0);
    CheckPixel("immediate triangle outside", 200, 350, 0, 0, 0);
    Rgb centre = PixelAt(500, 166);
    char detail[64];
    std::snprintf(detail, sizeof(detail), "centre %d %d %d", centre.red, centre.green, centre.blue);
    bool mixed = centre.red > 40 && centre.red < 130 && centre.green > 40 && centre.green < 130 && centre.blue > 40 && centre.blue < 130;
    Report(mixed, "smooth-shaded triangle mixes its corners", detail);
    Rgb corner = PixelAt(410, 104);
    std::snprintf(detail, sizeof(detail), "(410, 104) is %d %d %d", corner.red, corner.green, corner.blue);
    Report(corner.red > 220 && corner.green < 30 && corner.blue < 30, "smooth-shaded triangle red near its red corner", detail);
    Report(glGetError() == GL_NO_ERROR, "no error after immediate mode");
}

void TestClientArrays()
{
    static const GLfloat positions[] = {100.0f, 100.0f, 300.0f, 100.0f, 200.0f, 300.0f};
    static const GLubyte colors[] = {0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255};
    static const GLdouble doublePositions[] = {400.0, 100.0, 600.0, 100.0, 500.0, 300.0};
    UseWindowProjection();
    ClearToBlack();
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, positions);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, colors);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    // Doubles are converted; without the colour array the current colour applies. Both draws start at index 0 of their
    // staged arrays: the second shows the vertex cache is dropped between draws (the console redrew the first triangle).
    glDisableClientState(GL_COLOR_ARRAY);
    glColor3f(0.0f, 0.0f, 1.0f);
    glVertexPointer(2, GL_DOUBLE, 0, doublePositions);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableClientState(GL_VERTEX_ARRAY);
    glFinish();
    CheckPixel("glDrawArrays, float positions and byte colours", 200, 166, 0, 255, 0);
    CheckPixel("glDrawArrays, double positions and the current colour", 500, 166, 0, 0, 255);
    CheckPixel("glDrawArrays outside", 350, 166, 0, 0, 0);
    Report(glGetError() == GL_NO_ERROR, "no error after client arrays");
}

// One glDrawArrays of a triangle after a clear: the suspects of the second draw above apart, each alone.
void DrawOneClientArrayTriangle(GLenum positionType, const void *positions, const GLubyte *colors)
{
    UseWindowProjection();
    ClearToBlack();
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(2, positionType, 0, positions);
    if (colors != nullptr) {
        glEnableClientState(GL_COLOR_ARRAY);
        glColorPointer(4, GL_UNSIGNED_BYTE, 0, colors);
    }
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glFinish();
}

void TestClientArraySuspects()
{
    static const GLfloat floatPositions[] = {400.0f, 100.0f, 600.0f, 100.0f, 500.0f, 300.0f};
    static const GLdouble doublePositions[] = {400.0, 100.0, 600.0, 100.0, 500.0, 300.0};
    static const GLubyte cyan[] = {0, 255, 255, 255, 0, 255, 255, 255, 0, 255, 255, 255};
    glColor3f(1.0f, 0.0f, 1.0f);
    DrawOneClientArrayTriangle(GL_FLOAT, floatPositions, nullptr);
    CheckPixel("glDrawArrays alone, float positions and the current colour", 500, 166, 255, 0, 255);
    DrawOneClientArrayTriangle(GL_DOUBLE, doublePositions, cyan);
    CheckPixel("glDrawArrays alone, double positions and a colour array", 500, 166, 0, 255, 255);
    glColor3f(1.0f, 1.0f, 0.0f);
    DrawOneClientArrayTriangle(GL_DOUBLE, doublePositions, nullptr);
    CheckPixel("glDrawArrays alone, double positions and the current colour", 500, 166, 255, 255, 0);
    Report(glGetError() == GL_NO_ERROR, "no error after the single client array draws");
}

// A square from (left, bottom) to (right, top) at depth z, in one colour.
void Square(float left, float bottom, float right, float top, float z, float red, float green, float blue)
{
    glColor3f(red, green, blue);
    glBegin(GL_QUADS);
    glVertex3f(left, bottom, z);
    glVertex3f(right, bottom, z);
    glVertex3f(right, top, z);
    glVertex3f(left, top, z);
    glEnd();
}

void TestDepthCullingAndViewport()
{
    UseWindowProjection();
    ClearToBlack();
    glEnable(GL_DEPTH_TEST);
    // glOrtho's z: -0.5 is nearer than 0.5 (eye space looks down -z).
    Square(100.0f, 100.0f, 300.0f, 300.0f, 0.5f, 0.0f, 1.0f, 0.0f);
    Square(150.0f, 150.0f, 350.0f, 350.0f, -0.5f, 1.0f, 0.0f, 0.0f);
    glDepthFunc(GL_ALWAYS);
    Square(400.0f, 100.0f, 500.0f, 200.0f, 0.5f, 0.0f, 0.0f, 1.0f);
    glDepthFunc(GL_LESS);
    glDisable(GL_DEPTH_TEST);
    glFinish();
    CheckPixel("depth test: the farther square stays behind", 200, 200, 0, 255, 0);
    CheckPixel("depth test: the farther square outside the nearer one", 320, 320, 255, 0, 0);

    ClearToBlack();
    glEnable(GL_CULL_FACE);
    // Counter-clockwise is the front: drawn; clockwise is culled.
    glColor3f(1.0f, 1.0f, 0.0f);
    glBegin(GL_TRIANGLES);
    glVertex2f(100.0f, 100.0f);
    glVertex2f(300.0f, 100.0f);
    glVertex2f(200.0f, 300.0f);
    glVertex2f(400.0f, 100.0f);
    glVertex2f(500.0f, 300.0f);
    glVertex2f(600.0f, 100.0f);
    glEnd();
    glDisable(GL_CULL_FACE);
    glFinish();
    CheckPixel("culling keeps a counter-clockwise triangle", 200, 166, 255, 255, 0);
    CheckPixel("culling drops a clockwise triangle", 500, 166, 0, 0, 0);

    // The viewport's bottom right quarter, drawn with a square over the whole of it.
    ClearToBlack();
    glViewport(WIDTH / 2, 0, WIDTH / 2, HEIGHT / 2);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    Square(-1.0f, -1.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f);
    glFinish();
    CheckPixel("viewport: the bottom right quarter is drawn", 480, 120, 255, 255, 255);
    CheckPixel("viewport: the top left quarter is not", 160, 360, 0, 0, 0);
    CheckPixel("viewport: the bottom left quarter is not", 160, 120, 0, 0, 0);
    Report(glGetError() == GL_NO_ERROR, "no error after depth, culling and viewport");
}

// A triangle strip of 2000 vertices (more than one immediate-mode batch) across the screen.
void TestLongStrip()
{
    UseWindowProjection();
    ClearToBlack();
    glColor3f(1.0f, 0.0f, 1.0f);
    glBegin(GL_TRIANGLE_STRIP);
    for (int pair = 0; pair < 1000; pair++) {
        float x = static_cast<float>(pair) * static_cast<float>(WIDTH) / 999.0f;
        glVertex2f(x, 400.0f);
        glVertex2f(x, 420.0f);
    }
    glEnd();
    glFinish();
    CheckPixel("long strip at its start", 10, 410, 255, 0, 255);
    CheckPixel("long strip where the first batch ended", 330, 410, 255, 0, 255);
    CheckPixel("long strip at its end", WIDTH - 10, 410, 255, 0, 255);
    CheckPixel("long strip leaves the rest", 320, 380, 0, 0, 0);
}

// --- Swap intervals

// The vertical blanks count frames take with the swap interval.
uint32_t MeasureSwaps(int interval, int frames)
{
    SDL_GL_SetSwapInterval(interval);
    for (int settle = 0; settle < 3; settle++)
        SDL_GL_SwapWindow(SDL_GL_GetCurrentWindow());
    uint32_t start = gpu::GetVerticalBlankCount();
    for (int frame = 0; frame < frames; frame++) {
        glClearColor(0.0f, static_cast<float>(frame % 2), 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        SDL_GL_SwapWindow(SDL_GL_GetCurrentWindow());
    }
    return gpu::GetVerticalBlankCount() - start;
}

// Whether that many swaps right after a vertical blank (the frame queue drained first) return before the next one. With three
// buffers one frame may wait for a vertical blank (a second would put the next frame on the buffer on screen).
bool SwapsWithoutWaiting(int interval, int swaps)
{
    SDL_GL_SetSwapInterval(interval);
    for (int settle = 0; settle < 4; settle++)
        gpu::WaitForVerticalBlank();
    uint32_t start = gpu::WaitForVerticalBlank();
    for (int swap = 0; swap < swaps; swap++)
        SDL_GL_SwapWindow(SDL_GL_GetCurrentWindow());
    return gpu::GetVerticalBlankCount() == start;
}

// The turns a lower-priority thread gets while the main thread swaps empty frames at interval 0 for about a second: every
// back buffer is then queued and each swap waits for a vertical blank, a wait that must leave the processor to others.
uint64_t WorkerTurnsWhileSwapsWait(int frames)
{
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> turns{0};
    std::thread worker([&stop, &turns] {
        static_cast<void>(xodk::runtime::threads::SetCurrentThreadPriority(xodk::runtime::threads::Priority::BELOW_NORMAL));
        while (!stop.load(std::memory_order_relaxed))
            turns.fetch_add(1, std::memory_order_relaxed);
    });
    SDL_GL_SetSwapInterval(0);
    for (int frame = 0; frame < frames; frame++) {
        glClear(GL_COLOR_BUFFER_BIT);
        SDL_GL_SwapWindow(SDL_GL_GetCurrentWindow());
    }
    stop = true;
    worker.join();
    SDL_GL_SetSwapInterval(1);
    return turns.load();
}

void TestSwapIntervals()
{
    constexpr int FRAMES = 30;
    uint32_t zero = MeasureSwaps(0, FRAMES);
    uint32_t one = MeasureSwaps(1, FRAMES);
    uint32_t two = MeasureSwaps(2, FRAMES);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%d frames: %u, %u and %u vertical blanks", FRAMES, zero, one, two);
    std::printf("gl_context: swap intervals 0, 1, 2: %s\n", detail);
    Report(one >= FRAMES - 1 && one <= FRAMES + 3, "swap interval 1: a vertical blank a frame", detail);
    Report(two >= 2 * FRAMES - 1 && two <= 2 * FRAMES + 4, "swap interval 2: two vertical blanks a frame", detail);
    Report(zero <= FRAMES + 3, "swap interval 0: no more than one vertical blank a frame", detail);
    Report(SwapsWithoutWaiting(0, 1), "swap interval 0: a swap with a free back buffer does not wait");
    Report(!SwapsWithoutWaiting(1, 2), "swap interval 1: the second swap waits for a vertical blank");
    SDL_GL_SetSwapInterval(1);
    uint64_t turns = WorkerTurnsWhileSwapsWait(FRAMES * 2);
    std::snprintf(detail, sizeof(detail), "%llu turns in %d frames", static_cast<unsigned long long>(turns), FRAMES * 2);
    std::printf("gl_context: a lower-priority worker while swaps wait: %s\n", detail);
    Report(turns >= 1000000, "a lower-priority thread runs while swaps wait for a back buffer", detail);
}

// --- Windows made and destroyed

struct HeapState {
    size_t mallocBytes;
    size_t availableBytes;
    gpu::MemoryStatistics gpuHeap;
};

HeapState ReadHeaps()
{
    return HeapState{static_cast<size_t>(mallinfo().uordblks), xodk::runtime::memory::GetAvailableMemoryBytes(), gpu::GetMemoryStatistics()};
}

// Takes the window events a round queued, which would otherwise pile up in SDL's queue.
void DrainEvents()
{
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        // Only emptying the queue.
    }
}

// One round: a GL window, a cleared frame shown, both destroyed; false when the window or context could not be made.
bool MakeAndDestroyWindow(int round)
{
    SDL_GLContext context = nullptr;
    SDL_Window *window = CreateGlWindow(&context);
    if (window == nullptr)
        return false;
    glClearColor(0.0f, 0.0f, static_cast<float>(round % 8) / 8.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    SDL_GL_SwapWindow(window);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    DrainEvents();
    return true;
}

void TestWindowRecreation()
{
    constexpr int ROUNDS = 100;
    if (!MakeAndDestroyWindow(0)) {
        Report(false, "GL window made and destroyed");
        return;
    }
    HeapState before = ReadHeaps();
    int made = 0;
    for (int round = 1; round <= ROUNDS; round++) {
        if (!MakeAndDestroyWindow(round))
            break;
        made++;
    }
    HeapState after = ReadHeaps();
    char detail[160];
    std::snprintf(detail, sizeof(detail), "%d of %d", made, ROUNDS);
    Report(made == ROUNDS, "GL window made and destroyed 100 times", detail);
    std::snprintf(detail, sizeof(detail), "malloc %zu -> %zu bytes, free memory %zu -> %zu", before.mallocBytes, after.mallocBytes, before.availableBytes,
                  after.availableBytes);
    // A leak grows the heap every round; SDL makes a few one-off allocations later on (a hint's value, its event
    // queue), so the C heap may differ by less than a byte per round.
    bool heapKept = after.mallocBytes < before.mallocBytes + static_cast<size_t>(ROUNDS) && after.availableBytes + ROUNDS > before.availableBytes;
    Report(heapKept, "heaps back where they started", detail);
    std::snprintf(detail, sizeof(detail), "reserved %zu -> %zu, used %zu -> %zu, blocks %u -> %u", before.gpuHeap.reservedBytes, after.gpuHeap.reservedBytes,
                  before.gpuHeap.usedBytes, after.gpuHeap.usedBytes, before.gpuHeap.allocationCount, after.gpuHeap.allocationCount);
    Report(after.gpuHeap.reservedBytes == before.gpuHeap.reservedBytes && after.gpuHeap.usedBytes == before.gpuHeap.usedBytes &&
               after.gpuHeap.allocationCount == before.gpuHeap.allocationCount,
           "GPU heap back where it started", detail);
}

// --- What a context costs

// The GPU's push buffer at its default size (gpu::SetPushBufferSize), with the 8 KB the driver adds after it.
constexpr size_t PUSH_BUFFER_BYTES = 512 * 1024 + 8 * 1024;
// What a context may take beyond its framebuffers, the GPU heap's region its staging ring is in (1 MB for a ring of 1 MB
// or less: the rest of it is free for textures) and the push buffer: its state and objects in the C heap, the GPU's
// small buffers.
constexpr size_t CONTEXT_OVERHEAD_BYTES = 512 * 1024;
constexpr int SMALL_STAGING_BYTES = 512 * 1024;

// A few frames swapped: the picture on screen stays until the first, and the swap after it shows gives the video mode's
// framebuffer back.
void SwapFirstFrames(SDL_Window *window)
{
    for (int frame = 0; frame < 3; frame++) {
        glClear(GL_COLOR_BUFFER_BIT);
        SDL_GL_SwapWindow(window);
    }
}

void TestContextMemory()
{
    HeapState before = ReadHeaps();
    SDL_SetHint("XODK_GL_STAGING_BYTES", "524288");
    SDL_GLContext context = nullptr;
    SDL_Window *window = CreateGlWindow(&context);
    SDL_ResetHint("XODK_GL_STAGING_BYTES");
    if (window == nullptr) {
        Report(false, "GL window with a 512 KB staging ring");
        return;
    }
    SwapFirstFrames(window);
    HeapState with = ReadHeaps();
    size_t framebufferBytes = gpu::GetFramebufferBytes();
    int stagingBytes = gl::GetAttributes(gl::GetCurrentContext()).stagingBytes;
    char detail[192];
    std::snprintf(detail, sizeof(detail), "attribute %d, GPU heap used %zu -> %zu", stagingBytes, before.gpuHeap.usedBytes, with.gpuHeap.usedBytes);
    Report(stagingBytes == SMALL_STAGING_BYTES && with.gpuHeap.usedBytes - before.gpuHeap.usedBytes == static_cast<size_t>(SMALL_STAGING_BYTES),
           "XODK_GL_STAGING_BYTES 524288 gives a 512 KB staging ring", detail);
    size_t cost = before.availableBytes - with.availableBytes;
    size_t heapBytes = with.gpuHeap.reservedBytes - before.gpuHeap.reservedBytes;
    size_t known = framebufferBytes + heapBytes + PUSH_BUFFER_BYTES;
    size_t mallocBytes = with.mallocBytes - before.mallocBytes;
    std::snprintf(detail, sizeof(detail), "%zu KB: framebuffers %zu KB, GPU heap %zu KB (staging %d KB), push buffer %zu KB, the rest %zd KB (C heap %zu KB)",
                  cost / 1024, framebufferBytes / 1024, heapBytes / 1024, stagingBytes / 1024, PUSH_BUFFER_BYTES / 1024,
                  (static_cast<ptrdiff_t>(cost) - static_cast<ptrdiff_t>(known)) / 1024, mallocBytes / 1024);
    Report(cost <= known + CONTEXT_OVERHEAD_BYTES, "a context costs its framebuffers, staging region and push buffer and under 512 KB more", detail);
    // The video mode's own framebuffer goes back to the system while the GPU's frames show.
    size_t videoBytes = size_t{WIDTH} * HEIGHT * 4;
    std::snprintf(detail, sizeof(detail), "cost %zu KB, known %zu KB, the video mode's framebuffer %zu KB", cost / 1024, known / 1024, videoBytes / 1024);
    Report(cost + videoBytes <= known + CONTEXT_OVERHEAD_BYTES, "the context gives the video mode's framebuffer back", detail);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    DrainEvents();
    HeapState after = ReadHeaps();
    std::snprintf(detail, sizeof(detail), "reserved %zu -> %zu, regions %u -> %u", before.gpuHeap.reservedBytes, after.gpuHeap.reservedBytes,
                  before.gpuHeap.regionCount, after.gpuHeap.regionCount);
    Report(after.gpuHeap.reservedBytes == before.gpuHeap.reservedBytes && after.gpuHeap.regionCount == before.gpuHeap.regionCount,
           "the GPU heap gives the context's regions back", detail);
}

// --- 16-bit colour and depth, multisampling, and what each mode costs

// A GL window of width x height with SDL's GL attributes reset and set to the colour, depth, stencil and samples given,
// with a ported title's staging ring (512 KB) and, when twoBuffers, double buffering.
SDL_Window *CreateConfiguredWindow(int width, int height, int red, int green, int blue, int depth, int stencil, int samples, bool twoBuffers,
                                   SDL_GLContext *context)
{
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, red);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, green);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, blue);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, depth);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, stencil);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, samples > 1 ? 1 : 0);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, samples > 1 ? samples : 0);
    SDL_SetHint(SDL_HINT_VIDEO_DOUBLE_BUFFER, twoBuffers ? "1" : "0");
    SDL_SetHint("XODK_GL_STAGING_BYTES", "524288");
    SDL_Window *window = SDL_CreateWindow("gl_context", width, height, SDL_WINDOW_OPENGL);
    *context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    SDL_ResetHint(SDL_HINT_VIDEO_DOUBLE_BUFFER);
    SDL_ResetHint("XODK_GL_STAGING_BYTES");
    if (window != nullptr && *context == nullptr) {
        std::printf("gl_context: context: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        window = nullptr;
    }
    return window;
}

void DestroyConfiguredWindow(SDL_Window *window, SDL_GLContext context)
{
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    DrainEvents();
    SDL_GL_ResetAttributes();
}

// The colour glReadPixels reads at GL window coordinates (x, y).
Rgb ReadPixel(int x, int y)
{
    uint8_t pixel[4] = {};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    return Rgb{pixel[0], pixel[1], pixel[2]};
}

bool NearWithin(const Rgb &pixel, int red, int green, int blue, int tolerance)
{
    return std::abs(pixel.red - red) <= tolerance && std::abs(pixel.green - green) <= tolerance && std::abs(pixel.blue - blue) <= tolerance;
}

// A red clear, then a green square at depth 0 in front of a blue one at depth 0.5 drawn after it (the depth test keeps
// the green); true when the square's centre reads green and a corner red.
bool DrawsWithDepth(int width, int height)
{
    glViewport(0, 0, width, height);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, width, 0.0, height, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    float left = static_cast<float>(width) / 4.0f;
    float bottom = static_cast<float>(height) / 4.0f;
    Square(left, bottom, left * 3.0f, bottom * 3.0f, 0.0f, 0.0f, 1.0f, 0.0f);
    Square(left, bottom, left * 3.0f, bottom * 3.0f, -0.5f, 0.0f, 0.0f, 1.0f);
    glDisable(GL_DEPTH_TEST);
    Rgb centre = ReadPixel(width / 2, height / 2);
    Rgb corner = ReadPixel(4, 4);
    return NearWithin(centre, 0, 255, 0, 8) && NearWithin(corner, 255, 0, 0, 8);
}

// A horizontal gradient from (left, bottom) to (right, top), black on the left to the colour given on the right.
void Gradient(float left, float bottom, float right, float top, float red, float green, float blue)
{
    glBegin(GL_QUADS);
    glColor3f(0.0f, 0.0f, 0.0f);
    glVertex3f(left, bottom, 0.0f);
    glColor3f(red, green, blue);
    glVertex3f(right, bottom, 0.0f);
    glVertex3f(right, top, 0.0f);
    glColor3f(0.0f, 0.0f, 0.0f);
    glVertex3f(left, top, 0.0f);
    glEnd();
}

// How many vertically neighbouring pixel pairs differ in the band of rows [bottom, bottom + rows) across [0, width).
// A horizontal gradient without dithering has identical rows (0); ordered dithering alternates levels row to row.
int CountVerticalSteps(int width, int bottom, int rows)
{
    constexpr int MOST_ROWS = 16;
    static uint8_t pixels[MOST_ROWS * WIDTH * 4];
    if (rows > MOST_ROWS || width > WIDTH)
        return -1;
    glReadPixels(0, bottom, width, rows, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    int steps = 0;
    for (int y = 1; y < rows; y++) {
        for (int x = 0; x < width; x++) {
            const uint8_t *pixel = &pixels[(y * width + x) * 4];
            const uint8_t *below = pixel - width * 4;
            if (pixel[0] != below[0] || pixel[1] != below[1] || pixel[2] != below[2])
                steps++;
        }
    }
    return steps;
}

// The 16-bit framebuffer dithers: GL_DITHER (on by default) spreads a smooth gradient over neighbouring R5G6B5 levels,
// and glDisable(GL_DITHER) gives flat bands. The upper half of the screen is then drawn dithered and the lower half
// not, and shown for four seconds, so a capture of the TV picture shows the 16-bit scanout and the difference.
void TestSixteenBitDither(SDL_Window *window)
{
    constexpr int BAND = 16;
    constexpr int SAMPLE_WIDTH = 256;
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_DITHER);
    Gradient(0.0f, 0.0f, static_cast<float>(SAMPLE_WIDTH), static_cast<float>(BAND), 0.25f, 0.25f, 0.25f);
    int dithered = CountVerticalSteps(SAMPLE_WIDTH, 0, BAND);
    glDisable(GL_DITHER);
    Gradient(0.0f, static_cast<float>(BAND), static_cast<float>(SAMPLE_WIDTH), static_cast<float>(2 * BAND), 0.25f, 0.25f, 0.25f);
    int flat = CountVerticalSteps(SAMPLE_WIDTH, BAND, BAND);
    glEnable(GL_DITHER);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "vertical steps: %d dithered, %d with GL_DITHER off", dithered, flat);
    std::printf("gl_context: 16-bit dither: %s\n", detail);
    Report(flat == 0, "a 16-bit gradient without GL_DITHER has identical rows", detail);
    // xemu does not dither (sdk/PERFORMANCE.md, section 1): rows that are all alike with GL_DITHER on are its deviation,
    // while some dithering that is too little is a failure anywhere.
    if (dithered == 0) {
        status::Report(status::Verdict::DEVIATION, "gl_context: DEVIATION a 16-bit gradient with GL_DITHER (the default) is not dithered (%s; xemu does not dither)\n",
                       detail);
    } else {
        Report(dithered > SAMPLE_WIDTH, "a 16-bit gradient with GL_DITHER (the default) is dithered", detail);
    }

    std::printf("gl_context: 16-bit gradients on screen for 4 seconds: dithered above, GL_DITHER off below\n");
    Uint64 end = SDL_GetTicks() + 4000;
    while (SDL_GetTicks() < end) {
        DrainEvents();
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_DITHER);
        Gradient(0.0f, static_cast<float>(HEIGHT / 2), static_cast<float>(WIDTH), static_cast<float>(HEIGHT), 0.3f, 0.45f, 0.6f);
        glDisable(GL_DITHER);
        Gradient(0.0f, 0.0f, static_cast<float>(WIDTH), static_cast<float>(HEIGHT / 2), 0.3f, 0.45f, 0.6f);
        glEnable(GL_DITHER);
        SDL_GL_SwapWindow(window);
    }
}

void TestSixteenBitContext()
{
    SDL_GLContext context = nullptr;
    SDL_Window *window = CreateConfiguredWindow(WIDTH, HEIGHT, 5, 6, 5, 16, 0, 0, true, &context);
    if (window == nullptr) {
        Report(false, "R5G6B5 with a 16-bit depth buffer", SDL_GetError());
        return;
    }
    int red = 0;
    int green = 0;
    int blue = 0;
    int alpha = -1;
    int depth = 0;
    int stencil = -1;
    static_cast<void>(SDL_GL_GetAttribute(SDL_GL_RED_SIZE, &red) && SDL_GL_GetAttribute(SDL_GL_GREEN_SIZE, &green) &&
                      SDL_GL_GetAttribute(SDL_GL_BLUE_SIZE, &blue) && SDL_GL_GetAttribute(SDL_GL_ALPHA_SIZE, &alpha) &&
                      SDL_GL_GetAttribute(SDL_GL_DEPTH_SIZE, &depth) && SDL_GL_GetAttribute(SDL_GL_STENCIL_SIZE, &stencil));
    char detail[160];
    std::snprintf(detail, sizeof(detail), "%d %d %d %d, depth %d, stencil %d; video mode %d bits", red, green, blue, alpha, depth, stencil,
                  video::GetMode().bitsPerPixel);
    Report(red == 5 && green == 6 && blue == 5 && alpha == 0 && depth == 16 && stencil == 0 && video::GetMode().bitsPerPixel == 16,
           "SDL_GL_RED_SIZE 5, GREEN 6, BLUE 5 and DEPTH 16 give R5G6B5 and Z16 in the 16-bit mode", detail);
    Report(gpu::GetColorFormat() == NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5 && gpu::GetDepthFormat() == NV097_SET_SURFACE_FORMAT_ZETA_Z16,
           "the GPU's framebuffers are R5G6B5 and Z16");
    size_t bytes = gpu::GetFramebufferBytes();
    // Two colour buffers and a depth buffer of 2 bytes a pixel, each rounded up to the 16 KB tile alignment.
    size_t expected = size_t{WIDTH} * HEIGHT * 2 * 3;
    std::snprintf(detail, sizeof(detail), "%zu KB, expected about %zu KB", bytes / 1024, expected / 1024);
    Report(bytes >= expected && bytes <= expected + 64 * 1024, "16-bit framebuffers take half the memory", detail);
    Report(DrawsWithDepth(WIDTH, HEIGHT), "a 16-bit context clears, draws and depth-tests");
    TestSixteenBitDither(window);
    DestroyConfiguredWindow(window, context);
}

void TestMultisampleContext()
{
    SDL_GLContext context = nullptr;
    // A ported title's request: 24-bit colour, depth 24, stencil 8, 4 samples, double buffering.
    SDL_Window *window = CreateConfiguredWindow(WIDTH, HEIGHT, 8, 8, 8, 24, 8, 4, true, &context);
    Report(window != nullptr, "SDL_GL_MULTISAMPLEBUFFERS 1 and SAMPLES 4 at 640 x 480 make a context", window == nullptr ? SDL_GetError() : "");
    if (window == nullptr)
        return;
    int buffers = 0;
    int samples = 0;
    static_cast<void>(SDL_GL_GetAttribute(SDL_GL_MULTISAMPLEBUFFERS, &buffers) && SDL_GL_GetAttribute(SDL_GL_MULTISAMPLESAMPLES, &samples));
    char detail[96];
    std::snprintf(detail, sizeof(detail), "sample buffers %d, samples %d", buffers, samples);
    Report(buffers == 1 && samples == 4, "the multisampled context has 4 samples", detail);
    Report(DrawsWithDepth(WIDTH, HEIGHT), "a multisampled context clears, draws and depth-tests");
    SDL_GL_SwapWindow(window);
    DestroyConfiguredWindow(window, context);

    // The same with 16-bit colour and depth: half the multisampled buffers' memory.
    window = CreateConfiguredWindow(WIDTH, HEIGHT, 5, 6, 5, 16, 0, 4, true, &context);
    Report(window != nullptr, "4 samples with R5G6B5 and Z16 make a context", window == nullptr ? SDL_GetError() : "");
    if (window == nullptr)
        return;
    Report(DrawsWithDepth(WIDTH, HEIGHT), "a 16-bit multisampled context clears, draws and depth-tests");
    SDL_GL_SwapWindow(window);
    DestroyConfiguredWindow(window, context);
}

// A context's colour, depth, stencil, samples and buffer count, measured for sdk/docs/opengl.md's table.
struct Setup {
    const char *name;
    int red;
    int depth;
    int stencil;
    int samples;
    bool twoBuffers;
};

// Prints what a context of each setup costs at width x height (a failure to draw counts as a failure).
void MeasureSetups(int width, int height)
{
    constexpr Setup SETUPS[] = {
        {"32-bit, Z24S8, 3 buffers", 8, 24, 8, 0, false},
        {"32-bit, Z24S8, 2 buffers", 8, 24, 8, 0, true},
        {"16-bit, Z16, 2 buffers", 5, 16, 0, 0, true},
        {"32-bit, Z24S8, 2 buffers, 2 samples", 8, 24, 8, 2, true},
        {"32-bit, Z24S8, 2 buffers, 4 samples", 8, 24, 8, 4, true},
        {"16-bit, Z16, 2 buffers, 4 samples", 5, 16, 0, 4, true},
    };
    for (const Setup &setup : SETUPS) {
        HeapState before = ReadHeaps();
        SDL_GLContext context = nullptr;
        int green = setup.red == 5 ? 6 : setup.red;
        SDL_Window *window = CreateConfiguredWindow(width, height, setup.red, green, setup.red, setup.depth, setup.stencil, setup.samples,
                                                    setup.twoBuffers, &context);
        if (window == nullptr) {
            std::printf("gl_context: cost at %d x %d, %s: no context (%s)\n", width, height, setup.name, SDL_GetError());
            continue;
        }
        HeapState with = ReadHeaps();
        size_t framebufferBytes = gpu::GetFramebufferBytes();
        size_t heapBytes = with.gpuHeap.usedBytes - before.gpuHeap.usedBytes;
        bool drawn = DrawsWithDepth(width, height);
        std::printf("gl_context: cost at %d x %d, %s: %zu KB (framebuffers %zu KB, GPU heap %zu KB: staging 512 KB and multisampled buffers)%s\n",
                    width, height, setup.name, (before.availableBytes - with.availableBytes) / 1024, framebufferBytes / 1024, heapBytes / 1024,
                    drawn ? "" : ", drawing FAILED");
        if (!drawn)
            failures++;
        DestroyConfiguredWindow(window, context);
    }
}

// 720p, where the console allows it (an HDTV pack with 720p on): a ported title's 2-buffer context, and the cost of each
// setup.
void TestHighDefinition()
{
    constexpr int HD_WIDTH = 1280;
    constexpr int HD_HEIGHT = 720;
    video::ModeListPosition position;
    video::VideoMode mode;
    bool allowed = false;
    while (video::NextMode(position, 32, video::DEFAULT_REFRESH_HZ, &mode))
        allowed = allowed || (mode.width == HD_WIDTH && mode.height == HD_HEIGHT);
    if (!allowed) {
        std::printf("gl_context: 720p is not allowed here (an HDTV pack with 720p on runs these checks)\n");
        return;
    }
    HeapState before = ReadHeaps();
    SDL_GLContext context = nullptr;
    SDL_Window *window = CreateConfiguredWindow(HD_WIDTH, HD_HEIGHT, 8, 8, 8, 24, 8, 0, true, &context);
    Report(window != nullptr && video::GetMode().height == HD_HEIGHT, "a 720p context with two buffers", window == nullptr ? SDL_GetError() : "");
    if (window == nullptr)
        return;
    SwapFirstFrames(window);
    HeapState with = ReadHeaps();
    size_t cost = before.availableBytes - with.availableBytes;
    size_t framebufferBytes = gpu::GetFramebufferBytes();
    size_t heapBytes = with.gpuHeap.reservedBytes - before.gpuHeap.reservedBytes;
    char detail[192];
    std::snprintf(detail, sizeof(detail), "%zu KB: framebuffers %zu KB, GPU heap %zu KB, push buffer %zu KB", cost / 1024, framebufferBytes / 1024,
                  heapBytes / 1024, PUSH_BUFFER_BYTES / 1024);
    Report(cost <= framebufferBytes + heapBytes + PUSH_BUFFER_BYTES + CONTEXT_OVERHEAD_BYTES,
           "a 720p context costs its framebuffers, staging and push buffer, not the video mode's framebuffer", detail);
    Report(DrawsWithDepth(HD_WIDTH, HD_HEIGHT), "a 720p context clears, draws and depth-tests");
    SDL_GL_SwapWindow(window);
    DestroyConfiguredWindow(window, context);
    MeasureSetups(HD_WIDTH, HD_HEIGHT);
}

// --- The frame left on screen

void DrawFinalFrame(float angle)
{
    glViewport(0, 0, WIDTH, HEIGHT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(-4.0 / 3.0, 4.0 / 3.0, -1.0, 1.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glRotatef(angle, 0.0f, 0.0f, 1.0f);
    glClearColor(0.1f, 0.1f, 0.3f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glBegin(GL_TRIANGLES);
    glColor3f(1.0f, 0.0f, 0.0f);
    glVertex2f(-0.6f, -0.5f);
    glColor3f(0.0f, 1.0f, 0.0f);
    glVertex2f(0.6f, -0.5f);
    glColor3f(0.0f, 0.0f, 1.0f);
    glVertex2f(0.0f, 0.6f);
    glEnd();
}

}  // namespace

int main()
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("gl_context: FAIL SDL_Init %s\n", SDL_GetError());
        return 1;
    }
    SDL_GLContext context = nullptr;
    SDL_Window *window = CreateGlWindow(&context);
    status::Start("gl_context", 18, status::Display::OVER_GPU);
    status::Begin("context");
    Report(window != nullptr, "SDL_GL_CreateContext", window == nullptr ? SDL_GetError() : "");
    if (window != nullptr) {
        status::Begin("attributes");
        TestAttributes();
        status::Begin("procedures");
        TestProcedures();
        status::Begin("errors");
        TestErrors();
        status::Begin("queries");
        TestQueries();
        status::Begin("clears");
        TestClears();
        status::Begin("immediate triangle");
        TestImmediateTriangle();
        status::Begin("client arrays");
        TestClientArrays();
        status::Begin("client array suspects");
        TestClientArraySuspects();
        status::Begin("depth, culling and viewport");
        TestDepthCullingAndViewport();
        status::Begin("long strip");
        TestLongStrip();
        status::Begin("swap intervals");
        TestSwapIntervals();
        SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
    }
    status::Begin("window recreation");
    // The check compares the heap before and after: the status draws nothing (and allocates nothing) meanwhile.
    status::Pause();
    TestWindowRecreation();
    status::Begin("context memory");
    TestContextMemory();
    status::Begin("16-bit colour and depth");
    TestSixteenBitContext();
    status::Begin("multisampling");
    TestMultisampleContext();
    status::Begin("cost of each setup");
    MeasureSetups(WIDTH, HEIGHT);
    status::Begin("720p");
    TestHighDefinition();
    status::Resume();
    std::printf("gl_context: done, %d failures\n", failures);
    status::Finish();

    window = CreateGlWindow(&context);
    for (int frame = 0; window != nullptr; frame++) {
        DrainEvents();
        DrawFinalFrame(static_cast<float>(frame));
        status::DrawOverFrame();
        SDL_GL_SwapWindow(window);
    }
    return 0;
}
