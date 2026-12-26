// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profiler's NV2A pipeline records (xodk::profile::EventType::PIPELINE_COMBINERS, PIPELINE_PROGRAM,
// DRAW_PIPELINE and DRAW_SAMPLING): what each draw's combiner set-up and vertex program are, the draw's pipeline
// facts and the texture sampling of its stages. Written only while draws are recorded in detail (--draws), and only
// when something changed or a set-up or program is seen for the first time in a recording.

#pragma once

#include "engines/opengl/state/state.h"
#include <xodk/graphics/shader.hpp>

namespace xodk::graphics::gl {

// Packs a combiner set-up's liveness and texture facts into PIPELINE_COMBINERS's value, and its stage count.
[[nodiscard]] uint64_t AnalyzeCombinerSetup(const Context &context, const shader::PixelSetup &setup, uint8_t &stageCount);

// A hash of everything a PixelSetup does, for a set-up that is built fresh each draw (not kept in the cache).
[[nodiscard]] uint64_t CombinerSetupHash(const shader::PixelSetup &setup);

// After a draw's DRAW record while draws are recorded: writes the pipeline records that account calls for.
void RecordDrawProfile(Context &context, const DrawMeasure &measure);

// The captured frame's FIFO vertex cache model (gl::SetVertexCacheSize entries): resets it, and runs count indices of
// type through it, returning the misses (each new index replaces the oldest entry when full).
void ResetVertexCacheModel(Context &context);
uint32_t ModelVertexCache(Context &context, const uint8_t *indices, GLenum type, uint32_t count);

}  // namespace xodk::graphics::gl
