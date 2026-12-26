// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The GPU's early depth rejection (Z-cull) and depth compression under OpenGL: what they save and that they never hide
// what they must not. The NV2A culls hidden pixels before they are textured, but only in a depth buffer that lies in a
// depth tile; XODK tiles the window's depth buffer and gives depth renderbuffers a spare tile with their own compression
// tags (gpu::AllocateDepthBuffer). 16-bit depth is never culled (the OpenGL engine turns depth culling off for it: the
// hardware rejects pixels of equal depth), so the Z16 renderbuffer's timing is for the record.
//
// Timing, for the window and framebuffer objects with 24-bit and 16-bit depth renderbuffers: sixteen full-screen layers
// of four textures each, drawn front to back and back to front with the culling on, front to back with it turned off by
// the method alone (0x1D84 = 0) and by gl::SetDepthCullingEnabled(false) (after a stencil state change, which must not
// turn it back on), and front to back once it is on again; each timed from the clear to the GPU going idle (the fastest
// of a few frames). With the culling, front to back costs little more than one layer; the GL's switch must cost what the
// method does. Then, on the window, the same layers front to back after a frame of
// jagged depth and a clear of depth alone or of depth and stencil together, sent as methods (the hardware stores a
// buffer compressed again only after the second), and after glClear(GL_DEPTH_BUFFER_BIT) (which XODK sends as the
// second while the stencil is unused). xemu neither culls nor compresses: its lines are deviations, not failures.
//     gl_depth_culling: RESULT <target> culled front <us> back <us> unculled front <us> (method <us>) culled again <us>
//     gl_depth_culling: RESULT window after jagged depth: depth clear <us>, depth and stencil clear <us>, glClear <us>
//
// Correctness, on each target: the pixels a scene leaves (read back with glReadPixels) against what GL requires, in
// scenes that would go wrong if the culling kept stale depth or skipped stencil work: another target drawn in between,
// GL_ALWAYS and GL_GEQUAL pushing depth back, the culling turned off, the depth function turning round, writes masked off, polygon offset, a
// scissored depth clear, clears to 0.3 and to 0, the depth test off, interpenetrating quads, a second pass at equal
// depth, the stencil test, stencil counted on depth failure (shadow volumes) and on stencil failure behind nearer
// geometry, stencil kept through a depth-only glClear, and degenerate depth ranges (glDepthRange(n, n)) on a perspective
// grid. Then more framebuffer objects than there are spare tiles and
// compression tags, deleted and made again (tiles and tags given back and taken again).
//     gl_depth_culling: PASS|FAIL <target>: <scene> (<what the pixels show>)
// then "gl_depth_culling: done, P passed, F failed", and the status stays up over a dark grey screen.

#include <GL/gl.h>
#include <GL/glext.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;
using namespace xodk::graphics;

namespace {

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;
// The layers of the timing scene, the frames timed (the first is left out), and the side of its textures.
constexpr int LAYERS = 16;
constexpr int FRAMES = 4;
constexpr int TEXTURE_SIDE = 256;
// The 3D class's occlusion culling with both bits on (bit 0 culls by depth, bit 1 by stencil), as on 24-bit targets.
constexpr uint32_t OCCLUSION_CULLING_ON = NV097_SET_OCCLUDE_ZSTENCIL_EN_OCCLUDE_ZEN | NV097_SET_OCCLUDE_ZSTENCIL_EN_OCCLUDE_STENCIL_EN;
// The 16-bit target is wider, so its line fits a tile pitch (2048 bytes) and it gets a tile and compression tags.
constexpr int WIDTH_16_BIT = 1024;
// The jagged depth frame: cells of this many pixels, each corner at its own depth.
constexpr int JAGGED_CELL = 8;
// Framebuffer objects made beyond the two timed ones: more than the GPU's five spare tiles.
constexpr int EXTRA_FRAMEBUFFERS = 6;

int passed = 0;
int failed = 0;
double cyclesPerMicrosecond = 733.0;
// Whether this GPU culls at all (the window's first timing says): xemu does not, and its timings vary too much to compare.
bool gpuCulls = false;

// Counts and logs a check: "gl_depth_culling: PASS|FAIL <target>: <check> (<detail>)".
void Report(bool ok, const char *target, const char *check, const char *detail)
{
    if (ok)
        passed++;
    else
        failed++;
    status::Report(ok ? status::Verdict::PASS : status::Verdict::FAIL, "gl_depth_culling: %s %s: %s (%s)\n", ok ? "PASS" : "FAIL", target, check, detail);
}

// --- Targets

// A framebuffer object with a colour renderbuffer and a depth (and stencil) renderbuffer of the window's size.
struct Framebuffer {
    GLuint name = 0;
    GLuint color = 0;
    GLuint depth = 0;
};

struct Target {
    const char *name;  // first, so a target can be written {name, ...}
    GLuint framebuffer;  // 0: the window
    bool stencil;
    bool culled;  // the GPU culls in its depth buffer
};

Framebuffer MakeFramebuffer(GLenum depthFormat, int width = WIDTH)
{
    Framebuffer framebuffer;
    glGenFramebuffersEXT(1, &framebuffer.name);
    glGenRenderbuffersEXT(1, &framebuffer.color);
    glGenRenderbuffersEXT(1, &framebuffer.depth);
    glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, framebuffer.color);
    glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_RGBA8, width, HEIGHT);
    glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, framebuffer.depth);
    glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, depthFormat, width, HEIGHT);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, framebuffer.name);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_RENDERBUFFER_EXT, framebuffer.color);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, framebuffer.depth);
    if (depthFormat == GL_DEPTH24_STENCIL8_EXT)
        glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, framebuffer.depth);
    if (glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) != GL_FRAMEBUFFER_COMPLETE_EXT)
        std::printf("gl_depth_culling: a framebuffer object is not complete\n");
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    return framebuffer;
}

void DeleteFramebuffer(Framebuffer &framebuffer)
{
    glDeleteFramebuffersEXT(1, &framebuffer.name);
    glDeleteRenderbuffersEXT(1, &framebuffer.color);
    glDeleteRenderbuffersEXT(1, &framebuffer.depth);
    framebuffer = Framebuffer{};
}

// --- Drawing

using Color = std::array<GLubyte, 3>;
constexpr Color RED = {255, 0, 0};
constexpr Color GREEN = {0, 255, 0};
constexpr Color BLUE = {0, 0, 255};
constexpr Color WHITE = {255, 255, 255};

GLuint textures[4] = {};

// Four mipmapped textures of noise, modulated together on the four units.
void MakeTextures()
{
    std::vector<uint32_t> texels(TEXTURE_SIDE * TEXTURE_SIDE);
    uint32_t seed = 12345;
    glGenTextures(4, textures);
    for (int unit = 0; unit < 4; unit++) {
        for (uint32_t &texel : texels) {
            seed = seed * 1664525u + 1013904223u;
            texel = (seed >> 8) | 0xFF808080u;
        }
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, textures[unit]);
        glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TEXTURE_SIDE, TEXTURE_SIDE, 0, GL_BGRA, GL_UNSIGNED_BYTE, texels.data());
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    }
}

void SetTexturing(bool on)
{
    for (int unit = 3; unit >= 0; unit--) {
        glActiveTexture(GL_TEXTURE0 + unit);
        if (on)
            glEnable(GL_TEXTURE_2D);
        else
            glDisable(GL_TEXTURE_2D);
    }
}

// A rectangle in window coordinates at depth (0 near to 1 far), in one colour, each unit's coordinates scaled apart.
void DrawRectangle(float left, float bottom, float right, float top, float depth, const Color &color)
{
    const float corners[4][2] = {{left, bottom}, {right, bottom}, {right, top}, {left, top}};
    glColor4ub(color[0], color[1], color[2], 255);
    glBegin(GL_QUADS);
    for (const auto &corner : corners) {
        for (int unit = 0; unit < 4; unit++) {
            float scale = (2.0f + static_cast<float>(unit)) / WIDTH;
            glMultiTexCoord2f(GL_TEXTURE0 + unit, corner[0] * scale + depth, corner[1] * scale);
        }
        glVertex3f(corner[0], corner[1], -depth);
    }
    glEnd();
}

void DrawFull(float depth, const Color &color)
{
    DrawRectangle(0.0f, 0.0f, WIDTH, HEIGHT, depth, color);
}

void DrawLeft(float depth, const Color &color)
{
    DrawRectangle(0.0f, 0.0f, WIDTH / 2.0f, HEIGHT, depth, color);
}

void DrawRight(float depth, const Color &color)
{
    DrawRectangle(WIDTH / 2.0f, 0.0f, WIDTH, HEIGHT, depth, color);
}

// The timing scene's layers, nearest first or farthest first.
void DrawLayers(bool frontToBack)
{
    for (int index = 0; index < LAYERS; index++) {
        int layer = frontToBack ? index : LAYERS - 1 - index;
        DrawFull(0.1f + 0.05f * static_cast<float>(layer), {static_cast<GLubyte>(255 - layer * 12), 200, static_cast<GLubyte>(layer * 12)});
    }
}

void SetOcclusionCulling(uint32_t value)
{
    gpu::PushBuffer push = gpu::BeginPush();
    push.Method(NV097_SET_OCCLUDE_ZSTENCIL_EN, value);
    gpu::EndPush(push);
}

// The GL's own switch for the culling (gl::SetDepthCullingEnabled), which takes effect at the next draw.
void SetDepthCulling(bool enabled)
{
    bool taken = gl::SetDepthCullingEnabled(enabled);
    GLenum error = glGetError();
    if (!taken || error != GL_NO_ERROR) {
        char detail[64];
        std::snprintf(detail, sizeof(detail), "%s, GL error 0x%04X", taken ? "taken" : "refused", error);
        Report(false, "context", enabled ? "SetDepthCullingEnabled(true)" : "SetDepthCullingEnabled(false)", detail);
    }
}

// A frame of jagged depth over the window: cells whose corners each have their own depth, so few 64-byte packets of the
// depth buffer can be stored compressed.
void DrawJaggedDepth()
{
    std::vector<float> corners;
    uint32_t seed = 777;
    auto depthAt = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return -(0.2f + 0.7f * static_cast<float>(seed >> 8) / 16777216.0f);
    };
    for (int y = 0; y < HEIGHT; y += JAGGED_CELL) {
        for (int x = 0; x < WIDTH; x += JAGGED_CELL) {
            const float cell[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
            for (const auto &corner : cell) {
                corners.push_back(static_cast<float>(x) + corner[0] * JAGGED_CELL);
                corners.push_back(static_cast<float>(y) + corner[1] * JAGGED_CELL);
                corners.push_back(depthAt());
            }
        }
    }
    glColor4ub(90, 90, 90, 255);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, corners.data());
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(corners.size() / 3));
    glDisableClientState(GL_VERTEX_ARRAY);
}

// Clears the window's depth to 1 (and its stencil to 0 with withStencil) as the methods alone, past the GL.
void ClearDepthWithMethods(bool withStencil)
{
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetClearRectangleHorizontal(0, WIDTH)
        .SetClearRectangleVertical(0, HEIGHT)
        .SetDepthStencilClearValue(0xFFFFFF00)
        .SetColorClearValue(0)
        .ClearSurface(withStencil ? gpu::CLEAR_DEPTH | gpu::CLEAR_STENCIL : gpu::CLEAR_DEPTH);
    gpu::EndPush(push);
}

// --- Timing

enum class DepthClear : uint8_t {
    DEPTH_METHOD,
    DEPTH_AND_STENCIL_METHOD,
    DEPTH_GL_CLEAR,
};

// The fastest frame of the layers front to back after a frame of jagged depth and clear, in microseconds.
double TimeLayersAfterJaggedDepth(DepthClear clear)
{
    double fastest = 1e30;
    for (int frame = 0; frame < FRAMES; frame++) {
        SetTexturing(false);
        glClear(GL_COLOR_BUFFER_BIT);
        DrawJaggedDepth();
        SetTexturing(true);
        glFinish();
        uint64_t start = __builtin_ia32_rdtsc();
        if (clear == DepthClear::DEPTH_GL_CLEAR)
            glClear(GL_DEPTH_BUFFER_BIT);
        else
            ClearDepthWithMethods(clear == DepthClear::DEPTH_AND_STENCIL_METHOD);
        DrawLayers(true);
        glFinish();
        double microseconds = static_cast<double>(__builtin_ia32_rdtsc() - start) / cyclesPerMicrosecond;
        if (frame > 0 && microseconds < fastest)
            fastest = microseconds;
        gl::SwapBuffers();
    }
    return fastest;
}

void TimeDepthClears()
{
    status::SetDetail("depth clears");
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glDepthFunc(GL_LEQUAL);
    double depthOnly = TimeLayersAfterJaggedDepth(DepthClear::DEPTH_METHOD);
    double depthAndStencil = TimeLayersAfterJaggedDepth(DepthClear::DEPTH_AND_STENCIL_METHOD);
    double glDepth = TimeLayersAfterJaggedDepth(DepthClear::DEPTH_GL_CLEAR);
    SetTexturing(false);
    std::printf("gl_depth_culling: RESULT window after jagged depth: depth clear %.0f us, depth and stencil clear %.0f us, glClear %.0f us\n",
                depthOnly, depthAndStencil, glDepth);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "%.1f ms against %.1f ms for depth and stencil", glDepth / 1000.0, depthAndStencil / 1000.0);
    Report(glDepth < depthAndStencil * 1.1, "window", "glClear(GL_DEPTH_BUFFER_BIT) as fast as a depth and stencil clear", detail);
}

// The fastest frame of the layers, in microseconds.
double TimeLayers(bool frontToBack)
{
    double fastest = 1e30;
    for (int frame = 0; frame < FRAMES; frame++) {
        glFinish();
        uint64_t start = __builtin_ia32_rdtsc();
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        DrawLayers(frontToBack);
        glFinish();
        double microseconds = static_cast<double>(__builtin_ia32_rdtsc() - start) / cyclesPerMicrosecond;
        if (frame > 0 && microseconds < fastest)
            fastest = microseconds;
        gl::SwapBuffers();
    }
    return fastest;
}

void TimeTarget(const Target &target)
{
    status::SetDetail("timing %s", target.name);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, target.framebuffer);
    glDepthFunc(GL_LEQUAL);
    SetTexturing(true);
    double culledFront = TimeLayers(true);
    double culledBack = TimeLayers(false);
    SetOcclusionCulling(0);
    double methodUnculledFront = TimeLayers(true);
    SetOcclusionCulling(OCCLUSION_CULLING_ON);
    SetDepthCulling(false);
    // A stencil state change sends the culling again: it must stay off.
    glStencilFunc(GL_ALWAYS, 0, 0xFF);
    double unculledFront = TimeLayers(true);
    SetDepthCulling(true);
    double culledAgain = TimeLayers(true);
    SetTexturing(false);
    std::printf("gl_depth_culling: RESULT %s culled front %.0f us back %.0f us unculled front %.0f us (method %.0f us) culled again %.0f us\n",
                target.name, culledFront, culledBack, unculledFront, methodUnculledFront, culledAgain);
    char detail[96];
    if (target.framebuffer == 0)
        gpuCulls = culledFront < methodUnculledFront / 2.0;
    std::snprintf(detail, sizeof(detail), "%.1f ms, the method %.1f ms", unculledFront / 1000.0, methodUnculledFront / 1000.0);
    if (unculledFront > methodUnculledFront * 0.85 && unculledFront < methodUnculledFront * 1.15)
        Report(true, target.name, "SetDepthCullingEnabled(false) costs what the method does", detail);
    else if (gpuCulls)
        Report(false, target.name, "SetDepthCullingEnabled(false) costs what the method does", detail);
    else
        status::Report(status::Verdict::DEVIATION, "gl_depth_culling: DEVIATION %s: switch and method not compared (%s; xemu does not cull)\n",
                       target.name, detail);
    std::snprintf(detail, sizeof(detail), "%.1f ms against %.1f ms unculled", culledAgain / 1000.0, unculledFront / 1000.0);
    if (target.culled && culledAgain < unculledFront / 2.0)
        Report(true, target.name, "SetDepthCullingEnabled(true) culls again", detail);
    else if (target.culled)
        status::Report(status::Verdict::DEVIATION, "gl_depth_culling: DEVIATION %s: not culled again (%s; xemu does not cull)\n", target.name, detail);
    std::snprintf(detail, sizeof(detail), "%.1f ms against %.1f ms unculled", culledFront / 1000.0, unculledFront / 1000.0);
    if (!target.culled) {
        status::Report(status::Verdict::INFO, "gl_depth_culling: INFO %s: not culled, as the GPU does not cull Z16 (%s)\n", target.name, detail);
        return;
    }
    if (culledFront < unculledFront / 2.0) {
        Report(true, target.name, "front to back is culled", detail);
        return;
    }
    status::Report(status::Verdict::DEVIATION, "gl_depth_culling: DEVIATION %s: front to back is not culled (%s; xemu does not cull)\n", target.name,
                   detail);
}

// --- Correctness

// The colour a pixel of the bound target shows: "red", "green", "blue", "black" or "other".
const char *ColorAt(int x, int y)
{
    GLubyte pixel[4] = {};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    int red = pixel[0];
    int green = pixel[1];
    int blue = pixel[2];
    if (red > 128 && green < 64 && blue < 64)
        return "red";
    if (green > 128 && red < 64 && blue < 64)
        return "green";
    if (blue > 128 && red < 64 && green < 64)
        return "blue";
    if (red < 32 && green < 32 && blue < 32)
        return "black";
    return "other";
}

// Checks the colours of the left and right halves (a quarter and three quarters across).
void Check(const Target &target, const char *scene, const char *left, const char *right)
{
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, target.framebuffer);
    const char *leftShown = ColorAt(WIDTH / 4, HEIGHT / 2);
    const char *rightShown = ColorAt(3 * WIDTH / 4, HEIGHT / 2);
    char detail[96];
    std::snprintf(detail, sizeof(detail), "left %s, right %s; want %s, %s", leftShown, rightShown, left, right);
    Report(std::strcmp(leftShown, left) == 0 && std::strcmp(rightShown, right) == 0, target.name, scene, detail);
}

void BeginScene(const Target &target)
{
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, target.framebuffer);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthFunc(GL_LEQUAL);
    glClearDepth(1.0);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

void CheckStencil(const Target &target)
{
    BeginScene(target);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 1, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glDepthMask(GL_FALSE);
    DrawLeft(0.5f, WHITE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glStencilFunc(GL_EQUAL, 1, 0xFF);
    DrawFull(0.6f, GREEN);
    glStencilFunc(GL_EQUAL, 0, 0xFF);
    DrawFull(0.6f, BLUE);
    glDisable(GL_STENCIL_TEST);
    Check(target, "stencil equal to 1, then to 0", "green", "blue");
}

// Stencil counted for hidden pixels: on depth failure (shadow volumes counted with GL_INCR on depth fail), and on
// stencil failure (GL_NEVER with GL_INCR on fail), each for a quad on the left behind a nearer red one.
void CheckStencilBehindNearer(const Target &target)
{
    const GLenum functions[2] = {GL_ALWAYS, GL_NEVER};
    const char *scenes[2] = {"stencil counted on depth failure behind nearer", "stencil counted on stencil failure behind nearer"};
    for (int variant = 0; variant < 2; variant++) {
        BeginScene(target);
        DrawFull(0.3f, RED);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(functions[variant], 0, 0xFF);
        if (variant == 0)
            glStencilOp(GL_KEEP, GL_INCR, GL_KEEP);
        else
            glStencilOp(GL_INCR, GL_KEEP, GL_KEEP);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glDepthMask(GL_FALSE);
        DrawLeft(0.6f, WHITE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
        glStencilFunc(GL_EQUAL, 1, 0xFF);
        DrawFull(0.1f, BLUE);
        glDisable(GL_STENCIL_TEST);
        Check(target, scenes[variant], "blue", "red");
    }
}

// Stencil written on the left by a draw stays through glClear(GL_DEPTH_BUFFER_BIT), which XODK clears with the stencil
// only while no draw has written it.
void CheckStencilAfterDepthClear(const Target &target)
{
    BeginScene(target);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 1, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    DrawLeft(0.5f, WHITE);
    glDisable(GL_STENCIL_TEST);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_STENCIL_TEST);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glStencilFunc(GL_EQUAL, 1, 0xFF);
    DrawFull(0.5f, GREEN);
    glDisable(GL_STENCIL_TEST);
    Check(target, "stencil kept through a depth-only glClear", "green", "black");
}

// Two quads crossing in the middle: the red one nearer on the left, the green one nearer on the right.
void CheckInterpenetrating(const Target &target)
{
    BeginScene(target);
    glBegin(GL_QUADS);
    glColor4ub(255, 0, 0, 255);
    glVertex3f(0.0f, 0.0f, -0.2f);
    glVertex3f(WIDTH, 0.0f, -0.8f);
    glVertex3f(WIDTH, HEIGHT, -0.8f);
    glVertex3f(0.0f, HEIGHT, -0.2f);
    glColor4ub(0, 255, 0, 255);
    glVertex3f(0.0f, 0.0f, -0.8f);
    glVertex3f(WIDTH, 0.0f, -0.2f);
    glVertex3f(WIDTH, HEIGHT, -0.2f);
    glVertex3f(0.0f, HEIGHT, -0.8f);
    glEnd();
    Check(target, "interpenetrating quads", "red", "green");
}

// Degenerate depth ranges, glDepthRange(n, n), as titles use to draw a sky at the far plane: a perspective plane filling
// the viewport, drawn as a grid of triangles with LEQUAL against depth cleared to 1, must write every pixel. The GPU
// computes window depth as z / w in single precision and culls fragments outside the depth range (SET_ZMIN_MAX_CONTROL),
// so a zero-width cull range used to discard a varying part of each triangle on a console.
void CheckDegenerateDepthRanges(const Target &target)
{
    constexpr GLclampd DEPTHS[] = {1.0, 0.99999, 0.5, 0.0};
    constexpr int GRID = 16;
    // The plane's corners: the bottom edge 1.5 units away, the top edge 60, each 2% beyond the frustum's sides.
    constexpr float NEAR_DISTANCE = 1.5f;
    constexpr float FAR_DISTANCE = 60.0f;
    constexpr float OVERSCAN = 1.02f;
    static std::vector<GLubyte> pixels(static_cast<size_t>(WIDTH) * HEIGHT * 4);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glFrustum(-1.0, 1.0, -0.75, 0.75, 1.0, 100.0);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    for (GLclampd depth : DEPTHS) {
        BeginScene(target);
        SetTexturing(false);
        glDepthRange(depth, depth);
        glColor4ub(GREEN[0], GREEN[1], GREEN[2], 255);
        auto corner = [](int column, int row, float *point) {
            float across = static_cast<float>(column) / GRID * 2.0f - 1.0f;
            float distance = NEAR_DISTANCE + (FAR_DISTANCE - NEAR_DISTANCE) * static_cast<float>(row) / GRID;
            float up = static_cast<float>(row) / GRID * 2.0f - 1.0f;
            point[0] = across * distance * OVERSCAN;
            point[1] = up * 0.75f * distance * OVERSCAN;
            point[2] = -distance;
        };
        glBegin(GL_TRIANGLES);
        for (int row = 0; row < GRID; row++) {
            for (int column = 0; column < GRID; column++) {
                float points[4][3];
                corner(column, row, points[0]);
                corner(column + 1, row, points[1]);
                corner(column + 1, row + 1, points[2]);
                corner(column, row + 1, points[3]);
                for (int index : {0, 1, 2, 0, 2, 3})
                    glVertex3fv(points[index]);
            }
        }
        glEnd();
        glDepthRange(0.0, 1.0);
        glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        int written = 0;
        for (size_t pixel = 0; pixel < pixels.size(); pixel += 4) {
            if (pixels[pixel + 1] > 128 && pixels[pixel] < 64)
                written++;
        }
        char scene[64];
        std::snprintf(scene, sizeof(scene), "glDepthRange(%g, %g) writes every pixel", depth, depth);
        char detail[64];
        std::snprintf(detail, sizeof(detail), "%d of %d pixels", written, WIDTH * HEIGHT);
        Report(written == WIDTH * HEIGHT, target.name, scene, detail);
    }
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
}

// The scenes on target; other is another target drawn into in between.
void CheckScenes(const Target &target, const Target &other)
{
    status::SetDetail("scenes %s", target.name);
    SetDepthCulling(false);
    BeginScene(target);
    DrawLeft(0.3f, RED);
    DrawFull(0.6f, GREEN);
    Check(target, "the culling turned off (nearer kept, farther hidden)", "red", "green");
    SetDepthCulling(true);

    BeginScene(target);
    DrawFull(0.9f, RED);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, other.framebuffer);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    DrawFull(0.1f, BLUE);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, target.framebuffer);
    DrawFull(0.5f, GREEN);
    Check(target, "another target drawn nearer in between", "green", "green");

    BeginScene(target);
    DrawFull(0.1f, RED);
    glDepthFunc(GL_ALWAYS);
    DrawFull(0.9f, BLUE);
    glDepthFunc(GL_LEQUAL);
    DrawFull(0.5f, GREEN);
    Check(target, "GL_ALWAYS pushes depth back", "green", "green");

    BeginScene(target);
    glDepthFunc(GL_LESS);
    DrawFull(0.5f, RED);
    glDepthFunc(GL_GREATER);
    DrawLeft(0.7f, GREEN);
    DrawRight(0.3f, BLUE);
    Check(target, "GL_LESS then GL_GREATER", "green", "red");

    BeginScene(target);
    DrawFull(0.5f, RED);
    glDepthFunc(GL_GEQUAL);
    DrawFull(0.7f, GREEN);
    glDepthFunc(GL_LEQUAL);
    DrawLeft(0.6f, BLUE);
    Check(target, "GL_GEQUAL pushes depth back, then GL_LEQUAL", "blue", "green");

    BeginScene(target);
    glDepthMask(GL_FALSE);
    DrawFull(0.1f, RED);
    glDepthMask(GL_TRUE);
    DrawFull(0.5f, GREEN);
    Check(target, "depth writes masked off", "green", "green");

    BeginScene(target);
    glDepthFunc(GL_LESS);
    DrawFull(0.5f, RED);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(0.0f, -64.0f);
    DrawFull(0.5f, GREEN);
    glDisable(GL_POLYGON_OFFSET_FILL);
    Check(target, "polygon offset toward the viewer", "green", "green");

    BeginScene(target);
    DrawFull(0.1f, RED);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, WIDTH / 2, HEIGHT);
    glClear(GL_DEPTH_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    DrawFull(0.5f, GREEN);
    Check(target, "depth clear of the left half", "green", "red");

    BeginScene(target);
    glClearDepth(0.3);
    glClear(GL_DEPTH_BUFFER_BIT);
    DrawLeft(0.5f, RED);
    DrawRight(0.2f, GREEN);
    Check(target, "depth cleared to 0.3", "black", "green");

    BeginScene(target);
    glClearDepth(0.0);
    glClear(GL_DEPTH_BUFFER_BIT);
    glDepthFunc(GL_GREATER);
    DrawFull(0.5f, RED);
    DrawLeft(0.4f, GREEN);
    DrawRight(0.6f, BLUE);
    Check(target, "GL_GREATER from depth cleared to 0", "red", "blue");

    BeginScene(target);
    DrawFull(0.2f, RED);
    glDisable(GL_DEPTH_TEST);
    DrawFull(0.9f, BLUE);
    glEnable(GL_DEPTH_TEST);
    DrawFull(0.5f, GREEN);
    Check(target, "the depth test off in between (no depth writes)", "blue", "blue");

    BeginScene(target);
    DrawFull(0.5f, RED);
    DrawFull(0.5f, GREEN);
    Check(target, "a second pass at equal depth", "green", "green");

    CheckInterpenetrating(target);
    CheckDegenerateDepthRanges(target);
    if (!target.stencil)
        return;
    CheckStencil(target);
    CheckStencilBehindNearer(target);
    CheckStencilAfterDepthClear(target);
}

// More depth renderbuffers than spare tiles, made, drawn, deleted and made again: each draws right, tiled or not.
void CheckManyFramebuffers()
{
    std::array<Framebuffer, EXTRA_FRAMEBUFFERS> framebuffers{};
    for (int round = 1; round <= 2; round++) {
        status::SetDetail("round %d", round);
        for (Framebuffer &framebuffer : framebuffers)
            framebuffer = MakeFramebuffer(GL_DEPTH24_STENCIL8_EXT);
        for (size_t index = 0; index < framebuffers.size(); index++) {
            char name[48];
            std::snprintf(name, sizeof(name), "extra framebuffer %u, round %d", static_cast<unsigned>(index + 1), round);
            Target target{name, framebuffers[index].name, true, false};
            BeginScene(target);
            DrawLeft(0.3f, RED);
            DrawFull(0.6f, GREEN);
            Check(target, "nearer kept, farther hidden", "red", "green");
        }
        for (Framebuffer &framebuffer : framebuffers)
            DeleteFramebuffer(framebuffer);
    }
}

}  // namespace

int main()
{
    if (!video::SetMode(WIDTH, HEIGHT, 32, video::DEFAULT_REFRESH_HZ))
        return 1;
    gl::ContextResult result = gl::ContextResult::SUCCESS;
    gl::Context *context = gl::CreateContext(gl::ContextAttributes{}, &result);
    if (context == nullptr || !gl::MakeCurrent(context)) {
        std::printf("gl_depth_culling: no context: %s\n", gl::DescribeContextResult(result));
        return 1;
    }
    if (!gl::SetSwapInterval(0))
        std::printf("gl_depth_culling: the swap interval stays as it was\n");
    std::printf("gl_depth_culling: start\n");
    status::Start("gl_depth_culling", 3, status::Display::OVER_GPU);
    uint64_t stamp = __builtin_ia32_rdtsc();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    cyclesPerMicrosecond = static_cast<double>(__builtin_ia32_rdtsc() - stamp) / 250000.0;

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, WIDTH, 0.0, HEIGHT, 0.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glEnable(GL_DEPTH_TEST);
    MakeTextures();
    Framebuffer depth24 = MakeFramebuffer(GL_DEPTH24_STENCIL8_EXT);
    Framebuffer depth16 = MakeFramebuffer(GL_DEPTH_COMPONENT16, WIDTH_16_BIT);
    const Target targets[] = {{"window", 0, true, true},
                              {"framebuffer Z24S8", depth24.name, true, true},
                              {"framebuffer Z16", depth16.name, false, false}};

    status::Begin("timing");
    for (const Target &target : targets)
        TimeTarget(target);
    TimeDepthClears();
    status::Begin("scenes");
    for (size_t index = 0; index < std::size(targets); index++)
        CheckScenes(targets[index], targets[(index + 1) % std::size(targets)]);
    status::Begin("framebuffer objects beyond the tiles");
    CheckManyFramebuffers();
    std::printf("gl_depth_culling: done, %d passed, %d failed\n", passed, failed);
    status::Finish();

    // A calm last screen: dark grey under the status (the timing scene's noise textures look like a broken picture).
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glClearColor(0.15f, 0.15f, 0.15f, 1.0f);
    for (;;) {
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        status::DrawOverFrame();
        gl::SwapBuffers();
    }
}
