// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The graphics area's C API (include/xodk/graphics/*.h): each function is one call into its C++ twin, which link-time
// optimisation folds (docs/cpp_style.md §8). The C structures carry the C++ ones' layouts, checked here.

#include "graphics/canvas/textures.h"
#include "graphics/image/image_private.h"

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>
#include <xodk/graphics/canvas.h>
#include <xodk/graphics/canvas.hpp>
#include <xodk/graphics/gpu.h>
#include <xodk/graphics/gpu.hpp>
#include <xodk/graphics/image.h>
#include <xodk/graphics/image.hpp>
#include <xodk/graphics/shader.h>
#include <xodk/graphics/shader.hpp>
#include <xodk/graphics/swizzle.h>
#include <xodk/graphics/swizzle.hpp>
#include <xodk/graphics/video.h>
#include <xodk/graphics/video.hpp>

using namespace xodk::graphics;

static_assert(sizeof(xodk_video_mode) == sizeof(video::VideoMode));
static_assert(offsetof(xodk_video_mode, bits_per_pixel) == offsetof(video::VideoMode, bitsPerPixel));
static_assert(offsetof(xodk_video_mode, refresh_hz) == offsetof(video::VideoMode, refreshHz));
static_assert(sizeof(xodk_gamma_ramp_entry) == sizeof(video::GammaRampEntry));
static_assert(XODK_VIDEO_AV_PACK_COMPOSITE == static_cast<uint32_t>(video::AvPack::COMPOSITE));
static_assert(XODK_VIDEO_AV_PACK_COMPONENT == static_cast<uint32_t>(video::AvPack::COMPONENT));
static_assert(XODK_VIDEO_AV_PACK_S_VIDEO == static_cast<uint32_t>(video::AvPack::S_VIDEO));
static_assert(sizeof(xodk_video_mode_list_position) == sizeof(video::ModeListPosition));
static_assert(sizeof(xodk_video_previous_title_frame) == sizeof(video::PreviousTitleFrame));
static_assert(offsetof(xodk_video_previous_title_frame, bits_per_pixel) == offsetof(video::PreviousTitleFrame, bitsPerPixel));
static_assert(XODK_VIDEO_GAMMA_RAMP_ENTRIES == video::GAMMA_RAMP_ENTRIES);
static_assert(XODK_VIDEO_DEFAULT_REFRESH_HZ == video::DEFAULT_REFRESH_HZ);
static_assert(XODK_VIDEO_DEFAULT_BITS_PER_PIXEL == video::DEFAULT_BITS_PER_PIXEL);
static_assert(XODK_VIDEO_ENCODER_AV_PACK == video::ENCODER_AV_PACK && XODK_VIDEO_ENCODER_STANDARD == video::ENCODER_STANDARD);
static_assert(XODK_VIDEO_ENCODER_WIDESCREEN == video::ENCODER_WIDESCREEN && XODK_VIDEO_ENCODER_LETTERBOX == video::ENCODER_LETTERBOX);
static_assert(XODK_VIDEO_ENCODER_480P == video::ENCODER_480P && XODK_VIDEO_ENCODER_720P == video::ENCODER_720P);
static_assert(XODK_VIDEO_ENCODER_1080I == video::ENCODER_1080I);
static_assert(sizeof(xodk_gpu_dma_object) == sizeof(gpu::DmaObject));
static_assert(offsetof(xodk_gpu_dma_object, is_graphics) == offsetof(gpu::DmaObject, isGraphics));
static_assert(XODK_GPU_SUBCHANNEL_SURFACES_2D == static_cast<int>(gpu::Subchannel::SURFACES_2D));
static_assert(XODK_GPU_SUBCHANNEL_IMAGE_BLIT == static_cast<int>(gpu::Subchannel::IMAGE_BLIT));
static_assert(XODK_GPU_SUBCHANNEL_MEMORY_COPY == static_cast<int>(gpu::Subchannel::MEMORY_COPY));
static_assert(sizeof(xodk_gpu_program_instruction) == sizeof(gpu::ProgramInstruction));
static_assert(XODK_GPU_PRIMITIVE_POLYGON == static_cast<int>(gpu::Primitive::POLYGON));
static_assert(XODK_GPU_ATTRIBUTE_TEXTURE3 == static_cast<int>(gpu::VertexAttribute::TEXTURE3));
static_assert(sizeof(xodk_gpu_state_owner) == sizeof(gpu::StateOwner));
static_assert(sizeof(xodk_gpu_render_target) == sizeof(gpu::RenderTarget));
static_assert(offsetof(xodk_gpu_render_target, depth_pitch) == offsetof(gpu::RenderTarget, depthPitch));
static_assert(offsetof(xodk_gpu_render_target, swizzled) == offsetof(gpu::RenderTarget, swizzled));
static_assert(offsetof(xodk_gpu_render_target, antialiasing) == offsetof(gpu::RenderTarget, antialiasing));
static_assert(XODK_GPU_ANTIALIASING_FOUR_SAMPLES == static_cast<int>(gpu::Antialiasing::FOUR_SAMPLES));
static_assert(XODK_GPU_REPORT_SLOTS == gpu::REPORT_SLOTS);
static_assert(XODK_GPU_REPORT_HANDLE == gpu::REPORT_HANDLE);
static_assert(XODK_GPU_XEMU_REPORT_TIME == gpu::XEMU_REPORT_TIME);
static_assert(sizeof(xodk_gpu_memory_statistics) == sizeof(gpu::MemoryStatistics));
static_assert(offsetof(xodk_gpu_memory_statistics, region_count) == offsetof(gpu::MemoryStatistics, regionCount));
static_assert(sizeof(xodk_gpu_push_buffer_statistics) == sizeof(gpu::PushBufferStatistics));
static_assert(offsetof(xodk_gpu_push_buffer_statistics, wait_cycles) == offsetof(gpu::PushBufferStatistics, waitCycles));
static_assert(XODK_GPU_VERTEX_FORMAT_SHORT == static_cast<int>(gpu::VertexFormat::SHORT));
static_assert(XODK_GPU_INITIALIZE_DMA_TIMEOUT == static_cast<int>(gpu::InitializeResult::DMA_TIMEOUT));
static_assert(XODK_GPU_COLOR_TARGET_HANDLE == gpu::COLOR_TARGET_HANDLE && XODK_GPU_DEPTH_TARGET_HANDLE == gpu::DEPTH_TARGET_HANDLE);
static_assert(XODK_GPU_ALL_MEMORY_LIMIT == gpu::ALL_MEMORY_LIMIT && XODK_GPU_DMA_CLASS_3D == gpu::DMA_CLASS_3D);
static_assert(XODK_IMAGE_LOAD_OUT_OF_MEMORY == static_cast<int>(image::LoadResult::OUT_OF_MEMORY));
static_assert(XODK_IMAGE_TEXTURE_SWIZZLED == static_cast<int>(image::TextureLayout::SWIZZLED));
static_assert(XODK_IMAGE_LOAD_UNSUPPORTED == static_cast<int>(image::LoadResult::UNSUPPORTED));
static_assert(XODK_IMAGE_DXT5 == static_cast<int>(image::CompressedFormat::DXT5));
static_assert(XODK_IMAGE_MIPMAPS_ALL == static_cast<int>(image::Mipmaps::ALL));
static_assert(XODK_IMAGE_COMPRESSION_BEST == static_cast<int>(image::CompressionQuality::BEST));
static_assert(XODK_SHADER_ASSEMBLE_INVALID_SETUP == static_cast<int>(shader::AssembleResult::INVALID_SETUP));
static_assert(XODK_SHADER_PROGRAM_SLOTS == shader::PROGRAM_SLOTS && XODK_SHADER_FIRST_CONSTANT_REGISTER == shader::FIRST_CONSTANT_REGISTER);
static_assert(XODK_SHADER_LAST_CONSTANT_REGISTER == shader::LAST_CONSTANT_REGISTER);
static_assert(XODK_SHADER_VIEWPORT_SCALE_REGISTER == shader::VIEWPORT_SCALE_REGISTER);
static_assert(XODK_SHADER_VIEWPORT_OFFSET_REGISTER == shader::VIEWPORT_OFFSET_REGISTER);
static_assert(XODK_SHADER_TEXTURE_CUBE_MAP == static_cast<int>(shader::TextureKind::CUBE_MAP));
static_assert(XODK_VIDEO_ENCODER_50HZ == video::ENCODER_50HZ && XODK_VIDEO_ENCODER_60HZ == video::ENCODER_60HZ);

// --- Video

extern "C" bool xodk_video_set_mode(int width, int height, int bits_per_pixel, int refresh_hz)
{
    return video::SetMode(width, height, bits_per_pixel, refresh_hz);
}

extern "C" bool xodk_video_set_mode_keeping_picture(int width, int height, int bits_per_pixel, int refresh_hz)
{
    return video::SetMode(width, height, bits_per_pixel, refresh_hz, video::StartPicture::KEEP);
}

extern "C" xodk_video_mode xodk_video_get_mode(void)
{
    video::VideoMode mode = video::GetMode();
    return xodk_video_mode{mode.width, mode.height, mode.bitsPerPixel, mode.refreshHz};
}

extern "C" bool xodk_video_next_mode(xodk_video_mode_list_position *position, int bits_per_pixel, int refresh_hz, xodk_video_mode *mode)
{
    return video::NextMode(*reinterpret_cast<video::ModeListPosition *>(position), bits_per_pixel, refresh_hz,
                           reinterpret_cast<video::VideoMode *>(mode));
}

extern "C" xodk_video_av_pack xodk_video_get_av_pack(void)
{
    return static_cast<xodk_video_av_pack>(video::GetAvPack());
}

extern "C" const char *xodk_video_describe_av_pack(xodk_video_av_pack pack)
{
    return video::DescribeAvPack(static_cast<video::AvPack>(pack));
}

extern "C" bool xodk_video_is_progressive(const xodk_video_mode *mode)
{
    return video::IsProgressive(video::VideoMode{mode->width, mode->height, mode->bits_per_pixel, mode->refresh_hz});
}

extern "C" uint32_t xodk_video_get_encoder_settings(void)
{
    return video::GetEncoderSettings();
}

extern "C" uint32_t xodk_video_get_av_mode(void)
{
    return video::GetAvMode();
}

extern "C" bool xodk_video_take_previous_title_frame(xodk_video_previous_title_frame *picture)
{
    return video::TakePreviousTitleFrame(reinterpret_cast<video::PreviousTitleFrame *>(picture));
}

extern "C" void xodk_video_release_previous_title_frame(void)
{
    video::ReleasePreviousTitleFrame();
}

extern "C" uint8_t *xodk_video_get_framebuffer(void)
{
    return video::GetFramebuffer();
}

extern "C" void xodk_video_set_framebuffer(uint8_t *framebuffer)
{
    video::SetFramebuffer(framebuffer);
}

extern "C" void xodk_video_release_framebuffer(void)
{
    static_cast<void>(video::ReleaseFramebuffer());
}

extern "C" void xodk_video_flush_framebuffer(void)
{
    video::FlushFramebuffer();
}

extern "C" void xodk_video_set_flicker_filter(int level)
{
    video::SetFlickerFilter(level);
}

extern "C" void xodk_video_set_soften_filter(bool enabled)
{
    video::SetSoftenFilter(enabled);
}

extern "C" void xodk_video_set_output_enabled(bool enabled)
{
    video::SetOutputEnabled(enabled);
}

extern "C" void xodk_video_set_gamma_ramp(size_t first, const xodk_gamma_ramp_entry *entries, size_t count)
{
    video::SetGammaRamp(first, std::span(reinterpret_cast<const video::GammaRampEntry *>(entries), count));
}

extern "C" void xodk_video_wait_for_vertical_blank(void)
{
    video::WaitForVerticalBlank();
}

// --- GPU

namespace {

const gpu::DmaObject &DmaObjectOf(const xodk_gpu_dma_object *object)
{
    return *reinterpret_cast<const gpu::DmaObject *>(object);
}

}  // namespace

extern "C" const char *xodk_gpu_describe_initialize_result(xodk_gpu_initialize_result result)
{
    return gpu::DescribeInitializeResult(static_cast<gpu::InitializeResult>(result));
}

extern "C" bool xodk_gpu_set_push_buffer_size(size_t bytes)
{
    return gpu::SetPushBufferSize(bytes);
}

extern "C" bool xodk_gpu_set_extra_buffer_count(int count)
{
    return gpu::SetExtraBufferCount(count);
}

extern "C" void xodk_gpu_set_color_format(uint32_t format)
{
    gpu::SetColorFormat(format);
}

extern "C" uint32_t xodk_gpu_get_color_format(void)
{
    return gpu::GetColorFormat();
}

extern "C" xodk_gpu_initialize_result xodk_gpu_initialize(void)
{
    return static_cast<xodk_gpu_initialize_result>(gpu::Initialize());
}

extern "C" void xodk_gpu_shutdown(void)
{
    gpu::Shutdown();
}

extern "C" void xodk_gpu_shutdown_without_waiting(void)
{
    gpu::ShutdownWithoutWaiting();
}

extern "C" bool xodk_gpu_set_depth_format(uint32_t format)
{
    return gpu::SetDepthFormat(format);
}

extern "C" uint32_t xodk_gpu_get_depth_format(void)
{
    return gpu::GetDepthFormat();
}

extern "C" bool xodk_gpu_set_framebuffer_count(int count)
{
    return gpu::SetFramebufferCount(count);
}

extern "C" int xodk_gpu_get_framebuffer_count(void)
{
    return gpu::GetFramebufferCount();
}

extern "C" bool xodk_gpu_set_depth_buffer_enabled(bool enabled)
{
    return gpu::SetDepthBufferEnabled(enabled);
}

extern "C" bool xodk_gpu_is_depth_buffer_enabled(void)
{
    return gpu::IsDepthBufferEnabled();
}

extern "C" size_t xodk_gpu_get_framebuffer_bytes(void)
{
    return gpu::GetFramebufferBytes();
}

extern "C" xodk_gpu_initialize_result xodk_gpu_acquire(void)
{
    return static_cast<xodk_gpu_initialize_result>(gpu::Acquire());
}

extern "C" void xodk_gpu_release(void)
{
    gpu::Release();
}

extern "C" bool xodk_gpu_is_acquired(void)
{
    return gpu::IsAcquired();
}

extern "C" void xodk_gpu_set_frame_resolve_step(void (*step)(void *data), void *data)
{
    gpu::SetFrameResolveStep(step, data);
}

extern "C" void xodk_gpu_resolve_frame(void)
{
    gpu::ResolveFrame();
}

extern "C" bool xodk_gpu_claim_state(const xodk_gpu_state_owner *owner)
{
    return gpu::ClaimState(*reinterpret_cast<const gpu::StateOwner *>(owner));
}

extern "C" void xodk_gpu_invalidate_state(void)
{
    gpu::InvalidateState();
}

extern "C" xodk_gpu_push xodk_gpu_reserve(size_t words)
{
    return gpu::Reserve(words).Cursor();
}

extern "C" uint32_t xodk_gpu_insert_fence(void)
{
    return gpu::InsertFence();
}

extern "C" bool xodk_gpu_has_passed(uint32_t fence)
{
    return gpu::HasPassed(fence);
}

extern "C" bool xodk_gpu_wait_for_fence(uint32_t fence, uint32_t timeout_milliseconds)
{
    return gpu::WaitForFence(fence, timeout_milliseconds);
}

extern "C" uint32_t xodk_gpu_get_last_fence(void)
{
    return gpu::GetLastFence();
}

extern "C" bool xodk_gpu_set_render_target(const xodk_gpu_render_target *target)
{
    return gpu::SetRenderTarget(*reinterpret_cast<const gpu::RenderTarget *>(target));
}

extern "C" uint32_t xodk_gpu_color_bytes_per_pixel(uint32_t color_format)
{
    return gpu::ColorBytesPerPixel(color_format);
}

extern "C" uint32_t xodk_gpu_report_offset(uint32_t slot)
{
    return gpu::ReportOffset(slot);
}

extern "C" void xodk_gpu_clear_report(uint32_t slot)
{
    gpu::ClearReport(slot);
}

extern "C" bool xodk_gpu_is_report_written(uint32_t slot)
{
    return gpu::IsReportWritten(slot);
}

extern "C" uint32_t xodk_gpu_read_report(uint32_t slot)
{
    return gpu::ReadReport(slot);
}

extern "C" uint64_t xodk_gpu_read_report_time(uint32_t slot)
{
    return gpu::ReadReportTime(slot);
}

extern "C" uint64_t xodk_gpu_get_gpu_time(void)
{
    return gpu::GetGpuTime();
}

extern "C" xodk_gpu_render_target xodk_gpu_get_back_buffer_target(void)
{
    gpu::RenderTarget target = gpu::GetBackBufferTarget();
    xodk_gpu_render_target result;
    memcpy(&result, &target, sizeof(result));
    return result;
}

extern "C" void xodk_gpu_free_memory_after(void *memory, uint32_t fence)
{
    gpu::FreeMemoryAfter(memory, fence);
}

extern "C" xodk_gpu_memory_statistics xodk_gpu_get_memory_statistics(void)
{
    gpu::MemoryStatistics statistics = gpu::GetMemoryStatistics();
    xodk_gpu_memory_statistics result;
    memcpy(&result, &statistics, sizeof(result));
    return result;
}

extern "C" xodk_gpu_push xodk_gpu_begin_push(void)
{
    return gpu::BeginPush().Cursor();
}

extern "C" void xodk_gpu_end_push(xodk_gpu_push push)
{
    gpu::EndPush(gpu::PushBuffer(push));
}

extern "C" xodk_gpu_push_buffer_statistics xodk_gpu_get_push_buffer_statistics(void)
{
    gpu::PushBufferStatistics statistics = gpu::GetPushBufferStatistics();
    xodk_gpu_push_buffer_statistics result;
    memcpy(&result, &statistics, sizeof(result));
    return result;
}

extern "C" void xodk_gpu_rewind_push_buffer(void)
{
    gpu::RewindPushBuffer();
}

extern "C" bool xodk_gpu_is_busy(void)
{
    return gpu::IsBusy();
}

extern "C" void xodk_gpu_wait_for_idle(void)
{
    gpu::WaitForIdle();
}

extern "C" uint32_t xodk_gpu_get_framebuffer_width(void)
{
    return gpu::GetFramebufferWidth();
}

extern "C" uint32_t xodk_gpu_get_framebuffer_height(void)
{
    return gpu::GetFramebufferHeight();
}

extern "C" uint32_t xodk_gpu_get_framebuffer_pitch(void)
{
    return gpu::GetFramebufferPitch();
}

extern "C" uint32_t *xodk_gpu_get_back_buffer(void)
{
    return gpu::GetBackBuffer();
}

extern "C" uint32_t *xodk_gpu_get_front_buffer(void)
{
    return gpu::GetFrontBuffer();
}

extern "C" uint32_t *xodk_gpu_get_extra_buffer(int index)
{
    return gpu::GetExtraBuffer(index);
}

extern "C" void xodk_gpu_target_back_buffer(void)
{
    gpu::TargetBackBuffer();
}

extern "C" void xodk_gpu_target_extra_buffer(int index)
{
    gpu::TargetExtraBuffer(index);
}

extern "C" void xodk_gpu_set_viewport(int x, int y, int width, int height, float z_near, float z_far)
{
    gpu::SetViewport(x, y, width, height, z_near, z_far);
}

extern "C" void xodk_gpu_fill(int x, int y, int width, int height, uint32_t color)
{
    gpu::Fill(x, y, width, height, color);
}

extern "C" void xodk_gpu_clear_depth_stencil(int x, int y, int width, int height)
{
    gpu::ClearDepthStencil(x, y, width, height);
}

extern "C" void xodk_gpu_fill_depth_stencil(uint32_t depth_format, uint32_t depth, uint8_t stencil, uint32_t left, uint32_t top, uint32_t width,
                                            uint32_t height)
{
    gpu::FillDepthStencil(depth_format, depth, stencil, left, top, width, height);
}

extern "C" bool xodk_gpu_finish_frame(void)
{
    return gpu::FinishFrame();
}

extern "C" void xodk_gpu_show_front_buffer(void)
{
    gpu::ShowFrontBuffer();
}

extern "C" void xodk_gpu_show_debug_screen(void)
{
    gpu::ShowDebugScreen();
}

extern "C" void xodk_gpu_show_depth_buffer(void)
{
    gpu::ShowDepthBuffer();
}

extern "C" uint32_t xodk_gpu_wait_for_vertical_blank(void)
{
    return gpu::WaitForVerticalBlank();
}

extern "C" uint32_t xodk_gpu_get_vertical_blank_count(void)
{
    return gpu::GetVerticalBlankCount();
}

extern "C" void *xodk_gpu_allocate_memory(size_t bytes, size_t alignment)
{
    return gpu::AllocateMemory(bytes, alignment);
}

extern "C" void *xodk_gpu_allocate_depth_buffer(uint32_t depth_format, uint32_t width, uint32_t height, uint32_t *pitch, bool *tiled)
{
    gpu::SurfaceMemory buffer = gpu::AllocateDepthBuffer(depth_format, width, height);
    *pitch = buffer.pitch;
    *tiled = buffer.tiled;
    return buffer.memory;
}

extern "C" void *xodk_gpu_allocate_color_buffer(uint32_t color_format, uint32_t width, uint32_t height, uint32_t *pitch, bool *tiled)
{
    gpu::SurfaceMemory buffer = gpu::AllocateColorBuffer(color_format, width, height);
    *pitch = buffer.pitch;
    *tiled = buffer.tiled;
    return buffer.memory;
}

extern "C" void xodk_gpu_set_color_tiles_enabled(bool enabled)
{
    gpu::SetColorTilesEnabled(enabled);
}

extern "C" void *xodk_gpu_linear_view_of(const void *memory)
{
    return gpu::LinearViewOf(memory);
}

extern "C" void xodk_gpu_free_memory(void *memory)
{
    gpu::FreeMemory(memory);
}

extern "C" uint32_t xodk_gpu_physical_address_of(const void *memory)
{
    return gpu::PhysicalAddressOf(memory);
}

extern "C" void xodk_gpu_draw_arrays_blocks(xodk_gpu_primitive primitive, uint32_t start, uint32_t count)
{
    gpu::DrawArrays(static_cast<gpu::Primitive>(primitive), start, count);
}

extern "C" void xodk_gpu_draw_elements16(xodk_gpu_primitive primitive, const uint16_t *indices, uint32_t count)
{
    gpu::DrawElements16(static_cast<gpu::Primitive>(primitive), indices, count);
}

extern "C" void xodk_gpu_draw_elements32(xodk_gpu_primitive primitive, const uint32_t *indices, uint32_t count)
{
    gpu::DrawElements32(static_cast<gpu::Primitive>(primitive), indices, count);
}

extern "C" void xodk_gpu_set_clear_rectangle(uint32_t x, uint32_t y, uint32_t width, uint32_t height)
{
    gpu::SetClearRectangle(x, y, width, height);
}

extern "C" void xodk_gpu_set_depth_range(float z_near, float z_far)
{
    gpu::SetDepthRange(z_near, z_far);
}

extern "C" void xodk_gpu_set_vertex_attribute_pointer(xodk_gpu_vertex_attribute attribute, xodk_gpu_vertex_format format, uint32_t size,
                                                      uint32_t stride, const void *data)
{
    gpu::SetVertexAttributePointer(static_cast<gpu::VertexAttribute>(attribute), static_cast<gpu::VertexFormat>(format), size, stride, data);
}

extern "C" void xodk_gpu_load_program_blocks(uint32_t address, const xodk_gpu_program_instruction *instructions, uint32_t count)
{
    gpu::LoadProgram(address, reinterpret_cast<const gpu::ProgramInstruction *>(instructions), count);
}

extern "C" void xodk_gpu_set_program_constants(uint32_t location, const float *vectors, uint32_t count)
{
    gpu::SetProgramConstants(location, vectors, count);
}

extern "C" void xodk_gpu_set_program_constant_matrices(uint32_t location, const float *matrices, uint32_t count, bool transpose)
{
    gpu::SetProgramConstantMatrices(location, matrices, count, transpose);
}

extern "C" void xodk_gpu_set_specular_shininess(float shininess)
{
    gpu::SetSpecularShininess(shininess);
}

extern "C" void xodk_gpu_set_back_specular_shininess(float shininess)
{
    gpu::SetBackSpecularShininess(shininess);
}

extern "C" void xodk_gpu_set_light_spot(uint32_t light, float exponent, float cutoff, float direction_x, float direction_y, float direction_z)
{
    gpu::SetLightSpot(light, exponent, cutoff, direction_x, direction_y, direction_z);
}

extern "C" void xodk_gpu_print_overlay(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    gpu::PrintOverlayArguments(format, arguments);
    va_end(arguments);
}

extern "C" void xodk_gpu_print_overlay_at(int row, int column, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    gpu::PrintOverlayAtArguments(row, column, format, arguments);
    va_end(arguments);
}

extern "C" void xodk_gpu_clear_overlay(void)
{
    gpu::ClearOverlay();
}

extern "C" void xodk_gpu_draw_overlay(void)
{
    gpu::DrawOverlay();
}

extern "C" xodk_gpu_dma_object xodk_gpu_create_dma_object(uint32_t handle, uint32_t object_class, uint32_t base, uint32_t limit)
{
    gpu::DmaObject object = gpu::CreateDmaObject(handle, object_class, base, limit);
    return xodk_gpu_dma_object{object.handle, object.instance, object.objectClass, object.isGraphics};
}

extern "C" void xodk_gpu_bind_object(const xodk_gpu_dma_object *object)
{
    gpu::BindObject(DmaObjectOf(object));
}

extern "C" void xodk_gpu_set_dma_address(const xodk_gpu_dma_object *object, const void *address, uint32_t limit)
{
    gpu::SetDmaAddress(DmaObjectOf(object), address, limit);
}

extern "C" void xodk_gpu_bind_subchannel(xodk_gpu_subchannel subchannel, const xodk_gpu_dma_object *object)
{
    gpu::BindSubchannel(static_cast<gpu::Subchannel>(subchannel), DmaObjectOf(object));
}

// --- Swizzling

extern "C" void xodk_gpu_swizzle_box(const uint8_t *linear, unsigned int width, unsigned int height, unsigned int depth, uint8_t *swizzled,
                                     unsigned int row_pitch, unsigned int slice_pitch, unsigned int bytes_per_pixel)
{
    gpu::SwizzleBox(linear, width, height, depth, swizzled, row_pitch, slice_pitch, bytes_per_pixel);
}

extern "C" void xodk_gpu_unswizzle_box(const uint8_t *swizzled, unsigned int width, unsigned int height, unsigned int depth, uint8_t *linear,
                                       unsigned int row_pitch, unsigned int slice_pitch, unsigned int bytes_per_pixel)
{
    gpu::UnswizzleBox(swizzled, width, height, depth, linear, row_pitch, slice_pitch, bytes_per_pixel);
}

extern "C" void xodk_gpu_swizzle_rectangle(const uint8_t *linear, unsigned int width, unsigned int height, uint8_t *swizzled, unsigned int pitch,
                                           unsigned int bytes_per_pixel)
{
    gpu::SwizzleRectangle(linear, width, height, swizzled, pitch, bytes_per_pixel);
}

extern "C" void xodk_gpu_unswizzle_rectangle(const uint8_t *swizzled, unsigned int width, unsigned int height, uint8_t *linear, unsigned int pitch,
                                             unsigned int bytes_per_pixel)
{
    gpu::UnswizzleRectangle(swizzled, width, height, linear, pitch, bytes_per_pixel);
}

static_assert(sizeof(xodk_gpu_swizzled_box) == sizeof(gpu::SwizzledBox));
static_assert(offsetof(xodk_gpu_swizzled_box, depth) == offsetof(gpu::SwizzledBox, depth));

extern "C" void xodk_gpu_swizzle_sub_box(const uint8_t *linear, unsigned int row_pitch, unsigned int slice_pitch, const xodk_gpu_swizzled_box *box,
                                         uint8_t *swizzled, unsigned int texture_width, unsigned int texture_height, unsigned int texture_depth,
                                         unsigned int bytes_per_pixel)
{
    gpu::SwizzleSubBox(linear, row_pitch, slice_pitch, *reinterpret_cast<const gpu::SwizzledBox *>(box), swizzled, texture_width, texture_height,
                       texture_depth, bytes_per_pixel);
}

extern "C" void xodk_gpu_unswizzle_sub_box(const uint8_t *swizzled, unsigned int texture_width, unsigned int texture_height, unsigned int texture_depth,
                                           const xodk_gpu_swizzled_box *box, uint8_t *linear, unsigned int row_pitch, unsigned int slice_pitch,
                                           unsigned int bytes_per_pixel)
{
    gpu::UnswizzleSubBox(swizzled, texture_width, texture_height, texture_depth, *reinterpret_cast<const gpu::SwizzledBox *>(box), linear, row_pitch,
                         slice_pitch, bytes_per_pixel);
}

// --- Images

namespace {

// The C image takes the C++ one's pixels in memory of its own, which xodk_image_free releases.
xodk_image_load_result HandOver(image::LoadResult result, const image::Image &loaded, xodk_image *converted)
{
    *converted = xodk_image{0, 0, nullptr};
    if (result != image::LoadResult::SUCCESS)
        return static_cast<xodk_image_load_result>(result);
    size_t bytes = loaded.pixels.size() * sizeof(uint32_t);
    auto *pixels = static_cast<uint32_t *>(std::malloc(bytes == 0 ? 1 : bytes));
    if (pixels == nullptr)
        return XODK_IMAGE_LOAD_OUT_OF_MEMORY;
    std::memcpy(pixels, loaded.pixels.data(), bytes);
    *converted = xodk_image{loaded.width, loaded.height, pixels};
    return XODK_IMAGE_LOAD_SUCCESS;
}

}  // namespace

extern "C" const char *xodk_image_describe_load_result(xodk_image_load_result result)
{
    return image::DescribeLoadResult(static_cast<image::LoadResult>(result));
}

extern "C" xodk_image_load_result xodk_image_load(const char *path, xodk_image *converted)
{
    image::Image loaded;
    return HandOver(image::Load(path, &loaded), loaded, converted);
}

extern "C" xodk_image_load_result xodk_image_load_from_memory(const void *data, size_t bytes, xodk_image *converted)
{
    image::Image loaded;
    return HandOver(image::LoadFromMemory(data, bytes, &loaded), loaded, converted);
}

extern "C" void xodk_image_free(xodk_image *converted)
{
    std::free(converted->pixels);
    *converted = xodk_image{0, 0, nullptr};
}

extern "C" void *xodk_image_create_texture(const xodk_image *converted, xodk_image_texture_layout layout)
{
    return image::CreateTextureFromPixels(converted->width, converted->height, converted->pixels, static_cast<image::TextureLayout>(layout));
}

// --- Compressed images

namespace {

// The C compressed image takes the C++ one's blocks in memory of its own, which xodk_image_free_compressed releases.
bool HandOverCompressed(const image::CompressedImage &compressed, xodk_compressed_image *converted)
{
    *converted = xodk_compressed_image{};
    auto *blocks = static_cast<uint8_t *>(std::malloc(compressed.blocks.empty() ? 1 : compressed.blocks.size()));
    if (blocks == nullptr)
        return false;
    std::memcpy(blocks, compressed.blocks.data(), compressed.blocks.size());
    *converted = xodk_compressed_image{compressed.width,     compressed.height,     static_cast<xodk_image_compressed_format>(compressed.format),
                                       compressed.premultipliedAlpha, compressed.faceCount, compressed.levelCount, blocks, compressed.blocks.size()};
    return true;
}

image::CompressedImageView ViewOf(const xodk_compressed_image *converted)
{
    return image::CompressedImageView{converted->width,      converted->height,     static_cast<image::CompressedFormat>(converted->format),
                                      converted->premultiplied_alpha, converted->face_count, converted->level_count, converted->blocks, converted->bytes};
}

xodk_image_load_result HandOverLoaded(image::LoadResult result, const image::CompressedImage &loaded, xodk_compressed_image *converted)
{
    *converted = xodk_compressed_image{};
    if (result != image::LoadResult::SUCCESS)
        return static_cast<xodk_image_load_result>(result);
    return HandOverCompressed(loaded, converted) ? XODK_IMAGE_LOAD_SUCCESS : XODK_IMAGE_LOAD_OUT_OF_MEMORY;
}

}  // namespace

extern "C" const char *xodk_image_describe_compressed_format(xodk_image_compressed_format format)
{
    return image::DescribeCompressedFormat(static_cast<image::CompressedFormat>(format));
}

extern "C" xodk_compressed_level xodk_image_find_level(const xodk_compressed_image *converted, uint32_t face, uint32_t level)
{
    image::CompressedLevel found = image::FindLevel(ViewOf(converted), face, level);
    return xodk_compressed_level{found.width, found.height, found.blocks, found.bytes};
}

extern "C" xodk_image_load_result xodk_image_load_dds(const char *path, xodk_compressed_image *converted)
{
    image::CompressedImage loaded;
    return HandOverLoaded(image::LoadDDS(path, &loaded), loaded, converted);
}

extern "C" xodk_image_load_result xodk_image_load_dds_from_memory(const void *data, size_t bytes, xodk_compressed_image *converted)
{
    image::CompressedImage loaded;
    return HandOverLoaded(image::LoadDDSFromMemory(data, bytes, &loaded), loaded, converted);
}

extern "C" bool xodk_image_save_dds(const xodk_compressed_image *converted, const char *path)
{
    return image::SaveDDS(ViewOf(converted), path);
}

extern "C" xodk_image_compressed_format xodk_image_choose_compressed_format(const xodk_image *converted)
{
    size_t count = static_cast<size_t>(converted->width) * converted->height;
    return static_cast<xodk_image_compressed_format>(image::ChooseCompressedFormat(converted->pixels, count));
}

extern "C" bool xodk_image_compress(const xodk_image *converted, xodk_image_compressed_format format, xodk_image_mipmaps mipmaps,
                                    xodk_image_compression_quality quality, xodk_compressed_image *compressed)
{
    image::CompressedImage result;
    std::array<const uint32_t *, 1> faces = {converted->pixels};
    *compressed = xodk_compressed_image{};
    return image::CompressPixels(faces, converted->width, converted->height, static_cast<image::CompressedFormat>(format),
                                 static_cast<image::Mipmaps>(mipmaps), static_cast<image::CompressionQuality>(quality), &result)
           && HandOverCompressed(result, compressed);
}

extern "C" bool xodk_image_compress_cube_map(const xodk_image *converted, xodk_image_compressed_format format, xodk_image_mipmaps mipmaps,
                                             xodk_image_compression_quality quality, xodk_compressed_image *compressed)
{
    image::CompressedImage result;
    std::array<const uint32_t *, 6> faces;
    *compressed = xodk_compressed_image{};
    for (size_t face = 0; face < faces.size(); face++) {
        if (converted[face].width != converted[0].width || converted[face].height != converted[0].height)
            return false;
        faces[face] = converted[face].pixels;
    }
    return image::CompressPixels(faces, converted[0].width, converted[0].height, static_cast<image::CompressedFormat>(format),
                                 static_cast<image::Mipmaps>(mipmaps), static_cast<image::CompressionQuality>(quality), &result)
           && HandOverCompressed(result, compressed);
}

extern "C" void xodk_image_free_compressed(xodk_compressed_image *converted)
{
    std::free(converted->blocks);
    *converted = xodk_compressed_image{};
}

// --- Shaders

// The C API's objects are the C++ ones.
struct xodk_shader_vertex_program {
    shader::VertexProgram program;
};

struct xodk_shader_pixel_setup {
    shader::PixelSetup setup;
};

extern "C" const char *xodk_shader_describe_assemble_result(xodk_shader_assemble_result result)
{
    return shader::DescribeAssembleResult(static_cast<shader::AssembleResult>(result));
}

extern "C" xodk_shader_vertex_program *xodk_shader_vertex_program_create(void)
{
    return new (std::nothrow) xodk_shader_vertex_program;
}

extern "C" void xodk_shader_vertex_program_destroy(xodk_shader_vertex_program *program)
{
    delete program;
}

extern "C" xodk_shader_assemble_result xodk_shader_vertex_program_assemble(xodk_shader_vertex_program *program, const char *text,
                                                                           const xodk_shader_vertex_program_options *options)
{
    shader::VertexProgramOptions chosen;
    if (options != nullptr)
        chosen = shader::VertexProgramOptions{options->viewport_transform, options->pair_instructions};
    return static_cast<xodk_shader_assemble_result>(program->program.Assemble(text, chosen));
}

extern "C" const char *xodk_shader_vertex_program_message(const xodk_shader_vertex_program *program)
{
    return program->program.GetDiagnostic().message;
}

extern "C" uint32_t xodk_shader_vertex_program_error_line(const xodk_shader_vertex_program *program)
{
    return program->program.GetDiagnostic().line;
}

extern "C" uint32_t xodk_shader_vertex_program_error_column(const xodk_shader_vertex_program *program)
{
    return program->program.GetDiagnostic().column;
}

extern "C" uint32_t xodk_shader_vertex_program_slot_count(const xodk_shader_vertex_program *program)
{
    return program->program.GetSlotCount();
}

extern "C" bool xodk_shader_vertex_program_find_constant(const xodk_shader_vertex_program *program, const char *name, int *register_number)
{
    std::optional<int> found = program->program.FindConstant(name);
    if (found)
        *register_number = *found;
    return found.has_value();
}

extern "C" bool xodk_shader_vertex_program_load(xodk_shader_vertex_program *program, uint32_t address)
{
    return program->program.Load(address);
}

extern "C" void xodk_shader_vertex_program_bind(const xodk_shader_vertex_program *program)
{
    program->program.Bind();
}

extern "C" bool xodk_shader_vertex_program_set_constant(const xodk_shader_vertex_program *program, const char *name, const float *vectors, uint32_t count)
{
    return program->program.SetConstant(name, vectors, count);
}

extern "C" bool xodk_shader_vertex_program_set_constant_matrix(const xodk_shader_vertex_program *program, const char *name, const float matrix[16])
{
    return program->program.SetConstantMatrix(name, matrix);
}

extern "C" void xodk_shader_set_constants(int register_number, const float *vectors, uint32_t count)
{
    shader::SetConstants(register_number, vectors, count);
}

extern "C" void xodk_shader_set_constant_matrix(int register_number, const float matrix[16])
{
    shader::SetConstantMatrix(register_number, matrix);
}

extern "C" void xodk_shader_use_fixed_function(void)
{
    shader::UseFixedFunction();
}

extern "C" xodk_shader_pixel_setup *xodk_shader_pixel_setup_create(void)
{
    return new (std::nothrow) xodk_shader_pixel_setup;
}

extern "C" void xodk_shader_pixel_setup_destroy(xodk_shader_pixel_setup *setup)
{
    delete setup;
}

extern "C" xodk_shader_assemble_result xodk_shader_pixel_setup_assemble(xodk_shader_pixel_setup *setup, const char *text, const uint8_t *texture_kinds)
{
    shader::PixelSetupOptions options;
    for (size_t stage = 0; texture_kinds != nullptr && stage < shader::TEXTURE_SHADER_STAGES; stage++)
        options.textures[stage] = static_cast<shader::TextureKind>(texture_kinds[stage]);
    return static_cast<xodk_shader_assemble_result>(setup->setup.Assemble(text, options));
}

extern "C" const char *xodk_shader_pixel_setup_message(const xodk_shader_pixel_setup *setup)
{
    return setup->setup.GetDiagnostic().message;
}

extern "C" bool xodk_shader_pixel_setup_set_constant(xodk_shader_pixel_setup *setup, int register_number, const float rgba[4])
{
    return setup->setup.SetConstant(register_number, rgba);
}

extern "C" bool xodk_shader_pixel_setup_set_bump_environment(xodk_shader_pixel_setup *setup, uint32_t stage, const float matrix[4], float scale, float offset)
{
    if (stage < 1 || stage >= shader::TEXTURE_SHADER_STAGES)
        return false;
    shader::TextureStage &texture = setup->setup.textureStages[stage];
    std::memcpy(texture.bumpMatrix, matrix, sizeof(texture.bumpMatrix));
    texture.bumpScale = scale;
    texture.bumpOffset = offset;
    return true;
}

extern "C" void xodk_shader_pixel_setup_bind(const xodk_shader_pixel_setup *setup)
{
    setup->setup.Bind();
}

// --- The canvas

static_assert(sizeof(xodk_canvas_vertex) == sizeof(canvas::Vertex));
static_assert(sizeof(xodk_canvas_rect) == sizeof(canvas::Rect));
static_assert(sizeof(xodk_canvas_clip_rect) == sizeof(canvas::ClipRect));
static_assert(sizeof(xodk_canvas_colour) == sizeof(canvas::Colour));
static_assert(sizeof(xodk_canvas_open_settings) == sizeof(canvas::OpenSettings));
static_assert(XODK_CANVAS_PREFERRED_OUTPUT_MODES == canvas::PREFERRED_OUTPUT_MODES);
static_assert(XODK_CANVAS_OUTPUT_MODE_480I == static_cast<int>(canvas::OutputMode::MODE_480I));
static_assert(XODK_CANVAS_BLEND_ADD == static_cast<int>(canvas::Blend::ADD));
static_assert(XODK_CANVAS_FILTER_PIXEL_ART == static_cast<int>(canvas::Filter::PIXEL_ART));
static_assert(XODK_CANVAS_FONT_MODERN_DOS_8X16 == static_cast<int>(canvas::Font::MODERN_DOS_8X16));

namespace {

canvas::Colour CanvasColour(xodk_canvas_colour colour)
{
    return canvas::Colour{colour.r, colour.g, colour.b, colour.a};
}

}  // namespace

extern "C" bool xodk_canvas_open(void)
{
    return canvas::Open();
}

extern "C" bool xodk_canvas_open_with_settings(const xodk_canvas_open_settings *settings)
{
    return canvas::Open(*reinterpret_cast<const canvas::OpenSettings *>(settings));
}

extern "C" bool xodk_canvas_open_overlay(void)
{
    return canvas::OpenOverlay();
}

extern "C" bool xodk_canvas_is_overlay(void)
{
    return canvas::IsOverlay();
}

extern "C" void xodk_canvas_close(void)
{
    canvas::Close();
}

extern "C" int xodk_canvas_get_output_width(void)
{
    return canvas::GetOutputWidth();
}

extern "C" int xodk_canvas_get_output_height(void)
{
    return canvas::GetOutputHeight();
}

extern "C" void xodk_canvas_set_logical_size(int width, int height)
{
    canvas::SetLogicalSize(width, height);
}

extern "C" float xodk_canvas_get_logical_width(void)
{
    return canvas::GetLogicalWidth();
}

extern "C" float xodk_canvas_get_logical_height(void)
{
    return canvas::GetLogicalHeight();
}

extern "C" bool xodk_canvas_set_output_insets(int left, int top, int right, int bottom)
{
    return canvas::SetOutputInsets(left, top, right, bottom);
}

extern "C" xodk_canvas_output_insets xodk_canvas_get_output_insets(void)
{
    canvas::OutputInsets insets = canvas::GetOutputInsets();
    return xodk_canvas_output_insets{insets.left, insets.top, insets.right, insets.bottom};
}

extern "C" void xodk_canvas_set_scale(float scale)
{
    canvas::SetScale(scale);
}

extern "C" void xodk_canvas_set_clip(const xodk_canvas_clip_rect *clip)
{
    canvas::SetClip(reinterpret_cast<const canvas::ClipRect *>(clip));
}

extern "C" bool xodk_canvas_get_clip(xodk_canvas_clip_rect *clip)
{
    return canvas::GetClip(reinterpret_cast<canvas::ClipRect *>(clip));
}

extern "C" void xodk_canvas_draw_geometry(const xodk_canvas_texture *texture, const xodk_canvas_vertex *vertices, int vertex_count, const int *indexes,
                                          int index_count, xodk_canvas_blend blend)
{
    canvas::DrawGeometry(reinterpret_cast<const canvas::Texture *>(texture), reinterpret_cast<const canvas::Vertex *>(vertices), vertex_count, indexes,
                         index_count, static_cast<canvas::Blend>(blend));
}

extern "C" void xodk_canvas_fill_rects(const xodk_canvas_rect *rects, int count, xodk_canvas_colour colour, xodk_canvas_blend blend)
{
    canvas::FillRects(reinterpret_cast<const canvas::Rect *>(rects), count, CanvasColour(colour), static_cast<canvas::Blend>(blend));
}

extern "C" void xodk_canvas_fill_rects_snapped(const xodk_canvas_rect *rects, int count, xodk_canvas_colour colour, xodk_canvas_blend blend)
{
    canvas::FillRectsSnapped(reinterpret_cast<const canvas::Rect *>(rects), count, CanvasColour(colour), static_cast<canvas::Blend>(blend));
}

extern "C" void xodk_canvas_get_pixels_per_logical_unit(float *x, float *y)
{
    canvas::Point pixels = canvas::GetPixelsPerLogicalUnit();
    *x = pixels.x;
    *y = pixels.y;
}

extern "C" void xodk_canvas_draw_line(float x1, float y1, float x2, float y2, xodk_canvas_colour colour, xodk_canvas_blend blend)
{
    canvas::DrawLine(x1, y1, x2, y2, CanvasColour(colour), static_cast<canvas::Blend>(blend));
}

extern "C" xodk_canvas_texture *xodk_canvas_create_texture(int width, int height, const uint32_t *pixels, xodk_canvas_filter filter)
{
    return reinterpret_cast<xodk_canvas_texture *>(canvas::CreateTexture(width, height, pixels, static_cast<canvas::Filter>(filter)));
}

extern "C" bool xodk_canvas_update_texture(xodk_canvas_texture *texture, const uint32_t *pixels)
{
    return canvas::UpdateTexture(reinterpret_cast<canvas::Texture *>(texture), pixels);
}

extern "C" bool xodk_canvas_update_texture_area(xodk_canvas_texture *texture, int x, int y, int width, int height, const uint32_t *pixels)
{
    return canvas::UpdateTextureArea(reinterpret_cast<canvas::Texture *>(texture), x, y, width, height, pixels);
}

extern "C" xodk_canvas_texture *xodk_canvas_create_compressed_texture(const xodk_compressed_image *image)
{
    image::CompressedImageView view{image->width,      image->height,      static_cast<image::CompressedFormat>(image->format), image->premultiplied_alpha,
                                    image->face_count, image->level_count, image->blocks,                                       image->bytes};
    return reinterpret_cast<xodk_canvas_texture *>(canvas::MakeCompressedTexture(view));
}

extern "C" bool xodk_canvas_set_texture_repeat(xodk_canvas_texture *texture, bool repeat)
{
    return canvas::SetTextureWrap(reinterpret_cast<canvas::Texture *>(texture), repeat ? canvas::Wrap::REPEAT : canvas::Wrap::CLAMP);
}

extern "C" void xodk_canvas_destroy_texture(xodk_canvas_texture *texture)
{
    canvas::DestroyTexture(reinterpret_cast<canvas::Texture *>(texture));
}

extern "C" void xodk_canvas_draw_texture_region(const xodk_canvas_texture *texture, const xodk_canvas_rect *source, const xodk_canvas_rect *destination,
                                                xodk_canvas_colour colour, xodk_canvas_blend blend)
{
    canvas::DrawTextureRegion(reinterpret_cast<const canvas::Texture *>(texture), *reinterpret_cast<const canvas::Rect *>(source),
                              *reinterpret_cast<const canvas::Rect *>(destination), CanvasColour(colour), static_cast<canvas::Blend>(blend));
}

extern "C" int xodk_canvas_get_texture_width(const xodk_canvas_texture *texture)
{
    return canvas::GetTextureWidth(reinterpret_cast<const canvas::Texture *>(texture));
}

extern "C" int xodk_canvas_get_texture_height(const xodk_canvas_texture *texture)
{
    return canvas::GetTextureHeight(reinterpret_cast<const canvas::Texture *>(texture));
}

extern "C" void xodk_canvas_draw_texture(const xodk_canvas_texture *texture, const xodk_canvas_rect *destination, xodk_canvas_colour colour,
                                         xodk_canvas_blend blend)
{
    canvas::DrawTexture(reinterpret_cast<const canvas::Texture *>(texture), *reinterpret_cast<const canvas::Rect *>(destination), CanvasColour(colour),
                        static_cast<canvas::Blend>(blend));
}

extern "C" float xodk_canvas_get_font_height(xodk_canvas_font font)
{
    return canvas::GetFontHeight(static_cast<canvas::Font>(font));
}

extern "C" float xodk_canvas_measure_text(const char *text, xodk_canvas_font font)
{
    return canvas::MeasureText(text, static_cast<canvas::Font>(font));
}

extern "C" bool xodk_canvas_load_font(const void *data, size_t bytes, float height, xodk_canvas_font *font)
{
    std::optional<canvas::Font> loaded = canvas::LoadFont(data, bytes, height);
    if (loaded)
        *font = static_cast<xodk_canvas_font>(*loaded);
    return loaded.has_value();
}

extern "C" bool xodk_canvas_load_font_file(const char *path, float height, xodk_canvas_font *font)
{
    std::optional<canvas::Font> loaded = canvas::LoadFontFile(path, height);
    if (loaded)
        *font = static_cast<xodk_canvas_font>(*loaded);
    return loaded.has_value();
}

static_assert(sizeof(xodk_canvas_bitmap_glyph) == sizeof(canvas::BitmapGlyph));

extern "C" bool xodk_canvas_load_bitmap_font(const xodk_canvas_bitmap_font *bitmap, float height, xodk_canvas_font *font)
{
    canvas::BitmapFont description{
        .pixels = bitmap->pixels,
        .width = bitmap->width,
        .height = bitmap->height,
        .glyphs = reinterpret_cast<const canvas::BitmapGlyph *>(bitmap->glyphs),
        .glyphCount = bitmap->glyph_count,
        .firstCharacter = bitmap->first_character,
        .glyphHeight = bitmap->glyph_height,
        .gap = bitmap->gap,
        .spaceWidth = bitmap->space_width,
    };
    std::optional<canvas::Font> loaded;
    if (const xodk_compressed_image *picture = bitmap->compressed_picture) {
        image::CompressedImageView view{picture->width,      picture->height,      static_cast<image::CompressedFormat>(picture->format),
                                        picture->premultiplied_alpha, picture->face_count, picture->level_count, picture->blocks, picture->bytes};
        loaded = canvas::AddBitmapFont(canvas::MakeCompressedTexture(view), static_cast<int>(view.width), static_cast<int>(view.height), description, height);
    } else {
        loaded = canvas::LoadBitmapFont(description, height);
    }
    if (loaded)
        *font = static_cast<xodk_canvas_font>(*loaded);
    return loaded.has_value();
}

extern "C" bool xodk_canvas_set_fallback_font_file(xodk_canvas_font font, const char *path, int glyph_capacity)
{
    return canvas::SetFallbackFontFile(static_cast<canvas::Font>(font), path, glyph_capacity);
}

extern "C" void xodk_canvas_prepare_glyphs(xodk_canvas_font font, const char *text)
{
    canvas::PrepareGlyphs(static_cast<canvas::Font>(font), text);
}

extern "C" bool xodk_canvas_set_letter_spacing(xodk_canvas_font font, float units)
{
    return canvas::SetLetterSpacing(static_cast<canvas::Font>(font), units);
}

extern "C" float xodk_canvas_get_letter_spacing(xodk_canvas_font font)
{
    return canvas::GetLetterSpacing(static_cast<canvas::Font>(font));
}

extern "C" void xodk_canvas_unload_font(xodk_canvas_font font)
{
    canvas::UnloadFont(static_cast<canvas::Font>(font));
}

extern "C" void xodk_canvas_draw_text(float x, float y, xodk_canvas_colour colour, const char *text, xodk_canvas_font font)
{
    canvas::DrawText(x, y, CanvasColour(colour), text, static_cast<canvas::Font>(font));
}

extern "C" xodk_canvas_frame_statistics xodk_canvas_get_frame_statistics(void)
{
    canvas::FrameStatistics statistics = canvas::GetFrameStatistics();
    return xodk_canvas_frame_statistics{statistics.draws, statistics.vertices};
}

extern "C" void xodk_canvas_set_offset(float x, float y)
{
    canvas::SetOffset(x, y);
}

extern "C" void xodk_canvas_get_offset(float *x, float *y)
{
    canvas::Point offset = canvas::GetOffset();
    *x = offset.x;
    *y = offset.y;
}

extern "C" bool xodk_canvas_read_frame(uint32_t *pixels, int width, int height)
{
    return canvas::ReadFrame(pixels, width, height);
}

extern "C" void xodk_canvas_present(void)
{
    canvas::Present();
}
