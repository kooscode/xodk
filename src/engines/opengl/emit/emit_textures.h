// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The texture state groups as NV2A methods: the texture matrices, the four texture
// stages (each unit's texture and sampling), and the register combiners the texture environments compile to.

#pragma once

#include "engines/opengl/emit/emit_combiners.h"
#include "engines/opengl/state/state.h"

namespace xodk::graphics::gl {

// The most words each group writes.
inline constexpr size_t TEXTURE_UNITS_WORDS = 4 * 18 + 2;
// A kept set-up's words go with its constants after them (emit/emitter.cpp).
inline constexpr size_t COMBINERS_WORDS = shader::PixelSetup::BIND_WORDS + shader::PixelSetup::CONSTANT_WORDS + PIXEL_PIPELINE_WORDS;

// A unit's texture matrix as its stage takes it: GL's, times the scale to texels of a 2D texture kept linearly and, for a
// depth texture the stage compares (ARB_shadow), the scale of r to the depth buffer's units (emit/fixed_function.cpp
// writes the texture matrices).
void StageTextureMatrix(const Context &context, uint32_t stage, mat4 matrix);

// Each stage's texture, format, addressing, filters and palette, or the stage off; records what the stages sample
// (context.objects.stageTextures).
void WriteTextureUnits(Context &context, gpu::PushBuffer &push);

// The same for the stages glBindTexture changed alone (context.reboundStages: the TEXTURE_BINDINGS group).
void WriteReboundTextureStages(Context &context, gpu::PushBuffer &push);

// Before a draw (ResolveFixedFunctionDependencies): a texture binding that changed what the combiners or the texture
// matrices read of a stage's texture (its signature) marks those groups dirty; the signatures are taken again whenever
// both are built.
void ResolveTextureBindings(Context &context);

// What the combiners and texture matrices read of the texture a stage samples (StageSignature).
[[nodiscard]] StageSignature StageSignatureOf(const Context &context, int stage);

// Sets context.combiners' general combiner stages and texture shader stages from the units' texture environments
// (texture/environment.cpp), the result in spare 0, unused stages NONE, and the texture shader's stage modes while it is
// on; PrepareFixedFunctionCombiners then adds the final combiner and the clip planes' stages, ApplyRegisterCombiners
// takes the combiners over while they are on, and the COMBINERS group writes them.
void PrepareTextureCombiners(Context &context);

// --- Point sprites on unit 0

// The NV2A replaces the coordinates of texture stage 3 only. A point draw whose sprites replace unit 0's coordinates
// moves unit 0's texture to stage 3, and its combiner inputs with it, for the draw.

// The most words WriteSpriteStageMove writes.
inline constexpr size_t SPRITE_STAGE_MOVE_WORDS = shader::PixelSetup::BIND_WORDS + 18 + 2;

// Whether a point draw needs the move: sprites on, unit 0's coordinates replaced, unit 3's not.
[[nodiscard]] bool NeedsSpriteStageMove(const Context &context);

// Writes the move after the draw's state (nothing when stage 3 is taken: a texture, a clip plane, a texture shader, or the
// register combiners, which name the units themselves); the caller marks TEXTURE_UNITS and COMBINERS dirty after the draw.
void WriteSpriteStageMove(const Context &context, gpu::PushBuffer &push);

}  // namespace xodk::graphics::gl
