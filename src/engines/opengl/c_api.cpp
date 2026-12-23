// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of OpenGL contexts (<xodk/graphics/gl.h>): each function is one call into its C++ twin
// (docs/cpp_style.md §8). The C structures carry the C++ ones' layouts, checked here.

#include "engines/opengl/texture/textures.h"

#include <cstdarg>
#include <cstddef>
#include <xodk/graphics/gl.h>
#include <xodk/graphics/gl.hpp>
#include <xodk/graphics/gl/frame_statistics.h>
#include <xodk/graphics/gl/frame_statistics.hpp>
#include <xodk/graphics/gl/text.h>
#include <xodk/graphics/gl/text.hpp>
#include <xodk/graphics/gl/transitions.h>
#include <xodk/graphics/gl/transitions.hpp>

using namespace xodk::graphics;

static_assert(sizeof(xodk_gl_context_attributes) == sizeof(gl::ContextAttributes));
static_assert(offsetof(xodk_gl_context_attributes, depth_bits) == offsetof(gl::ContextAttributes, depthBits));
static_assert(offsetof(xodk_gl_context_attributes, framebuffer_count) == offsetof(gl::ContextAttributes, framebufferCount));
static_assert(offsetof(xodk_gl_context_attributes, samples) == offsetof(gl::ContextAttributes, samples));
static_assert(offsetof(xodk_gl_context_attributes, staging_bytes) == offsetof(gl::ContextAttributes, stagingBytes));
static_assert(XODK_GL_CONTEXT_OUT_OF_MEMORY == static_cast<int>(gl::ContextResult::OUT_OF_MEMORY));
static_assert(sizeof(xodk_gl_text_style) == sizeof(gl::TextStyle) && offsetof(xodk_gl_text_style, shadow_color) == offsetof(gl::TextStyle, shadowColor));
static_assert(offsetof(xodk_gl_text_style, outline_color) == offsetof(gl::TextStyle, outlineColor));
static_assert(sizeof(xodk_gl_text_size) == sizeof(gl::TextSize));
static_assert(XODK_GL_TRANSITION_EFFECT_COUNT == gl::TRANSITION_EFFECT_COUNT);
static_assert(XODK_GL_TRANSITION_FLIP == static_cast<int>(gl::TransitionEffect::FLIP));
static_assert(XODK_GL_TRANSITION_MELT == static_cast<int>(gl::TransitionEffect::MELT));
static_assert(XODK_GL_TRANSITION_EXPLODE_TO_PIXELS_AND_REASSEMBLE == static_cast<int>(gl::TransitionEffect::EXPLODE_TO_PIXELS_AND_REASSEMBLE));
static_assert(sizeof(xodk_video_previous_title_frame) == sizeof(video::PreviousTitleFrame));
static_assert(XODK_GL_TEXT_GLYPH_PIXELS == gl::TEXT_GLYPH_PIXELS && XODK_GL_TEXT_LINE_PIXELS == gl::TEXT_LINE_PIXELS);
static_assert(sizeof(xodk_gl_frame_statistics_settings) == sizeof(gl::FrameStatisticsSettings));
static_assert(offsetof(xodk_gl_frame_statistics_settings, file) == offsetof(gl::FrameStatisticsSettings, file));
static_assert(offsetof(xodk_gl_frame_statistics_settings, measure_gpu) == offsetof(gl::FrameStatisticsSettings, measureGpu));
static_assert(sizeof(xodk_gl_frame_report) == sizeof(gl::FrameReport));
static_assert(offsetof(xodk_gl_frame_report, gpu_frames) == offsetof(gl::FrameReport, gpuFrames));
static_assert(offsetof(xodk_gl_frame_report, staging_wait_milliseconds) == offsetof(gl::FrameReport, stagingWaitMilliseconds));
static_assert(offsetof(xodk_gl_frame_report, free_memory_bytes) == offsetof(gl::FrameReport, freeMemoryBytes));
static_assert(offsetof(xodk_gl_frame_statistics_settings, slow_frame_milliseconds) == offsetof(gl::FrameStatisticsSettings, slowFrameMilliseconds));
static_assert(offsetof(xodk_gl_frame_report, gpu_heap_reserved_bytes) == offsetof(gl::FrameReport, gpuHeapReservedBytes));
static_assert(offsetof(xodk_gl_frame_report, passes) == offsetof(gl::FrameReport, passes));
static_assert(sizeof(xodk_gl_pass_report) == sizeof(gl::PassReport) && XODK_GL_MAX_FRAME_PASSES == gl::MAX_FRAME_PASSES &&
              XODK_GL_MAX_PASS_CALLS == gl::MAX_PASS_CALLS);

namespace {

gl::ContextAttributes ToAttributes(const xodk_gl_context_attributes &attributes)
{
    return gl::ContextAttributes{attributes.red_bits,   attributes.green_bits,   attributes.blue_bits,        attributes.alpha_bits,
                                 attributes.depth_bits, attributes.stencil_bits, attributes.framebuffer_count, attributes.samples,
                                 attributes.staging_bytes};
}

xodk_gl_context_attributes FromAttributes(const gl::ContextAttributes &attributes)
{
    return xodk_gl_context_attributes{attributes.redBits,   attributes.greenBits,   attributes.blueBits,        attributes.alphaBits,
                                      attributes.depthBits, attributes.stencilBits, attributes.framebufferCount, attributes.samples,
                                      attributes.stagingBytes};
}

}  // namespace

extern "C" xodk_gl_context_attributes xodk_gl_default_context_attributes(void)
{
    return FromAttributes(gl::ContextAttributes{});
}

extern "C" const char *xodk_gl_describe_context_result(xodk_gl_context_result result)
{
    return gl::DescribeContextResult(static_cast<gl::ContextResult>(result));
}

extern "C" xodk_gl_context *xodk_gl_create_context(const xodk_gl_context_attributes *attributes, xodk_gl_context_result *result)
{
    gl::ContextResult outcome = gl::ContextResult::SUCCESS;
    gl::Context *context = gl::CreateContext(attributes != nullptr ? ToAttributes(*attributes) : gl::ContextAttributes{}, &outcome);
    if (result != nullptr)
        *result = static_cast<xodk_gl_context_result>(outcome);
    return reinterpret_cast<xodk_gl_context *>(context);
}

extern "C" void xodk_gl_destroy_context(xodk_gl_context *context)
{
    gl::DestroyContext(reinterpret_cast<gl::Context *>(context));
}

extern "C" bool xodk_gl_make_current(xodk_gl_context *context)
{
    return gl::MakeCurrent(reinterpret_cast<gl::Context *>(context));
}

extern "C" xodk_gl_context *xodk_gl_get_current_context(void)
{
    return reinterpret_cast<xodk_gl_context *>(gl::GetCurrentContext());
}

extern "C" xodk_gl_context_attributes xodk_gl_get_attributes(const xodk_gl_context *context)
{
    return FromAttributes(gl::GetAttributes(reinterpret_cast<const gl::Context *>(context)));
}

extern "C" void xodk_gl_swap_buffers(void)
{
    gl::SwapBuffers();
}

extern "C" bool xodk_gl_set_swap_interval(int interval)
{
    return gl::SetSwapInterval(interval);
}

extern "C" int xodk_gl_get_swap_interval(void)
{
    return gl::GetSwapInterval();
}

extern "C" bool xodk_gl_set_depth_culling_enabled(bool enabled)
{
    return gl::SetDepthCullingEnabled(enabled);
}

extern "C" bool xodk_gl_set_what_if(uint32_t mask, uint32_t site)
{
    return gl::SetWhatIf(mask, site);
}

extern "C" uint32_t xodk_gl_get_what_if(void)
{
    return gl::GetWhatIf();
}

extern "C" bool xodk_gl_set_vertex_cache_size(uint32_t entries)
{
    return gl::SetVertexCacheSize(entries);
}

extern "C" uint32_t xodk_gl_get_vertex_cache_size(void)
{
    return gl::GetVertexCacheSize();
}

extern "C" bool xodk_gl_upload_compressed_image(const xodk_compressed_image *image)
{
    return gl::UploadCompressedImage(image::CompressedImageView{image->width, image->height, static_cast<image::CompressedFormat>(image->format),
                                                                image->premultiplied_alpha, image->face_count, image->level_count, image->blocks,
                                                                image->bytes});
}

extern "C" bool xodk_gl_use_back_buffer_as_texture(void)
{
    return gl::UseBackBufferAsTexture();
}

extern "C" uint64_t xodk_gl_get_draw_count(void)
{
    return gl::GetDrawCount();
}

extern "C" xodk_gl_staging_statistics xodk_gl_get_staging_statistics(void)
{
    gl::StagingStatistics statistics = gl::GetStagingStatistics();
    return xodk_gl_staging_statistics{statistics.waits, statistics.waitCycles};
}

extern "C" xodk_gl_procedure xodk_gl_get_proc_address(const char *name)
{
    return gl::GetProcAddress(name);
}

// --- Text

namespace {

gl::TextStyle StyleOf(const xodk_gl_text_style *style)
{
    return style != nullptr ? *reinterpret_cast<const gl::TextStyle *>(style) : gl::TextStyle{};
}

}  // namespace

extern "C" xodk_gl_text_style xodk_gl_default_text_style(void)
{
    const gl::TextStyle style;
    return xodk_gl_text_style{style.scale, style.color, style.shadowColor, style.outlineColor};
}

extern "C" xodk_gl_text_font *xodk_gl_create_text_font(void)
{
    return reinterpret_cast<xodk_gl_text_font *>(gl::CreateTextFont());
}

extern "C" void xodk_gl_destroy_text_font(xodk_gl_text_font *font)
{
    gl::DestroyTextFont(reinterpret_cast<gl::TextFont *>(font));
}

extern "C" void xodk_gl_draw_string(xodk_gl_text_font *font, float x, float y, const char *text, const xodk_gl_text_style *style)
{
    gl::DrawString(reinterpret_cast<gl::TextFont *>(font), x, y, text, StyleOf(style));
}

extern "C" void xodk_gl_print_string(xodk_gl_text_font *font, float x, float y, const xodk_gl_text_style *style, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    gl::PrintStringArguments(reinterpret_cast<gl::TextFont *>(font), x, y, StyleOf(style), format, arguments);
    va_end(arguments);
}

extern "C" void xodk_gl_print_string_arguments(xodk_gl_text_font *font, float x, float y, const xodk_gl_text_style *style, const char *format,
                                               va_list arguments)
{
    gl::PrintStringArguments(reinterpret_cast<gl::TextFont *>(font), x, y, StyleOf(style), format, arguments);
}

extern "C" xodk_gl_text_size xodk_gl_measure_string(const char *text, float scale)
{
    gl::TextSize size = gl::MeasureString(text, scale);
    return xodk_gl_text_size{size.width, size.height};
}

// --- Frame statistics

extern "C" xodk_gl_frame_statistics_settings xodk_gl_default_frame_statistics_settings(void)
{
    const gl::FrameStatisticsSettings settings;
    return xodk_gl_frame_statistics_settings{settings.reportSeconds, settings.printToDebugOutput, settings.file, settings.name, settings.measureGpu,
                                             settings.slowFrameMilliseconds};
}

extern "C" xodk_gl_frame_statistics *xodk_gl_create_frame_statistics(const xodk_gl_frame_statistics_settings *settings)
{
    const gl::FrameStatisticsSettings defaults;
    const gl::FrameStatisticsSettings &chosen = settings != nullptr ? *reinterpret_cast<const gl::FrameStatisticsSettings *>(settings) : defaults;
    return reinterpret_cast<xodk_gl_frame_statistics *>(gl::CreateFrameStatistics(chosen));
}

extern "C" void xodk_gl_destroy_frame_statistics(xodk_gl_frame_statistics *statistics)
{
    gl::DestroyFrameStatistics(reinterpret_cast<gl::FrameStatistics *>(statistics));
}

extern "C" void xodk_gl_begin_frame(xodk_gl_frame_statistics *statistics)
{
    gl::BeginFrame(reinterpret_cast<gl::FrameStatistics *>(statistics));
}

extern "C" void xodk_gl_begin_pass(xodk_gl_frame_statistics *statistics, const char *name)
{
    gl::BeginPass(reinterpret_cast<gl::FrameStatistics *>(statistics), name);
}

extern "C" void xodk_gl_end_pass(xodk_gl_frame_statistics *statistics)
{
    gl::EndPass(reinterpret_cast<gl::FrameStatistics *>(statistics));
}

extern "C" bool xodk_gl_end_frame(xodk_gl_frame_statistics *statistics)
{
    return gl::EndFrame(reinterpret_cast<gl::FrameStatistics *>(statistics));
}

extern "C" xodk_gl_frame_report xodk_gl_get_last_frame_report(const xodk_gl_frame_statistics *statistics)
{
    gl::FrameReport report = gl::GetLastFrameReport(reinterpret_cast<const gl::FrameStatistics *>(statistics));
    return *reinterpret_cast<const xodk_gl_frame_report *>(&report);
}

extern "C" size_t xodk_gl_format_frame_report(const xodk_gl_frame_report *report, const char *name, char *text, size_t size)
{
    return gl::FormatFrameReport(*reinterpret_cast<const gl::FrameReport *>(report), name, text, size);
}

extern "C" const char *xodk_gl_describe_transition_effect(xodk_gl_transition_effect effect)
{
    return gl::DescribeTransitionEffect(static_cast<gl::TransitionEffect>(effect));
}

extern "C" xodk_gl_transition *xodk_gl_create_transition(void)
{
    return reinterpret_cast<xodk_gl_transition *>(gl::CreateTransition());
}

extern "C" void xodk_gl_begin_old_screen(xodk_gl_transition *transition)
{
    gl::BeginOldScreen(reinterpret_cast<gl::Transition *>(transition));
}

extern "C" void xodk_gl_begin_new_screen(xodk_gl_transition *transition)
{
    gl::BeginNewScreen(reinterpret_cast<gl::Transition *>(transition));
}

extern "C" void xodk_gl_end_screen(xodk_gl_transition *transition)
{
    gl::EndScreen(reinterpret_cast<gl::Transition *>(transition));
}

extern "C" bool xodk_gl_set_previous_title_screen(xodk_gl_transition *transition, const xodk_video_previous_title_frame *frame)
{
    return gl::SetPreviousTitleScreen(reinterpret_cast<gl::Transition *>(transition), *reinterpret_cast<const video::PreviousTitleFrame *>(frame));
}

extern "C" void xodk_gl_destroy_transition(xodk_gl_transition *transition)
{
    gl::DestroyTransition(reinterpret_cast<gl::Transition *>(transition));
}

extern "C" void xodk_gl_draw_transition(xodk_gl_transition *transition, xodk_gl_transition_effect effect, float progress)
{
    gl::DrawTransition(reinterpret_cast<gl::Transition *>(transition), static_cast<gl::TransitionEffect>(effect), progress);
}
