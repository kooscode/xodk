// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A probe of what the NV2A needs for texture coordinate generation, clip planes and the separate specular colour, where
// tests/gl_state passed in xemu and failed on a 1.6 (2026-11-26): every generated coordinate read (0, 0, 0), the clip
// planes clipped nothing, and the separate specular highlight read blue 240 instead of 255. Each variant changes one
// suspect: it sets GL state, clears (which sends all of GL's state), sends its own methods over GL's (the GL core resends
// only state it changed, so they stay), draws and reads pixels back. One line per variant goes to the debug output:
//     gl_texgen_probe: variant K running
//     gl_texgen_probe: variant K <name>: matches yes|no ((x, y) r g b, expected r g b; ...)
// then "gl_texgen_probe: done, M of N match". "running" comes first, so a GPU halt names the variant.
//
// Reading it on a console (xemu matches every variant):
//   - 0-2: texture coordinates through a PASS_THROUGH stage that TEXTURE_CONTROL0 disables (as gl_state sent it) and
//     enables with a texture it never samples. 0 and 2 "no" with 1 "yes": a disabled stage ignores its coordinates (the
//     NV2A runs a stage only while TEXTURE_CONTROL0 enables it; nxdk_pgraph_tests' pixel shader tests say the same).
//   - 3-9: each generation mode on the enabled stage; a "no" here is a problem of that mode itself.
//   - 10-11: point sprites on stage 3, disabled (gl_state passed this way) and enabled.
//   - 12-16: a CLIP_PLANE stage with coordinates from the vertices, disabled then enabled; with GL's eye-linear
//     generation; the comparator's other sense; stage 3. 12 "no" with 13 "yes" is the same rule for clip planes.
//   - 17-18: GL's clip planes as the GL core sends them (the stages enabled): one plane, six planes on two stages.
//   - 19-26: the specular colour with a highlight at the half vector, single colour and separate, the secondary colour
//     alone, shininess 0, 1 and 20, specular 1 and 0.5, and the unlit colour sum as a control. The 1.6 read 222 and 240
//     of 255 for shininess 1 and 20, 120 of 128 at specular 0.5: the specular curve's value at N.H = 1 (the NV2A's
//     specular power is a rational curve of its coefficients, not pow), not a precision limit. With curves fitted to
//     f(1) = 1 every one reads 255 (128).
// The title then keeps drawing variant 17's clip plane for a screenshot.
// While the checks run the display shows the status screen (tests/common/test_status.hpp) in place of the GPU's frames;
// the frames drawn afterwards carry the status's name, counts and verdict at the top.

#include <GL/gl.h>
#include <GL/glext.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;
using namespace xodk::graphics;
using xodk::math::Vector3;

namespace {

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

// How long a variant waits for the GPU to finish its draw.
constexpr uint32_t GPU_TIMEOUT_MILLISECONDS = 1000;

// The texture an enabled stage gets: 4 x 4 x 4 bytes in a 128-byte aligned block; its seven methods.
constexpr size_t STAGE_TEXTURE_BYTES = 128;
constexpr size_t STAGE_TEXTURE_ALIGNMENT = 128;
constexpr size_t STAGE_ENABLE_WORDS = 7 * 2;

// --- Reading pixels back

struct Pixel {
    int red;
    int green;
    int blue;
};

// The back buffer's pixel at GL window coordinates (origin bottom left).
Pixel PixelAt(int x, int y)
{
    const auto *pixels = reinterpret_cast<const volatile uint32_t *>(gpu::GetBackBuffer());
    uint32_t pitch = gpu::GetFramebufferPitch() / sizeof(uint32_t);
    uint32_t value = pixels[static_cast<uint32_t>(HEIGHT - 1 - y) * pitch + static_cast<uint32_t>(x)];
    return Pixel{static_cast<int>((value >> 16) & 0xFF), static_cast<int>((value >> 8) & 0xFF), static_cast<int>(value & 0xFF)};
}

// A pixel a variant checks: the colour expected at (x, y), a channel of -1 not checked.
struct Check {
    int x = 0;
    int y = 0;
    int red = -1;
    int green = -1;
    int blue = -1;
    int tolerance = 6;
};

bool Near(int value, int expected, int tolerance)
{
    return expected < 0 || std::abs(value - expected) <= tolerance;
}

bool Matches(const Check &check, const Pixel &pixel)
{
    return Near(pixel.red, check.red, check.tolerance) && Near(pixel.green, check.green, check.tolerance) && Near(pixel.blue, check.blue, check.tolerance);
}

int Channel(float value)
{
    return static_cast<int>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

// Waits for GL's commands and the variant's own methods.
void WaitForGpu()
{
    glFinish();
    if (!gpu::WaitForFence(gpu::InsertFence(), GPU_TIMEOUT_MILLISECONDS))
        std::printf("gl_texgen_probe: the GPU did not finish within %u ms\n", GPU_TIMEOUT_MILLISECONDS);
}

// --- GL state every variant starts from

// x 0 to 640, y 0 to 480 (up), eye z from 1 to -1; no depth test, no culling.
void UseWindowProjection()
{
    glViewport(0, 0, WIDTH, HEIGHT);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, WIDTH, 0.0, HEIGHT, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
}

// Every state the variants change, back to GL's initial values.
void ResetState()
{
    static const GLenum CAPABILITIES[] = {
        GL_LIGHTING,        GL_LIGHT0,          GL_COLOR_SUM,       GL_TEXTURE_GEN_S,   GL_TEXTURE_GEN_T,   GL_TEXTURE_GEN_R, GL_TEXTURE_GEN_Q,
        GL_CLIP_PLANE0,     GL_CLIP_PLANE1,     GL_CLIP_PLANE2,     GL_CLIP_PLANE3,     GL_CLIP_PLANE4,     GL_CLIP_PLANE5,   GL_POINT_SPRITE,
    };
    for (GLenum capability : CAPABILITIES)
        glDisable(capability);
    glLightModeli(GL_LIGHT_MODEL_COLOR_CONTROL, GL_SINGLE_COLOR);
    glPointSize(1.0f);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    glNormal3f(0.0f, 0.0f, 1.0f);
    glSecondaryColor3f(0.0f, 0.0f, 0.0f);
    UseWindowProjection();
}

void ClearToBlack()
{
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

// --- Drawing

void DrawQuad(float x0, float y0, float x1, float y1, float z = 0.0f)
{
    glBegin(GL_QUADS);
    glVertex3f(x0, y0, z);
    glVertex3f(x1, y0, z);
    glVertex3f(x1, y1, z);
    glVertex3f(x0, y1, z);
    glEnd();
}

void DrawFullScreen()
{
    DrawQuad(0.0f, 0.0f, WIDTH, HEIGHT);
}

void DrawGreenFullScreen()
{
    glColor3f(0.0f, 1.0f, 0.0f);
    DrawFullScreen();
}

// 9 x 9 quads at eye depth -0.5 around the pixels a sphere or reflection map is checked at (per-vertex coordinates).
void DrawPatchesAtHalfDepth()
{
    for (const auto &[x, y] : {std::pair{320, 240}, std::pair{100, 400}})
        DrawQuad(static_cast<float>(x) - 4.0f, static_cast<float>(y) - 4.0f, static_cast<float>(x) + 5.0f, static_cast<float>(y) + 5.0f, -0.5f);
}

void DrawSprite()
{
    glBegin(GL_POINTS);
    glVertex3f(320.0f, 240.0f, 0.0f);
    glEnd();
}

// Every vertex attribute without components (type float, size 0, stride 0).
void ClearAttributeFormats(gpu::PushBuffer &push)
{
    for (uint32_t attribute = 0; attribute < 16; attribute++)
        push.SetVertexArrayFormat(static_cast<gpu::VertexAttribute>(attribute), gpu::VertexFormat::FLOAT, 0, 0);
}

// A full-screen green quad as vertex methods with GL's transform, each corner's coordinates on stage: s from -1 at the
// left to 1 at the right (0 at x 320), t and r 0 (GL's entry points have no texture coordinates before the texture work).
void DrawGreenQuadWithCoordinates(uint32_t stage)
{
    constexpr float CORNERS[4][2] = {{0.0f, 0.0f}, {WIDTH, 0.0f}, {WIDTH, HEIGHT}, {0.0f, HEIGHT}};
    gpu::PushBuffer push = gpu::BeginPush();
    ClearAttributeFormats(push);
    push.Begin(gpu::Primitive::QUADS);
    for (const auto &corner : CORNERS) {
        float s = corner[0] / (WIDTH / 2.0f) - 1.0f;
        push.SetColor(0.0f, 1.0f, 0.0f).SetTextureCoordinates(stage, s, 0.0f, 0.0f).Vertex(corner[0], corner[1], 0.0f, 1.0f);
    }
    push.End();
    gpu::EndPush(push);
}

// A full-screen quad as vertex methods whose stage 0 coordinates are (0.5, 0.25, 0.75) at every corner.
void DrawQuadWithConstantCoordinates()
{
    constexpr float CORNERS[4][2] = {{0.0f, 0.0f}, {WIDTH, 0.0f}, {WIDTH, HEIGHT}, {0.0f, HEIGHT}};
    gpu::PushBuffer push = gpu::BeginPush();
    ClearAttributeFormats(push);
    push.Begin(gpu::Primitive::QUADS);
    for (const auto &corner : CORNERS)
        push.SetColor(1.0f, 1.0f, 1.0f).SetTextureCoordinates(0, 0.5f, 0.25f, 0.75f).Vertex(corner[0], corner[1], 0.0f, 1.0f);
    push.End();
    gpu::EndPush(push);
}

// --- Pixel setups sent over GL's combiners

shader::PixelSetup coordinatesOfStage0;      // the colour is stage 0's (s, t, r), PASS_THROUGH
shader::PixelSetup coordinatesOfStage3;      // the same for stage 3
shader::PixelSetup clipOnStage0;             // stage 0 in CLIP_PLANE mode, killing where a coordinate is below 0
shader::PixelSetup clipOnStage0Reversed;     // the same, killing where s is at least 0
shader::PixelSetup clipOnStage3;             // stage 3 in CLIP_PLANE mode
shader::PixelSetup secondaryColorAlone;      // the colour is the secondary colour
void *stageTexture = nullptr;

bool Assemble(shader::PixelSetup &setup, const char *source)
{
    if (setup.Assemble(source) == shader::AssembleResult::SUCCESS)
        return true;
    std::printf("gl_texgen_probe: pixel setup: %s\n", setup.GetDiagnostic().message);
    return false;
}

bool PreparePixelSetups()
{
    bool assembled = Assemble(coordinatesOfStage0, "ps.1.1\ntexcoord t0\nmov r0, t0\n") && Assemble(coordinatesOfStage3, "ps.1.1\ntexcoord t3\nmov r0, t3\n")
                     && Assemble(clipOnStage0, "ps.1.1\ntexkill t0\nmov r0, v0\n") && Assemble(clipOnStage0Reversed, "ps.1.1\ntexkill t0\nmov r0, v0\n")
                     && Assemble(clipOnStage3, "ps.1.1\ntexkill t3\nmov r0, v0\n") && Assemble(secondaryColorAlone, "ps.1.1\nmov r0, v1\n");
    if (!assembled)
        return false;
    clipOnStage0Reversed.textureStages[0].killWhenNotNegative = 0x1;
    stageTexture = gpu::AllocateMemory(STAGE_TEXTURE_BYTES, STAGE_TEXTURE_ALIGNMENT);
    return stageTexture != nullptr;
}

// Stage enabled with a 4 x 4 A8R8G8B8 swizzled texture it never samples, 128-byte aligned with the pitch field at 64
// (the NV2A's rules), as SDL's renderer binds its textures.
void EnableStageWithoutTexture(uint32_t stage, gpu::PushBuffer &push)
{
    using gpu::TextureAddress;
    using gpu::TextureFilter;
    push.SetTextureOffset(stage, gpu::PhysicalAddressOf(stageTexture))
        .SetTextureFormat(stage, 2, false, gpu::BorderSource::COLOR, 2, gpu::TextureFormat::A8R8G8B8_SWIZZLED, 1, 2, 2, 0)
        .SetTextureControl0(stage, true, 0, 0)
        .SetTexturePitch(stage, 64)
        .SetTextureImageRectangle(stage, 4, 4)
        .SetTextureFilter(stage, 0, gpu::ConvolutionKernel::GAUSSIAN_3, TextureFilter::NEAREST, TextureFilter::NEAREST, false, false, false, false)
        .SetTextureAddress(stage, TextureAddress::CLAMP_TO_EDGE, false, TextureAddress::CLAMP_TO_EDGE, false, TextureAddress::CLAMP_TO_EDGE, false,
                           false);
}

// Sends setup; enables stage when it is 0 to 3 (-1: every stage as GL left it, disabled).
void SendSetup(const shader::PixelSetup &setup, int stage)
{
    gpu::PushBuffer push = gpu::Reserve(shader::PixelSetup::BIND_WORDS + STAGE_ENABLE_WORDS);
    setup.Write(push);
    if (stage >= 0)
        EnableStageWithoutTexture(static_cast<uint32_t>(stage), push);
    gpu::EndPush(push);
}

void ShowStage0Disabled()
{
    SendSetup(coordinatesOfStage0, -1);
}

void ShowStage0Enabled()
{
    SendSetup(coordinatesOfStage0, 0);
}

void ShowStage3Disabled()
{
    SendSetup(coordinatesOfStage3, -1);
}

void ShowStage3Enabled()
{
    SendSetup(coordinatesOfStage3, 3);
}

void ClipOnStage0Disabled()
{
    SendSetup(clipOnStage0, -1);
}

void ClipOnStage0Enabled()
{
    SendSetup(clipOnStage0, 0);
}

void ClipOnStage0ReversedEnabled()
{
    SendSetup(clipOnStage0Reversed, 0);
}

void ClipOnStage3Enabled()
{
    SendSetup(clipOnStage3, 3);
}

void ShowSecondaryColorAlone()
{
    SendSetup(secondaryColorAlone, -1);
}

void DrawGreenQuadWithStage0Coordinates()
{
    DrawGreenQuadWithCoordinates(0);
}

void DrawGreenQuadWithStage3Coordinates()
{
    DrawGreenQuadWithCoordinates(3);
}

// --- Texture coordinate generation (GL's state)

const GLfloat S_PLANE[4] = {1.0f / WIDTH, 0.0f, 0.0f, 0.0f};
const GLfloat T_PLANE[4] = {0.0f, 1.0f / HEIGHT, 0.0f, 0.0f};

void UseGeneration(GLenum coordinate, GLenum mode)
{
    glTexGeni(coordinate, GL_TEXTURE_GEN_MODE, static_cast<GLint>(mode));
    glEnable(GL_TEXTURE_GEN_S + (coordinate - GL_S));
}

void UseObjectLinear()
{
    glTexGenfv(GL_S, GL_OBJECT_PLANE, S_PLANE);
    glTexGenfv(GL_T, GL_OBJECT_PLANE, T_PLANE);
    UseGeneration(GL_S, GL_OBJECT_LINEAR);
    UseGeneration(GL_T, GL_OBJECT_LINEAR);
}

// The eye plane is taken through the inverse of the model-view matrix of its time: x shifted by 64.
void UseShiftedEyeLinear()
{
    glTranslatef(64.0f, 0.0f, 0.0f);
    glTexGenfv(GL_S, GL_EYE_PLANE, S_PLANE);
    glLoadIdentity();
    UseGeneration(GL_S, GL_EYE_LINEAR);
}

void UseNormalMap()
{
    glNormal3f(0.6f, 0.8f, 0.0f);
    UseGeneration(GL_S, GL_NORMAL_MAP);
    UseGeneration(GL_T, GL_NORMAL_MAP);
    UseGeneration(GL_R, GL_NORMAL_MAP);
}

void UseSphereMap()
{
    UseGeneration(GL_S, GL_SPHERE_MAP);
    UseGeneration(GL_T, GL_SPHERE_MAP);
}

void UseReflectionMap()
{
    UseGeneration(GL_S, GL_REFLECTION_MAP);
    UseGeneration(GL_T, GL_REFLECTION_MAP);
    UseGeneration(GL_R, GL_REFLECTION_MAP);
}

// UseObjectLinear under a texture matrix that halves s and t.
void UseHalvedObjectLinear()
{
    UseObjectLinear();
    glMatrixMode(GL_TEXTURE);
    glScalef(0.5f, 0.5f, 1.0f);
    glMatrixMode(GL_MODELVIEW);
}

// s and t as UseObjectLinear, r the constant 0.25 and q 1: every coordinate's generation word.
void UseObjectLinearOnAllFour()
{
    static const GLfloat R_PLANE[4] = {0.0f, 0.0f, 0.0f, 0.25f};
    static const GLfloat Q_PLANE[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    UseObjectLinear();
    glTexGenfv(GL_R, GL_OBJECT_PLANE, R_PLANE);
    glTexGenfv(GL_Q, GL_OBJECT_PLANE, Q_PLANE);
    UseGeneration(GL_R, GL_OBJECT_LINEAR);
    UseGeneration(GL_Q, GL_OBJECT_LINEAR);
}

void UseSprites()
{
    glEnable(GL_POINT_SPRITE);
    glPointSize(32.0f);
}

// s = x - 320 by eye-linear generation (t and r 0, q 1), for a CLIP_PLANE stage 0.
void UseEyeLinearClipCoordinates()
{
    static const GLfloat S_CLIP[4] = {1.0f, 0.0f, 0.0f, -320.0f};
    static const GLfloat ZERO[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    static const GLfloat ONE[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    glTexGenfv(GL_S, GL_EYE_PLANE, S_CLIP);
    glTexGenfv(GL_T, GL_EYE_PLANE, ZERO);
    glTexGenfv(GL_R, GL_EYE_PLANE, ZERO);
    glTexGenfv(GL_Q, GL_EYE_PLANE, ONE);
    for (GLenum coordinate : {GL_S, GL_T, GL_R, GL_Q})
        UseGeneration(coordinate, GL_EYE_LINEAR);
}

// --- GL's clip planes

void UseOneClipPlane()
{
    static const GLdouble RIGHT_OF_320[4] = {1.0, 0.0, 0.0, -320.0};
    glClipPlane(GL_CLIP_PLANE0, RIGHT_OF_320);
    glEnable(GL_CLIP_PLANE0);
}

// A box from (100, 100) to (540, 380) and depth -0.5 to 0.5: stages 3 and 2.
void UseSixClipPlanes()
{
    static const GLdouble PLANES[6][4] = {{1, 0, 0, -100}, {-1, 0, 0, 540}, {0, 1, 0, -100}, {0, -1, 0, 380}, {0, 0, 1, 0.5}, {0, 0, -1, 0.5}};
    for (int plane = 0; plane < 6; plane++) {
        glClipPlane(GL_CLIP_PLANE0 + static_cast<GLenum>(plane), PLANES[plane]);
        glEnable(GL_CLIP_PLANE0 + static_cast<GLenum>(plane));
    }
}

// --- The specular colour

// A directional light along the view (the half vector is the normal (0, 0, 1)): diffuse red 0.5, the highlight blue.
void UseSpecularScene(GLenum control, GLfloat shininess, GLfloat specular)
{
    static const GLfloat BLACK[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    static const GLfloat WHITE[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    static const GLfloat DIRECTIONAL[4] = {0.0f, 0.0f, 1.0f, 0.0f};
    static const GLfloat DIFFUSE[4] = {0.5f, 0.0f, 0.0f, 1.0f};
    const GLfloat highlight[4] = {0.0f, 0.0f, specular, 1.0f};
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, BLACK);
    glLightModeli(GL_LIGHT_MODEL_COLOR_CONTROL, static_cast<GLint>(control));
    glLightfv(GL_LIGHT0, GL_POSITION, DIRECTIONAL);
    glLightfv(GL_LIGHT0, GL_AMBIENT, BLACK);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, WHITE);
    glLightfv(GL_LIGHT0, GL_SPECULAR, WHITE);
    glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT, BLACK);
    glMaterialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, DIFFUSE);
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, highlight);
    glMaterialfv(GL_FRONT_AND_BACK, GL_EMISSION, BLACK);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, shininess);
    glNormal3f(0.0f, 0.0f, 1.0f);
}

void UseSingleShininess20()
{
    UseSpecularScene(GL_SINGLE_COLOR, 20.0f, 1.0f);
}

void UseSeparateShininess20()
{
    UseSpecularScene(GL_SEPARATE_SPECULAR_COLOR, 20.0f, 1.0f);
}

void UseSeparateShininess0()
{
    UseSpecularScene(GL_SEPARATE_SPECULAR_COLOR, 0.0f, 1.0f);
}

void UseSeparateShininess1()
{
    UseSpecularScene(GL_SEPARATE_SPECULAR_COLOR, 1.0f, 1.0f);
}

void UseSeparateHalfSpecular()
{
    UseSpecularScene(GL_SEPARATE_SPECULAR_COLOR, 20.0f, 0.5f);
}

void UseSingleHalfSpecular()
{
    UseSpecularScene(GL_SINGLE_COLOR, 20.0f, 0.5f);
}

void UseUnlitColorSum()
{
    glEnable(GL_COLOR_SUM);
    glColor3f(0.5f, 0.0f, 0.0f);
    glSecondaryColor3f(0.0f, 0.0f, 1.0f);
}

// --- Expected values

// GL's sphere map coordinates at window pixel (x, y) of a surface at eye depth -0.5 facing the viewer (§2.11.4).
Check SphereMapAt(int x, int y)
{
    Vector3 u = xodk::math::Normalize(Vector3{static_cast<float>(x), static_cast<float>(y), -0.5f});
    Vector3 reflected{u.x, u.y, -u.z};
    float m = 2.0f * xodk::math::Length(Vector3{reflected.x, reflected.y, reflected.z + 1.0f});
    return Check{x, y, Channel(reflected.x / m + 0.5f), Channel(reflected.y / m + 0.5f), -1};
}

// GL's reflection map at window pixel (x, y) of the same surface: the reflected eye direction.
Check ReflectionMapAt(int x, int y)
{
    Vector3 u = xodk::math::Normalize(Vector3{static_cast<float>(x), static_cast<float>(y), -0.5f});
    return Check{x, y, Channel(u.x), Channel(u.y), -1};
}

// --- The variants

struct Variant {
    const char *name;
    void (*setUp)();          // GL state before the clear that sends all of GL's state; may be null
    void (*overrideState)();  // methods sent after that clear, over GL's state; may be null
    void (*draw)();
    Check checks[2];
    int checkCount;
    // A control that runs a stage disabled on purpose: on a console it must not match (a disabled stage
    // reads black), so not matching is its pass; xemu runs disabled stages, which is reported as a deviation.
    bool mustNotMatchOnConsole = false;
};

const Variant VARIANTS[] = {
    // Texture coordinates through PASS_THROUGH.
    {"pass-through, stage 0 disabled, vertex coordinates (0.5, 0.25, 0.75)", nullptr, ShowStage0Disabled, DrawQuadWithConstantCoordinates,
     {{320, 240, 128, 64, 191}}, 1, true},
    {"pass-through, stage 0 enabled with a texture, vertex coordinates", nullptr, ShowStage0Enabled, DrawQuadWithConstantCoordinates,
     {{320, 240, 128, 64, 191}}, 1},
    {"object linear s, t, stage 0 disabled (as gl_state sent it)", UseObjectLinear, ShowStage0Disabled, DrawFullScreen, {{320, 120, 128, 64, -1}}, 1, true},
    // Each generation mode on the enabled stage.
    {"object linear s = x / 640, t = y / 480, stage 0 enabled", UseObjectLinear, ShowStage0Enabled, DrawFullScreen,
     {{320, 120, 128, 64, -1}, {160, 360, 64, 192, -1}}, 2},
    {"eye linear s, plane taken at a model-view shifted by 64, stage 0 enabled", UseShiftedEyeLinear, ShowStage0Enabled, DrawFullScreen,
     {{320, 240, 102, -1, -1}}, 1},
    {"normal map, normal (0.6, 0.8, 0), stage 0 enabled", UseNormalMap, ShowStage0Enabled, DrawFullScreen, {{320, 240, 153, 204, 0}}, 1},
    {"sphere map at eye depth -0.5, stage 0 enabled", UseSphereMap, ShowStage0Enabled, DrawPatchesAtHalfDepth, {SphereMapAt(320, 240), SphereMapAt(100, 400)},
     2},
    {"reflection map at eye depth -0.5, stage 0 enabled", UseReflectionMap, ShowStage0Enabled, DrawPatchesAtHalfDepth, {ReflectionMapAt(320, 240)}, 1},
    {"object linear under a texture matrix scaling s and t by 0.5, stage 0 enabled", UseHalvedObjectLinear, ShowStage0Enabled,
     DrawFullScreen, {{320, 120, 64, 32, -1}}, 1},
    {"object linear on s, t, r (0.25) and q (1), stage 0 enabled", UseObjectLinearOnAllFour, ShowStage0Enabled, DrawFullScreen, {{320, 120, 128, 64, 64}},
     1},
    // Point sprites replace stage 3's coordinates in the rasteriser.
    {"point sprite, stage 3 disabled (gl_state passed this way)", UseSprites, ShowStage3Disabled, DrawSprite,
     {{310, 240, 48, -1, -1, 16}, {330, 240, 207, -1, -1, 16}}, 2},
    {"point sprite, stage 3 enabled", UseSprites, ShowStage3Enabled, DrawSprite, {{310, 240, 48, -1, -1, 16}, {330, 240, 207, -1, -1, 16}}, 2},
    // CLIP_PLANE stages: the left half (s below 0) is killed, the right half stays green.
    {"clip plane stage 0 disabled, vertex s -1 to 1", nullptr, ClipOnStage0Disabled, DrawGreenQuadWithStage0Coordinates,
     {{100, 240, 0, 0, 0}, {500, 240, 0, 255, 0}}, 2, true},
    {"clip plane stage 0 enabled, vertex s -1 to 1", nullptr, ClipOnStage0Enabled, DrawGreenQuadWithStage0Coordinates,
     {{100, 240, 0, 0, 0}, {500, 240, 0, 255, 0}}, 2},
    {"clip plane stage 0 enabled, s = x - 320 by GL's eye-linear generation", UseEyeLinearClipCoordinates, ClipOnStage0Enabled, DrawGreenFullScreen,
     {{100, 240, 0, 0, 0}, {500, 240, 0, 255, 0}}, 2},
    {"clip plane stage 0 enabled, killing where s is at least 0 (mode bit 0)", nullptr, ClipOnStage0ReversedEnabled, DrawGreenQuadWithStage0Coordinates,
     {{100, 240, 0, 255, 0}, {500, 240, 0, 0, 0}}, 2},
    {"clip plane stage 3 enabled, vertex s -1 to 1", nullptr, ClipOnStage3Enabled, DrawGreenQuadWithStage3Coordinates,
     {{100, 240, 0, 0, 0}, {500, 240, 0, 255, 0}}, 2},
    // GL's clip planes as the GL core sends them.
    {"GL clip plane x >= 320 (the GL core's stage 3)", UseOneClipPlane, nullptr, DrawGreenFullScreen, {{100, 240, 0, 0, 0}, {500, 240, 0, 255, 0}}, 2},
    {"GL six clip planes, a box (the GL core's stages 3 and 2)", UseSixClipPlanes, nullptr, DrawGreenFullScreen,
     {{320, 240, 0, 255, 0}, {50, 240, 0, 0, 0}}, 2},
    // The specular colour at the half vector: red 0.5 from the diffuse term, blue the highlight.
    {"single colour, shininess 20, specular 1", UseSingleShininess20, nullptr, DrawFullScreen, {{320, 240, 128, 0, 255}}, 1},
    {"separate specular, shininess 20, specular 1", UseSeparateShininess20, nullptr, DrawFullScreen, {{320, 240, 128, 0, 255}}, 1},
    {"separate specular, the secondary colour alone", UseSeparateShininess20, ShowSecondaryColorAlone, DrawFullScreen, {{320, 240, 0, 0, 255}}, 1},
    {"separate specular, shininess 0", UseSeparateShininess0, nullptr, DrawFullScreen, {{320, 240, 128, 0, 255}}, 1},
    {"separate specular, shininess 1", UseSeparateShininess1, nullptr, DrawFullScreen, {{320, 240, 128, 0, 255}}, 1},
    {"separate specular, shininess 20, specular 0.5", UseSeparateHalfSpecular, nullptr, DrawFullScreen, {{320, 240, 128, 0, 128}}, 1},
    {"single colour, shininess 20, specular 0.5", UseSingleHalfSpecular, nullptr, DrawFullScreen, {{320, 240, 128, 0, 128}}, 1},
    {"unlit colour sum, secondary blue 1 (control)", UseUnlitColorSum, nullptr, DrawFullScreen, {{320, 240, 128, 0, 255}}, 1},
};

constexpr int VARIANT_COUNT = static_cast<int>(sizeof(VARIANTS) / sizeof(VARIANTS[0]));

// The variant that keeps drawing for the screenshot.
constexpr int SHOWCASE_VARIANT = 17;

void Prepare(const Variant &variant)
{
    // The GL core sends all of its state with the next command: the clear.
    gpu::InvalidateState();
    ResetState();
    if (variant.setUp != nullptr)
        variant.setUp();
    ClearToBlack();
    if (variant.overrideState != nullptr)
        variant.overrideState();
}

// Runs one variant; true when every pixel it checks matches.
bool RunVariant(int index, const Variant &variant)
{
    std::printf("gl_texgen_probe: variant %d running\n", index);
    Prepare(variant);
    variant.draw();
    WaitForGpu();
    bool matches = true;
    char detail[192] = "";
    size_t used = 0;
    for (int checkIndex = 0; checkIndex < variant.checkCount; checkIndex++) {
        const Check &check = variant.checks[checkIndex];
        Pixel pixel = PixelAt(check.x, check.y);
        matches = Matches(check, pixel) && matches;
        int written = std::snprintf(detail + used, sizeof(detail) - used, "%s(%d, %d) %d %d %d, expected %d %d %d", checkIndex > 0 ? "; " : "", check.x,
                                    check.y, pixel.red, pixel.green, pixel.blue, check.red, check.green, check.blue);
        if (written > 0)
            used = std::min(sizeof(detail) - 1, used + static_cast<size_t>(written));
    }
    status::Verdict verdict = matches ? status::Verdict::PASS : status::Verdict::FAIL;
    if (variant.mustNotMatchOnConsole)
        verdict = matches ? status::Verdict::DEVIATION : status::Verdict::PASS;
    status::Report(verdict, "gl_texgen_probe: variant %d %s: matches %s (%s)\n", index, variant.name,
                   matches ? "yes" : "no", detail);
    return matches;
}

void DrainEvents()
{
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        // Only emptying the queue.
    }
}

}  // namespace

int main()
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("gl_texgen_probe: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_Window *window = SDL_CreateWindow("gl_texgen_probe", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr) {
        std::printf("gl_texgen_probe: %s\n", SDL_GetError());
        return 1;
    }
    if (!PreparePixelSetups())
        return 1;

    std::printf("gl_texgen_probe: start, %d variants\n", VARIANT_COUNT);
    status::Start("gl_texgen_probe", VARIANT_COUNT, status::Display::OVER_GPU);
    int matching = 0;
    for (int index = 0; index < VARIANT_COUNT; index++) {
        status::Begin("variant %d", index);
        if (RunVariant(index, VARIANTS[index]))
            matching++;
    }
    std::printf("gl_texgen_probe: done, %d of %d match\n", matching, VARIANT_COUNT);
    status::Finish();

    for (;;) {
        DrainEvents();
        Prepare(VARIANTS[SHOWCASE_VARIANT]);
        VARIANTS[SHOWCASE_VARIANT].draw();
        status::DrawOverFrame();
        SDL_GL_SwapWindow(window);
    }
}
