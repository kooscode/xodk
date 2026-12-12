// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A probe of the OpenGL core's draw state on a console, where xemu accepts state the NV2A does not: one red triangle
// drawn under several variants, each changing one suspect in what the GL core sends, with the pixel inside it read back
// after each. A variant sets GL state, clears (which sends all of GL's state), sends its own methods over GL's (the GL
// core resends only state it changed, so they stay), draws and reads back. Variant 0 draws through the GPU layer and a
// vertex program, as the titles that draw on the console do: it shows the read-back works. One line per variant goes to
// the debug output:
//     gl_hw_probe: variant K <name>: drawn yes|no (r,g,b)
// then "gl_hw_probe: done, D of N drawn". Variant 16 masks the colour channels off (alpha stays on) and must read
// "no": it shows the variants' own methods stay in force over GL's state. The variants after it draw with every write
// off (a colour and zeta buffer limit error on the console) and must read "no" without stopping the GPU; each prints
// "gl_hw_probe: variant K running" first, so a halt names it. The variants take well under a second; the title then
// keeps showing the triangle as the GL core draws it. While the checks run the display shows the status screen
// (tests/common/test_status.hpp) in place of the GPU's frames; the frames drawn afterwards carry the status's name,
// counts and verdict at the top.

#include <GL/gl.h>
#include <SDL3/SDL.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <xodk.hpp>

#include "test_status.hpp"

namespace status = tests::status;
using namespace xodk::graphics;

namespace {

constexpr int WIDTH = 640;
constexpr int HEIGHT = 480;

// The triangle's corners in GL window coordinates (origin bottom left), and the pixel read back, inside it.
constexpr float CORNERS[3][2] = {{170.0f, 90.0f}, {470.0f, 90.0f}, {320.0f, 390.0f}};
constexpr int PROBE_X = 320;
constexpr int PROBE_Y = 200;

// How long a variant waits for the GPU to finish its draw.
constexpr uint32_t GPU_TIMEOUT_MILLISECONDS = 1000;

// --- Reading pixels back

struct Rgb {
    int red;
    int green;
    int blue;
};

// The back buffer's pixel at GL window coordinates.
Rgb PixelAt(int x, int y)
{
    const auto *pixels = reinterpret_cast<const volatile uint32_t *>(gpu::GetBackBuffer());
    uint32_t pitch = gpu::GetFramebufferPitch() / sizeof(uint32_t);
    uint32_t value = pixels[static_cast<uint32_t>(HEIGHT - 1 - y) * pitch + static_cast<uint32_t>(x)];
    return Rgb{static_cast<int>((value >> 16) & 0xFF), static_cast<int>((value >> 8) & 0xFF), static_cast<int>(value & 0xFF)};
}

bool IsRed(const Rgb &pixel)
{
    return pixel.red >= 200 && pixel.green <= 60 && pixel.blue <= 60;
}

// Waits for GL's commands and the variant's own methods.
void WaitForGpu()
{
    glFinish();
    if (!gpu::WaitForFence(gpu::InsertFence(), GPU_TIMEOUT_MILLISECONDS))
        std::printf("gl_hw_probe: the GPU did not finish within %u ms\n", GPU_TIMEOUT_MILLISECONDS);
}

// --- GL state every variant starts from

// x 0 to 640, y 0 to 480 (up), z -1 to 1; no depth test, no culling.
void UseWindowProjection()
{
    glViewport(0, 0, WIDTH, HEIGHT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, WIDTH, 0.0, HEIGHT, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
}

void ClearToBlack()
{
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

// --- Drawing the triangle

void DrawImmediate()
{
    glBegin(GL_TRIANGLES);
    glColor3f(1.0f, 0.0f, 0.0f);
    for (const auto &corner : CORNERS)
        glVertex3f(corner[0], corner[1], 0.0f);
    glEnd();
}

void DrawClientArrays()
{
    static const GLfloat positions[] = {CORNERS[0][0], CORNERS[0][1], 0.0f, CORNERS[1][0], CORNERS[1][1], 0.0f, CORNERS[2][0], CORNERS[2][1], 0.0f};
    static const GLfloat colors[] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, positions);
    glColorPointer(3, GL_FLOAT, 0, colors);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
}

// Every vertex attribute without components (type float, size 0, stride 0).
void ClearAttributeFormats(gpu::PushBuffer &push)
{
    for (uint32_t attribute = 0; attribute < 16; attribute++)
        push.SetVertexArrayFormat(static_cast<gpu::VertexAttribute>(attribute), gpu::VertexFormat::FLOAT, 0, 0);
}

// The triangle as one vertex method per corner (SET_VERTEX4F, the colour before it) instead of the inline array, with
// GL's state.
void DrawWithVertexMethods()
{
    gpu::PushBuffer push = gpu::BeginPush();
    ClearAttributeFormats(push);
    push.Begin(gpu::Primitive::TRIANGLES);
    for (const auto &corner : CORNERS)
        push.SetColor(1.0f, 0.0f, 0.0f, 1.0f).Vertex(corner[0], corner[1], 0.0f, 1.0f);
    push.End();
    gpu::EndPush(push);
}

// --- Variant 0: the GPU layer and a vertex program, as the gpu_triangle sample draws

// Clip-space positions (the program's viewport transform maps them) and colours, 8 floats a vertex.
constexpr float CLIP_SPACE_VERTICES[3][8] = {
    {-0.5f, -0.6f, 0.5f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
    {0.5f, -0.6f, 0.5f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
    {0.0f, 0.6f, 0.5f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
};
constexpr uint32_t CLIP_SPACE_STRIDE = sizeof(CLIP_SPACE_VERTICES[0]);

constexpr const char *CLIP_SPACE_PROGRAM = "vs.1.1\nmov oPos, v0\nmov oD0, v3\n";
constexpr const char *VERTEX_COLOR_PIXELS = "ps.1.1\nmov r0, v0\n";

shader::VertexProgram clipSpaceProgram;
shader::PixelSetup vertexColorPixels;
float *clipSpaceVertices = nullptr;

// Assembles variant 0's shaders and copies its vertices to GPU memory; false (with the reason printed) on failure.
bool PrepareGpuLayerDraw()
{
    if (clipSpaceProgram.Assemble(CLIP_SPACE_PROGRAM) != shader::AssembleResult::SUCCESS) {
        std::printf("gl_hw_probe: vertex program: %s\n", clipSpaceProgram.GetDiagnostic().message);
        return false;
    }
    if (vertexColorPixels.Assemble(VERTEX_COLOR_PIXELS) != shader::AssembleResult::SUCCESS) {
        std::printf("gl_hw_probe: pixel shader: %s\n", vertexColorPixels.GetDiagnostic().message);
        return false;
    }
    clipSpaceVertices = static_cast<float *>(gpu::AllocateMemory(sizeof(CLIP_SPACE_VERTICES)));
    if (clipSpaceVertices == nullptr)
        return false;
    std::memcpy(clipSpaceVertices, CLIP_SPACE_VERTICES, sizeof(CLIP_SPACE_VERTICES));
    return true;
}

void DrawThroughGpuLayer()
{
    gpu::TargetBackBuffer();
    gpu::SetViewport(0, 0, WIDTH, HEIGHT, 0.0f, 1.0f);
    if (!clipSpaceProgram.Load())
        std::printf("gl_hw_probe: the vertex program does not load\n");
    clipSpaceProgram.Bind();
    vertexColorPixels.Bind();
    uint32_t vertices = gpu::PhysicalAddressOf(clipSpaceVertices);
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetDepthTestEnabled(false)
        .SetCullFaceEnabled(false)
        .SetStencilTestEnabled(false)
        .SetAlphaTestEnabled(false)
        .SetBlendEnabled(false)
        .SetColorMask(gpu::COLOR_MASK_RED | gpu::COLOR_MASK_GREEN | gpu::COLOR_MASK_BLUE | gpu::COLOR_MASK_ALPHA);
    ClearAttributeFormats(push);
    push.SetVertexArrayFormat(gpu::VertexAttribute::POSITION, gpu::VertexFormat::FLOAT, 4, CLIP_SPACE_STRIDE)
        .SetVertexArrayOffset(gpu::VertexAttribute::POSITION, vertices)
        .SetVertexArrayFormat(gpu::VertexAttribute::DIFFUSE, gpu::VertexFormat::FLOAT, 4, CLIP_SPACE_STRIDE)
        .SetVertexArrayOffset(gpu::VertexAttribute::DIFFUSE, vertices + 4 * sizeof(float));
    gpu::EndPush(push);
    gpu::DrawArrays(gpu::Primitive::TRIANGLES, 0, 3);
}

// --- Variant 14: a minimal vertex program instead of fixed function

// The GL core's inline array goes to the screen untransformed: its positions are GL window coordinates, read as the
// surface's (top left origin), and the triangle covers the probed pixel either way up.
constexpr const char *SCREEN_SPACE_PROGRAM = "vs.1.1\nmov oPos, v0\nmov oD0, v3\n";

shader::VertexProgram screenSpaceProgram;

bool PrepareScreenSpaceProgram()
{
    shader::VertexProgramOptions options;
    options.viewportTransform = false;
    if (screenSpaceProgram.Assemble(SCREEN_SPACE_PROGRAM, options) != shader::AssembleResult::SUCCESS) {
        std::printf("gl_hw_probe: screen-space vertex program: %s\n", screenSpaceProgram.GetDiagnostic().message);
        return false;
    }
    return true;
}

void LoadScreenSpaceProgram()
{
    if (!screenSpaceProgram.Load())
        std::printf("gl_hw_probe: the screen-space vertex program does not load\n");
}

void UseScreenSpaceProgram()
{
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetProgramStartAddress(0).SetTransformMode(gpu::TransformMode::PROGRAM, gpu::TransformRange::PRIVATE).SetProgramConstantWriteEnabled(false);
    gpu::EndPush(push);
}

// --- The other variants' state

void EnableDepthTest()
{
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
}

void DisableDepthTest()
{
    glDisable(GL_DEPTH_TEST);
}

void EnableBackFaceCulling()
{
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
}

void DisableCulling()
{
    glDisable(GL_CULL_FACE);
}

// The transform execution mode the first GL core sent: fixed function in the user range (the 1.6 draws nothing in it).
void UseFixedFunctionUserRange()
{
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetTransformMode(gpu::TransformMode::FIXED, gpu::TransformRange::USER);
    gpu::EndPush(push);
}

void UseFixedFunctionPrivateRange()
{
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetTransformMode(gpu::TransformMode::FIXED, gpu::TransformRange::PRIVATE);
    gpu::EndPush(push);
}

// CONTROL0 as SetRenderTarget leaves it: W depth (Z perspective) on.
void UseWDepth()
{
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetControl0(true, false, true, true, false);
    gpu::EndPush(push);
}

// The pixel-centre viewport offset Direct3D-style setups send in fixed function.
void UsePixelCentreOffset()
{
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetViewportOffset(0.53125f, 0.53125f, 0.0f, 0.0f);
    gpu::EndPush(push);
}

// Depth outside the clip range clamped instead of culled.
void ClampDepthInsteadOfCulling()
{
    gpu::PushBuffer push = gpu::BeginPush();
    push.Method(NV097_SET_ZMIN_MAX_CONTROL, NV097_SET_ZMIN_MAX_CONTROL_ZCLAMP_CLAMP);
    gpu::EndPush(push);
}

// All eight window clip rectangles over the whole surface, pixels inside kept.
void OpenAllWindowClipRectangles()
{
    constexpr uint32_t RECTANGLES = 8;
    gpu::PushBuffer push = gpu::BeginPush();
    push.Method(NV097_SET_WINDOW_CLIP_TYPE, 0);
    for (uint32_t rectangle = 0; rectangle < RECTANGLES; rectangle++) {
        push.Method(NV097_SET_WINDOW_CLIP_HORIZONTAL + rectangle * 4, static_cast<uint32_t>(WIDTH - 1) << 16)
            .Method(NV097_SET_WINDOW_CLIP_VERTICAL + rectangle * 4, static_cast<uint32_t>(HEIGHT - 1) << 16);
    }
    gpu::EndPush(push);
}

// Every attribute's array format and offset zeroed, as SDL's renderer leaves them (the draw then sets its own formats).
void ZeroAttributeArrays()
{
    gpu::PushBuffer push = gpu::BeginPush();
    ClearAttributeFormats(push);
    for (uint32_t attribute = 0; attribute < 16; attribute++)
        push.SetVertexArrayOffset(static_cast<gpu::VertexAttribute>(attribute), 0);
    gpu::EndPush(push);
}

// The final combiner takes the diffuse colour straight (D = diffuse, G = diffuse alpha), past the general combiners.
void UseDiffuseFinalCombiner()
{
    constexpr uint32_t DIFFUSE_REGISTER = 4;
    uint32_t rgb = gpu::Field(NV097_SET_COMBINER_SPECULAR_FOG_CW0_D_SOURCE, DIFFUSE_REGISTER);
    uint32_t alpha = gpu::Field(NV097_SET_COMBINER_SPECULAR_FOG_CW1_G_SOURCE, DIFFUSE_REGISTER) | NV097_SET_COMBINER_SPECULAR_FOG_CW1_G_ALPHA
                     | NV097_SET_COMBINER_SPECULAR_FOG_CW1_SPECULAR_CLAMP;
    gpu::PushBuffer push = gpu::BeginPush();
    push.Method(NV097_SET_COMBINER_SPECULAR_FOG_CW0, {rgb, alpha});
    gpu::EndPush(push);
}

// Red, green and blue writes off, alpha on: nothing visible may be drawn. It shows the variants' own methods stay in
// force. Alpha stays on: with every colour channel off and no depth writes the console stops the draw with a colour and
// zeta buffer limit error (2026-11-26, the first version of this variant).
void MaskColorWritesButAlpha()
{
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetColorMask(gpu::COLOR_MASK_ALPHA);
    gpu::EndPush(push);
}

// --- Variants 17-19: draws that write nothing

// Every channel off through GL: the GL core skips the draw, as it writes nothing.
void MaskEveryChannelThroughGl()
{
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
}

void UnmaskChannels()
{
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

// PGRAPH's DEBUG_7 register (0xFD400880): nxdk_pgraph_tests clear its bit 11 around draws that write to neither
// surface, which otherwise stop with a colour and zeta buffer limit error. The GPU layer starts it at 0x0008CFFF.
volatile uint32_t &GraphicsDebug7()
{
    return *reinterpret_cast<volatile uint32_t *>(0xFD400880);
}

constexpr uint32_t DEBUG_7_SURFACE_WRITE_CHECK = 0x00000800;
uint32_t savedDebug7 = 0;

// Every channel off sent directly (past the GL core), with DEBUG_7 bit 11 cleared: it must draw nothing without an error.
void MaskAllChannels()
{
    WaitForGpu();
    savedDebug7 = GraphicsDebug7();
    GraphicsDebug7() = savedDebug7 & ~DEBUG_7_SURFACE_WRITE_CHECK;
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetColorMask(0);
    gpu::EndPush(push);
}

void RestoreWriteCheck()
{
    GraphicsDebug7() = savedDebug7;
    gpu::PushBuffer push = gpu::BeginPush();
    push.SetColorMask(gpu::COLOR_MASK_RED | gpu::COLOR_MASK_GREEN | gpu::COLOR_MASK_BLUE | gpu::COLOR_MASK_ALPHA);
    gpu::EndPush(push);
}

// A depth-only pass: every channel off, the depth test (GL_ALWAYS) and depth writes on; the GL core draws it. It tells
// whether depth writes alone keep the limit error away.
void UseDepthOnlyPass()
{
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_TRUE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
}

void EndDepthOnlyPass()
{
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthFunc(GL_LESS);
    glDisable(GL_DEPTH_TEST);
}

// --- The variants

struct Variant {
    const char *name;
    void (*setUp)();          // GL state (or a program load) before the clear that sends all of GL's state; may be null
    void (*overrideState)();  // methods sent after that clear, over GL's state; may be null
    void (*draw)();           // the red triangle
    void (*tearDown)();       // undoes setUp's GL state (and the override's); may be null
    bool mayHalt = false;     // the draw may stop the GPU: "running" is printed first
};

constexpr Variant VARIANTS[] = {
    {"control, GPU layer and vertex program", nullptr, nullptr, DrawThroughGpuLayer, nullptr},
    {"GL immediate mode as built", nullptr, nullptr, DrawImmediate, nullptr},
    {"GL glDrawArrays as built", nullptr, nullptr, DrawClientArrays, nullptr},
    {"fixed function in the user range, immediate", nullptr, UseFixedFunctionUserRange, DrawImmediate, nullptr},
    {"fixed function in the user range, glDrawArrays", nullptr, UseFixedFunctionUserRange, DrawClientArrays, nullptr},
    {"fixed function in the private range", nullptr, UseFixedFunctionPrivateRange, DrawImmediate, nullptr},
    {"depth test on (GL_LESS)", EnableDepthTest, nullptr, DrawImmediate, DisableDepthTest},
    {"W depth (CONTROL0 Z perspective on)", nullptr, UseWDepth, DrawImmediate, nullptr},
    {"viewport offset 0.53125 (pixel centre)", nullptr, UsePixelCentreOffset, DrawImmediate, nullptr},
    {"depth clamped, not culled (ZMIN_MAX_CONTROL 0x10)", nullptr, ClampDepthInsteadOfCulling, DrawImmediate, nullptr},
    {"back-face culling on, counter-clockwise triangle", EnableBackFaceCulling, nullptr, DrawImmediate, DisableCulling},
    {"all 8 window clip rectangles over the surface", nullptr, OpenAllWindowClipRectangles, DrawImmediate, nullptr},
    {"SET_VERTEX4F per corner instead of the inline array", nullptr, nullptr, DrawWithVertexMethods, nullptr},
    {"unused attribute arrays zeroed (format and offset)", nullptr, ZeroAttributeArrays, DrawImmediate, nullptr},
    {"final combiner takes diffuse straight", nullptr, UseDiffuseFinalCombiner, DrawImmediate, nullptr},
    {"minimal vertex program instead of fixed function", LoadScreenSpaceProgram, UseScreenSpaceProgram, DrawImmediate, nullptr},
    {"check, colour writes masked off but alpha (must be no)", nullptr, MaskColorWritesButAlpha, DrawImmediate, nullptr},
    {"every channel masked through GL, no depth writes: skipped (must be no)", MaskEveryChannelThroughGl, nullptr, DrawImmediate, UnmaskChannels, true},
    {"every channel masked directly, DEBUG_7 bit 11 cleared (must be no)", nullptr, MaskAllChannels, DrawImmediate, RestoreWriteCheck,
     true},
    {"depth-only pass, every channel masked, depth writes on (must be no)", UseDepthOnlyPass, nullptr, DrawImmediate, EndDepthOnlyPass, true},
};

constexpr int VARIANT_COUNT = static_cast<int>(sizeof(VARIANTS) / sizeof(VARIANTS[0]));

// Runs one variant from GL's full state; true when the triangle was drawn.
bool RunVariant(int index, const Variant &variant)
{
    // The GL core sends all of its state with the next command: the clear.
    gpu::InvalidateState();
    UseWindowProjection();
    if (variant.setUp != nullptr)
        variant.setUp();
    ClearToBlack();
    if (variant.overrideState != nullptr)
        variant.overrideState();
    if (variant.mayHalt)
        std::printf("gl_hw_probe: variant %d running\n", index);
    variant.draw();
    WaitForGpu();
    Rgb pixel = PixelAt(PROBE_X, PROBE_Y);
    bool drawn = IsRed(pixel);
    // A variant not drawn is a finding, not a failure.
    status::Report(drawn ? status::Verdict::PASS : status::Verdict::INFO, "gl_hw_probe: variant %d %s: drawn %s (%d,%d,%d)\n", index, variant.name,
                   drawn ? "yes" : "no", pixel.red, pixel.green, pixel.blue);
    if (variant.tearDown != nullptr)
        variant.tearDown();
    return drawn;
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
        std::printf("gl_hw_probe: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_Window *window = SDL_CreateWindow("gl_hw_probe", WIDTH, HEIGHT, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr) {
        std::printf("gl_hw_probe: %s\n", SDL_GetError());
        return 1;
    }
    if (!PrepareGpuLayerDraw() || !PrepareScreenSpaceProgram())
        return 1;

    std::printf("gl_hw_probe: start, %d variants, pixel (%d, %d) read back, red means drawn\n", VARIANT_COUNT, PROBE_X, PROBE_Y);
    status::Start("gl_hw_probe", VARIANT_COUNT, status::Display::OVER_GPU);
    int drawnCount = 0;
    for (int index = 0; index < VARIANT_COUNT; index++) {
        status::Begin("variant %d", index);
        if (RunVariant(index, VARIANTS[index]))
            drawnCount++;
    }
    std::printf("gl_hw_probe: done, %d of %d drawn\n", drawnCount, VARIANT_COUNT);
    status::Finish();

    gpu::InvalidateState();
    for (;;) {
        DrainEvents();
        UseWindowProjection();
        ClearToBlack();
        DrawImmediate();
        status::DrawOverFrame();
        SDL_GL_SwapWindow(window);
    }
}
