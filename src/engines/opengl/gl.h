// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/graphics/gl.hpp>: OpenGL contexts on the NV2A. Each function calls its C++ twin.

#pragma once

#include <stdint.h>
#include <xodk/graphics/image.h>

#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xodk_gl_context xodk_gl_context;

typedef struct xodk_gl_context_attributes {
    int red_bits;
    int green_bits;
    int blue_bits;
    int alpha_bits;
    int depth_bits;
    int stencil_bits;
    int framebuffer_count;
    int samples;
    int staging_bytes;
} xodk_gl_context_attributes;

typedef enum xodk_gl_context_result {
    XODK_GL_CONTEXT_SUCCESS,
    XODK_GL_CONTEXT_EXISTS,
    XODK_GL_CONTEXT_NO_VIDEO_MODE,
    XODK_GL_CONTEXT_GPU_NOT_STARTED,
    XODK_GL_CONTEXT_FRAMEBUFFER_IN_USE,
    XODK_GL_CONTEXT_UNSUPPORTED_ATTRIBUTES,
    XODK_GL_CONTEXT_OUT_OF_MEMORY,
} xodk_gl_context_result;

typedef void (*xodk_gl_procedure)(void);

// The attributes CreateContext takes by default: 8-bit colour, 24-bit depth with 8-bit stencil, triple buffering, no
// multisampling, 2 MB of staging memory for client arrays (staging_bytes: see gl::ContextAttributes::stagingBytes).
xodk_gl_context_attributes xodk_gl_default_context_attributes(void);
const char *xodk_gl_describe_context_result(xodk_gl_context_result result);
// Null on failure, with the reason in *result when result is not null.
xodk_gl_context *xodk_gl_create_context(const xodk_gl_context_attributes *attributes, xodk_gl_context_result *result);
void xodk_gl_destroy_context(xodk_gl_context *context);
bool xodk_gl_make_current(xodk_gl_context *context);
xodk_gl_context *xodk_gl_get_current_context(void);
xodk_gl_context_attributes xodk_gl_get_attributes(const xodk_gl_context *context);
void xodk_gl_swap_buffers(void);
bool xodk_gl_set_swap_interval(int interval);
int xodk_gl_get_swap_interval(void);
// Z-cull in the current context's draws, on by default: for measuring what it saves. False without a context.
bool xodk_gl_set_depth_culling_enabled(bool enabled);
// What-if switches (gl.hpp's WHAT_IF_*): change how draws are sent on purpose, to measure their GPU cost.
bool xodk_gl_set_what_if(uint32_t mask, uint32_t site);
uint32_t xodk_gl_get_what_if(void);
// The profiler's vertex cache model entries (1 to 1024; default 16). False without a context or out of range.
bool xodk_gl_set_vertex_cache_size(uint32_t entries);
uint32_t xodk_gl_get_vertex_cache_size(void);
// The compressed image as the bound GL_TEXTURE_2D (GL_TEXTURE_CUBE_MAP for a cube map), every level as its blocks.
bool xodk_gl_upload_compressed_image(const xodk_compressed_image *image);
bool xodk_gl_use_back_buffer_as_texture(void);
// The draws the current context has sent to the GPU since it was made (0 without a context).
uint64_t xodk_gl_get_draw_count(void);
// The current context's waits for room in its staging ring (gl::GetStagingStatistics).
typedef struct xodk_gl_staging_statistics {
    uint64_t waits;
    uint64_t wait_cycles;
} xodk_gl_staging_statistics;
xodk_gl_staging_statistics xodk_gl_get_staging_statistics(void);
xodk_gl_procedure xodk_gl_get_proc_address(const char *name);

// XODK's OpenGL extension for vertex programs assembled offline (tools/vertex_program_assembler): loads count words of
// NV2A microcode (four per instruction slot) into program object id of target GL_VERTEX_PROGRAM_ARB. The program reads
// c0-c95 as the environment parameters (glProgramEnvParameter4fARB), as NV_vertex_program programs do.
#define XODK_GL_PROGRAM_MICROCODE 1
void __stdcall glProgramMicrocodeXODK(unsigned int target, unsigned int id, const unsigned int *words, int count);

#ifdef __cplusplus
}
#endif
