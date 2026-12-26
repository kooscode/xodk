// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/graphics/gpu.hpp>: the NV2A GPU. The device functions call their C++ twins; the method writers
// are inline (<xodk/graphics/gpu/push_buffer.h>), each writing at a cursor and
// returning the cursor after what it wrote. The block-level draws are xodk_gpu_draw_arrays_blocks and
// xodk_gpu_load_program_blocks, beside the writers xodk_gpu_draw_arrays and xodk_gpu_load_program:
//
//     xodk_gpu_push push = xodk_gpu_begin_push();
//     push = xodk_gpu_method(push, NV097_SET_DEPTH_TEST_ENABLE, 1);
//     xodk_gpu_end_push(push);

#pragma once

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <xodk/graphics/gpu/push_buffer.h>

#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum xodk_gpu_initialize_result {
    XODK_GPU_INITIALIZE_SUCCESS,
    XODK_GPU_INITIALIZE_ALREADY_RUNNING,
    XODK_GPU_INITIALIZE_OUT_OF_MEMORY,
    XODK_GPU_INITIALIZE_INTERRUPT_TAKEN,
    XODK_GPU_INITIALIZE_CLOCK_NOT_SET_UP,
    XODK_GPU_INITIALIZE_UNEXPECTED_MEMORY_LAYOUT,
    XODK_GPU_INITIALIZE_NO_INSTANCE_MEMORY,
    XODK_GPU_INITIALIZE_DMA_NOT_RESPONDING,
    XODK_GPU_INITIALIZE_DMA_TIMEOUT,
} xodk_gpu_initialize_result;

#define XODK_GPU_DMA_CLASS_2 0x02
#define XODK_GPU_DMA_CLASS_3 0x03
#define XODK_GPU_DMA_CLASS_3D 0x3D
#define XODK_GPU_ALL_MEMORY_LIMIT 0x03FFAFFF
#define XODK_GPU_COLOR_TARGET_HANDLE 9
#define XODK_GPU_DEPTH_TARGET_HANDLE 10

typedef struct xodk_gpu_dma_object {
    uint32_t handle;
    uint32_t instance;
    uint32_t object_class;
    uint32_t is_graphics;
} xodk_gpu_dma_object;

// A client that keeps a copy of the 3D engine's state (xodk_gpu_claim_state).
typedef struct xodk_gpu_state_owner {
    const char *name;
} xodk_gpu_state_owner;

typedef enum xodk_gpu_antialiasing {
    XODK_GPU_ANTIALIASING_NONE,
    XODK_GPU_ANTIALIASING_TWO_SAMPLES,
    XODK_GPU_ANTIALIASING_FOUR_SAMPLES,
} xodk_gpu_antialiasing;

// A render target (xodk_gpu_set_render_target); see gpu::RenderTarget. The antialiasing field takes an
// xodk_gpu_antialiasing value.
typedef struct xodk_gpu_render_target {
    void *color;
    void *depth_stencil;
    uint32_t color_format;
    uint32_t depth_format;
    uint32_t width;
    uint32_t height;
    uint32_t color_pitch;
    uint32_t depth_pitch;
    bool swizzled;
    uint8_t antialiasing;
} xodk_gpu_render_target;

typedef struct xodk_gpu_memory_statistics {
    size_t reserved_bytes;
    size_t used_bytes;
    size_t pending_free_bytes;
    size_t largest_free_block;
    uint32_t allocation_count;
    uint32_t region_count;
    uint32_t free_block_count;
    uint32_t free_block_histogram[8];
} xodk_gpu_memory_statistics;

// What the push buffer has carried since xodk_gpu_initialize (gpu::PushBufferStatistics).
typedef struct xodk_gpu_push_buffer_statistics {
    uint64_t words;
    uint64_t blocks;
    uint64_t waits;
    uint64_t wait_cycles;
} xodk_gpu_push_buffer_statistics;

// --- Device

const char *xodk_gpu_describe_initialize_result(xodk_gpu_initialize_result result);
bool xodk_gpu_set_push_buffer_size(size_t bytes);
bool xodk_gpu_set_extra_buffer_count(int count);
void xodk_gpu_set_color_format(uint32_t format);
bool xodk_gpu_set_depth_format(uint32_t format);
uint32_t xodk_gpu_get_color_format(void);
uint32_t xodk_gpu_get_depth_format(void);
// 1 to 3 colour buffers, a depth-stencil buffer or none, before xodk_gpu_initialize; the bytes they take while it runs.
bool xodk_gpu_set_framebuffer_count(int count);
int xodk_gpu_get_framebuffer_count(void);
bool xodk_gpu_set_depth_buffer_enabled(bool enabled);
bool xodk_gpu_is_depth_buffer_enabled(void);
size_t xodk_gpu_get_framebuffer_bytes(void);
xodk_gpu_initialize_result xodk_gpu_initialize(void);
void xodk_gpu_shutdown(void);
void xodk_gpu_shutdown_without_waiting(void);
xodk_gpu_initialize_result xodk_gpu_acquire(void);
void xodk_gpu_release(void);
bool xodk_gpu_is_acquired(void);
bool xodk_gpu_claim_state(const xodk_gpu_state_owner *owner);
void xodk_gpu_invalidate_state(void);
// step: null clears it (gpu.hpp, SetFrameResolveStep).
void xodk_gpu_set_frame_resolve_step(void (*step)(void *data), void *data);
void xodk_gpu_resolve_frame(void);

// A block of at most words words (xodk_gpu_begin_push: 16384).
xodk_gpu_push xodk_gpu_reserve(size_t words);
xodk_gpu_push xodk_gpu_begin_push(void);
void xodk_gpu_end_push(xodk_gpu_push push);
xodk_gpu_push_buffer_statistics xodk_gpu_get_push_buffer_statistics(void);
void xodk_gpu_rewind_push_buffer(void);
bool xodk_gpu_is_busy(void);
void xodk_gpu_wait_for_idle(void);

uint32_t xodk_gpu_insert_fence(void);
bool xodk_gpu_has_passed(uint32_t fence);
bool xodk_gpu_wait_for_fence(uint32_t fence, uint32_t timeout_milliseconds);
uint32_t xodk_gpu_get_last_fence(void);

// Report slots for the 3D engine's pixel counts and time stamps (gpu::ReportOffset, gpu::ClearReport,
// gpu::IsReportWritten, gpu::ReadReport).
#define XODK_GPU_REPORT_SLOTS 256
#define XODK_GPU_REPORT_HANDLE 18
uint32_t xodk_gpu_report_offset(uint32_t slot);
void xodk_gpu_clear_report(uint32_t slot);
bool xodk_gpu_is_report_written(uint32_t slot);
uint32_t xodk_gpu_read_report(uint32_t slot);
// A report's time stamp (gpu::ReadReportTime; xemu writes XODK_GPU_XEMU_REPORT_TIME into every report) and the GPU's
// timer in nanoseconds (gpu::GetGpuTime).
#define XODK_GPU_XEMU_REPORT_TIME 0x0011223344556677ull
uint64_t xodk_gpu_read_report_time(uint32_t slot);
uint64_t xodk_gpu_get_gpu_time(void);

uint32_t xodk_gpu_get_framebuffer_width(void);
uint32_t xodk_gpu_get_framebuffer_height(void);
uint32_t xodk_gpu_get_framebuffer_pitch(void);
uint32_t *xodk_gpu_get_back_buffer(void);
uint32_t *xodk_gpu_get_front_buffer(void);
uint32_t *xodk_gpu_get_extra_buffer(int index);
void xodk_gpu_target_back_buffer(void);
void xodk_gpu_target_extra_buffer(int index);
bool xodk_gpu_set_render_target(const xodk_gpu_render_target *target);
uint32_t xodk_gpu_color_bytes_per_pixel(uint32_t color_format);
xodk_gpu_render_target xodk_gpu_get_back_buffer_target(void);
void xodk_gpu_set_viewport(int x, int y, int width, int height, float z_near, float z_far);
void xodk_gpu_fill(int x, int y, int width, int height, uint32_t color);
void xodk_gpu_clear_depth_stencil(int x, int y, int width, int height);
void xodk_gpu_fill_depth_stencil(uint32_t depth_format, uint32_t depth, uint8_t stencil, uint32_t left, uint32_t top, uint32_t width,
                                 uint32_t height);
bool xodk_gpu_finish_frame(void);
void xodk_gpu_show_front_buffer(void);
void xodk_gpu_show_debug_screen(void);
void xodk_gpu_show_depth_buffer(void);
uint32_t xodk_gpu_wait_for_vertical_blank(void);
uint32_t xodk_gpu_get_vertical_blank_count(void);

// Memory the GPU reads, from the GPU heap (write-combined, below XODK_GPU_ALL_MEMORY_LIMIT); alignment a power of two (at
// least 64 is used). xodk_gpu_physical_address_of gives the address methods take; xodk_gpu_free_memory_after frees memory
// the GPU may still read once a fence has passed.
void *xodk_gpu_allocate_memory(size_t bytes, size_t alignment);
void xodk_gpu_free_memory(void *memory);
void xodk_gpu_free_memory_after(void *memory, uint32_t fence);
xodk_gpu_memory_statistics xodk_gpu_get_memory_statistics(void);

// Render targets' depth-stencil (depth_format) and colour (color_format) buffers of width x height pixels, in one of the
// GPU's spare tiles when one is free (*tiled says so; a tiled Z24S8 buffer is culled: the GPU rejects hidden pixels
// early): null when there is no memory, *pitch the pitch to draw with. Freed with xodk_gpu_free_memory or
// xodk_gpu_free_memory_after. xodk_gpu_set_color_tiles_enabled turns colour tiles off or on (for measuring).
void *xodk_gpu_allocate_depth_buffer(uint32_t depth_format, uint32_t width, uint32_t height, uint32_t *pitch, bool *tiled);
void *xodk_gpu_allocate_color_buffer(uint32_t color_format, uint32_t width, uint32_t height, uint32_t *pitch, bool *tiled);
void xodk_gpu_set_color_tiles_enabled(bool enabled);

// Where the CPU reads and writes GPU memory in plain line order: for memory in a tile, its alias at 0xF0000000 + its
// physical address (write-combined, slow to read); other memory as it is.
void *xodk_gpu_linear_view_of(const void *memory);
uint32_t xodk_gpu_physical_address_of(const void *memory);

void xodk_gpu_draw_arrays_blocks(xodk_gpu_primitive primitive, uint32_t start, uint32_t count);
void xodk_gpu_draw_elements16(xodk_gpu_primitive primitive, const uint16_t *indices, uint32_t count);
void xodk_gpu_draw_elements32(xodk_gpu_primitive primitive, const uint32_t *indices, uint32_t count);
void xodk_gpu_set_clear_rectangle(uint32_t x, uint32_t y, uint32_t width, uint32_t height);
void xodk_gpu_set_depth_range(float z_near, float z_far);
void xodk_gpu_set_vertex_attribute_pointer(xodk_gpu_vertex_attribute attribute, xodk_gpu_vertex_format format, uint32_t size, uint32_t stride,
                                           const void *data);
void xodk_gpu_load_program_blocks(uint32_t address, const xodk_gpu_program_instruction *instructions, uint32_t count);
void xodk_gpu_set_program_constants(uint32_t location, const float *vectors, uint32_t count);
void xodk_gpu_set_program_constant_matrices(uint32_t location, const float *matrices, uint32_t count, bool transpose);
void xodk_gpu_set_specular_shininess(float shininess);
void xodk_gpu_set_back_specular_shininess(float shininess);
void xodk_gpu_set_light_spot(uint32_t light, float exponent, float cutoff, float direction_x, float direction_y, float direction_z);

void xodk_gpu_print_overlay(const char *format, ...) __attribute__((format(printf, 1, 2)));
void xodk_gpu_print_overlay_at(int row, int column, const char *format, ...) __attribute__((format(printf, 3, 4)));
void xodk_gpu_clear_overlay(void);
void xodk_gpu_draw_overlay(void);

xodk_gpu_dma_object xodk_gpu_create_dma_object(uint32_t handle, uint32_t object_class, uint32_t base, uint32_t limit);
void xodk_gpu_bind_object(const xodk_gpu_dma_object *object);
void xodk_gpu_set_dma_address(const xodk_gpu_dma_object *object, const void *address, uint32_t limit);
void xodk_gpu_bind_subchannel(xodk_gpu_subchannel subchannel, const xodk_gpu_dma_object *object);

#ifdef __cplusplus
}
#endif
