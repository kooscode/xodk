// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The fixed-function groups as NV2A methods: lighting,
// fog, texture coordinate generation and matrices, clip planes (texture stages in CLIP_PLANE mode), points and lines,
// polygon modes, offset and stipple, the stencil test, blending, the alpha test and the logic operation; the final
// combiner's fog and colour sum; and the draws that take two passes (two-sided stencil, separate blend functions).
// emitter.cpp calls these in its emission order; each group's word bound is here.

#pragma once

#include "engines/opengl/emit/emit_textures.h"
#include "engines/opengl/state/state.h"

namespace xodk::graphics::gl {

// --- Word bounds of the groups

inline constexpr size_t TEXTURE_MATRIX_WORDS = gpu::TEXTURE_STAGES * (2 + 17);
inline constexpr size_t TEXTURE_GENERATION_WORDS = 2 + gpu::TEXTURE_STAGES * (4 * 2 + 4 * 5);
inline constexpr size_t LIGHTING_WORDS = 420;
// Per stage, the larger of its own generation and matrix sent again (a stage given up: 47 words) and the planes'
// generation, the matrix off and the enable with a texture (44 words).
inline constexpr size_t CLIP_PLANE_WORDS = 4 * (2 + 4 * 2 + 4 * 5 + 17);
inline constexpr size_t FOG_WORDS = 20;
inline constexpr size_t POLYGON_RASTER_WORDS = 16;
inline constexpr size_t POINT_AND_LINE_WORDS = 24;
inline constexpr size_t STIPPLE_WORDS = 2 + 1 + STIPPLE_ROWS;
inline constexpr size_t BLEND_WORDS = 14;
// The blend a query's counting-only draw takes on top (emit/emitter.h CountsPixelsOnly).
inline constexpr size_t COUNTING_BLEND_WORDS = 8;
inline constexpr size_t STENCIL_WORDS = 18;
inline constexpr size_t ALPHA_TEST_WORDS = 6;
inline constexpr size_t LOGIC_OPERATION_WORDS = 4;

// --- Before a draw or clear

// Marks the groups that depend on a dirty group (the clip planes' texture stages on the combiners, texture generation,
// texture matrices and the texture units, which go out with them; the final combiner on fog and the colour sum;
// blending on the logic operation and the colour mask). ClaimGpu calls it.
void ResolveFixedFunctionDependencies(Context &context);

// --- The groups

void WriteTextureMatrices(const Context &context, gpu::PushBuffer &push);
void WriteTextureGeneration(const Context &context, gpu::PushBuffer &push);
// The lighting enable, specular colour, light control and two-sided lighting: what a vertex program changes.
void WriteLightingSwitches(const Context &context, gpu::PushBuffer &push);
void WriteLighting(const Context &context, gpu::PushBuffer &push);
void WriteFog(const Context &context, gpu::PushBuffer &push);

// Sets context.combiners' final combiner (fog and the secondary colour added to spare 0, the result the texture
// environments leave there) and the clip planes' texture stage modes, before the COMBINERS group writes it.
void PrepareFixedFunctionCombiners(Context &context);

// Whether a combiner set-up built earlier can be sent again in place of building one (no clip planes, whose stages
// change with the textures', and no texture shaders), and the mode it was built for: the register combiners' and a
// vertex program's enables and the final combiner's fog and colour sum.
[[nodiscard]] bool CombinerSetupReusable(const Context &context);
[[nodiscard]] uint8_t CombinerSetupMode(const Context &context);

// What PrepareFixedFunctionCombiners notes of a set-up, for one sent again from the cache.
void NoteReusedCombinerSetup(Context &context);

// The clip planes' texture coordinate generation on their stages, and the stages' enable (after COMBINERS, which chose
// them, and TEXTURE_UNITS, which sent every stage's own enable).
void WriteClipPlanes(Context &context, gpu::PushBuffer &push);

// Enables stage with a texture it never samples, for a stage that runs on coordinates only (a clip plane, a texture
// shader's pass-through, cull or dot product): the NV2A runs a stage only while it is enabled.
void WriteStageWithoutTexture(const Context &context, uint32_t stage, gpu::PushBuffer &push);

// Polygon modes, offset and smoothing, inside the RASTER group.
void WritePolygonRaster(const Context &context, gpu::PushBuffer &push);
void WritePointsAndLines(const Context &context, gpu::PushBuffer &push);
void WriteStipple(const Context &context, gpu::PushBuffer &push);
void WriteBlend(const Context &context, gpu::PushBuffer &push);
void WriteStencil(const Context &context, gpu::PushBuffer &push);
void WriteAlphaTest(const Context &context, gpu::PushBuffer &push);
void WriteLogicOperation(const Context &context, gpu::PushBuffer &push);

// Whether a draw writes stencil values (the test on, a write mask and an operation that changes the value).
[[nodiscard]] bool DrawWritesStencil(const Context &context);

// What OcclusionCulling decides for the context, as bits: 0 culling on, 1 stencil test with a fail operation other
// than GL_KEEP (its writes mean the depth buffer cannot be compressed), 2 16-bit depth, 3 the title turned culling off.
[[nodiscard]] uint8_t OcclusionCullingFacts(const Context &context);

// --- Draws in passes

// One pass of a draw: all of it, its front or back faces (two-sided stencil: the NV2A has one stencil state; polygon
// modes that differ by face, which xemu cannot draw), or its colour or alpha channels (separate blend functions: the
// NV2A has one pair of factors).
enum class DrawPass : uint8_t {
    WHOLE,
    FRONT_FACES,
    BACK_FACES,
    COLOR_CHANNELS,
    ALPHA_CHANNEL,
};

struct DrawPlan {
    uint32_t count = 1;
    DrawPass passes[2] = {DrawPass::WHOLE, DrawPass::WHOLE};
    // Points whose sprites replace unit 0's coordinates: unit 0 moves to stage 3 for the draw (emit/emit_textures.h).
    bool spriteStageMove = false;
};

// The most words WriteDrawPass writes for one pass (the first one's sprite stage move included).
inline constexpr size_t DRAW_PASS_WORDS = 40 + SPRITE_STAGE_MOVE_WORDS;

// The passes a draw of primitive mode takes: none when culling removes every face it would draw.
[[nodiscard]] DrawPlan PlanDraw(Context &context, GLenum mode);

// The words a plan takes: drawWords per pass and each pass's state.
[[nodiscard]] size_t DrawPlanWords(const DrawPlan &plan, size_t drawWords);

// Writes the state of pass index of plan, before its vertices (nothing for a WHOLE pass).
void WriteDrawPass(const Context &context, const DrawPlan &plan, uint32_t index, gpu::PushBuffer &push);

// After the passes: the groups they overrode are dirty, so the next draw sends the context's own state.
void EndDrawPlan(Context &context, const DrawPlan &plan);

}  // namespace xodk::graphics::gl
