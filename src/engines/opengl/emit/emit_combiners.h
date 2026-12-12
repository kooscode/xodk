// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The pixel pipeline extensions as NV2A methods: NV_register_combiners(2)
// and NV_texture_shader(2) applied to the context's shader::PixelSetup inside the COMBINERS group. While an extension is
// enabled it takes over from the fixed-function path it replaces: the register combiners from the texture environments'
// general combiners and the fixed function's final combiner (fog, colour sum), the texture shader from the texture
// enables' stage modes. Clip planes keep the texture stages the texture shader leaves at NONE.

#pragma once

#include "engines/opengl/state/state.h"

namespace xodk::graphics::gl {

// The most words WritePixelPipeline writes.
inline constexpr size_t PIXEL_PIPELINE_WORDS = 4;

// With GL_TEXTURE_SHADER_NV on: sets setup's texture stages from the units' shader operations (modes, input stages, dot
// product mappings, cull modes, offset matrices, scales and biases); inconsistent stages run as NONE.
void ApplyTextureShaders(const Context &context, shader::PixelSetup &setup);

// With GL_REGISTER_COMBINERS_NV on: replaces setup's general combiners, their count and constants, and the final
// combiner with the register combiners' state.
void ApplyRegisterCombiners(const Context &context, shader::PixelSetup &setup);

// A colour of 0 to 1 as the combiners' A8R8G8B8 constant.
[[nodiscard]] uint32_t PackCombinerColor(const GLfloat (&color)[4]);

// With GL_REGISTER_COMBINERS_NV on: sets setup's stage and final constants alone from the register combiners' state (the
// COMBINER_CONSTANTS group); false (nothing to write) while they are off.
[[nodiscard]] bool ApplyRegisterCombinerConstants(const Context &context, shader::PixelSetup &setup);

// What the setup does not carry: the constant eye vector of DOT_PRODUCT_CONST_EYE_REFLECT_CUBE_MAP_NV.
void WritePixelPipeline(const Context &context, gpu::PushBuffer &push);

// Whether the texture shader runs stage without a texture (pass-through, cull, dot product, depth replace), so it must be
// enabled with one it never samples (the NV2A runs a stage only while it is enabled).
[[nodiscard]] bool IsTexturelessShaderStage(const Context &context, int stage);

// Whether the texture shader has stage (not NONE), so the clip planes leave it alone.
[[nodiscard]] bool TextureShaderUsesStage(const Context &context, int stage);

}  // namespace xodk::graphics::gl
