// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The profiler's frame capture (frame_capture.h).

#include "engines/opengl/statistics/frame_capture.h"

#include "engines/opengl/state/state.h"
#include "engines/opengl/statistics/profile_pipeline.h"
#include "engines/opengl/sync/sync.h"
#include <xodk/graphics/gpu.hpp>
#include <algorithm>
#include <memory>
#include <xodk/profile/profile.hpp>

namespace xodk::graphics::gl {

namespace {

// The slot of the profiler's report number index: the frame's first report is 0, the report after draw n is n + 1.
uint32_t CaptureSlot(uint32_t index)
{
    return gpu::REPORT_SLOTS + index;
}

// A report into the profiler's slot index once the draws before it are done. The report object set again makes xemu
// write it (gpu.hpp); the NV2A takes it as it is.
void WriteCaptureReport(uint32_t index)
{
    uint32_t slot = CaptureSlot(index);
    gpu::ClearReport(slot);
    gpu::PushBuffer push = gpu::Reserve(4);
    push.Method(NV097_GET_REPORT, (NV097_GET_REPORT_TYPE_ZPASS_PIXEL_CNT << 24) | gpu::ReportOffset(slot))
        .Method(NV097_SET_CONTEXT_DMA_REPORT, gpu::REPORT_HANDLE);
    gpu::EndPush(push);
}

// Reads a captured frame's reports, once arrived: each draw's GPU time since the report before and its pixels.
void RecordReports(FrameCapture &capture)
{
    uint64_t before = gpu::ReadReportTime(CaptureSlot(0));
    for (uint32_t draw = 0; draw < capture.reports; draw++) {
        uint32_t slot = CaptureSlot(draw + 1);
        uint64_t after = gpu::ReadReportTime(slot);
        auto nanoseconds = static_cast<uint32_t>(after > before ? std::min<uint64_t>(after - before, 0xFFFFFFFFu) : 0);
        profile::RecordDrawGpu(capture.drawEvents[draw], nanoseconds, gpu::ReadReport(slot));
        before = after;
    }
    capture.reports = 0;
    capture.collecting = false;
}

}  // namespace

void BeginCapturedDraw(Context &context)
{
    FrameCapture &capture = context.frameCapture;
    capture.drawMeasured = false;
    if (!profile::CapturesFrame())
        return;
    if (!capture.capturedFrameSeen)
        ResetVertexCacheModel(context);
    capture.capturedFrameSeen = true;
    // One report slot a draw after the frame's first; a frame of more draws leaves the rest unmeasured. Count the
    // draws left out by cause, in the order the causes are tested.
    if (capture.collecting) {
        capture.unmeasuredCollecting++;
        return;
    }
    if (PixelQueryActive(context)) {
        capture.unmeasuredQuery++;
        return;
    }
    if (capture.reports >= profile::CapturedFrameDrawLimit() || capture.reports + 2 > gpu::PROFILE_REPORT_SLOTS) {
        capture.unmeasuredSlots++;
        return;
    }
    if (capture.reports == 0) {
        if (!capture.drawEvents)
            capture.drawEvents = std::make_unique<uint32_t[]>(gpu::PROFILE_REPORT_SLOTS);
        profile::Count("screen pixels", static_cast<int64_t>(context.surface.width) * context.surface.height);
        WriteCaptureReport(0);
    }
    gpu::PushBuffer push = gpu::Reserve(4);
    push.Method(NV097_CLEAR_REPORT_VALUE, NV097_CLEAR_REPORT_VALUE_TYPE_ZPASS_PIXEL_CNT).Method(NV097_SET_ZPASS_PIXEL_COUNT_ENABLE, 1);
    gpu::EndPush(push);
    capture.drawMeasured = true;
}

void EndCapturedDraw(Context &context, uint32_t drawEvent)
{
    FrameCapture &capture = context.frameCapture;
    if (!capture.drawMeasured)
        return;
    capture.drawMeasured = false;
    // The count stops with the draw (an occlusion query of the title's begins from its own clear).
    gpu::PushBuffer push = gpu::Reserve(2);
    push.Method(NV097_SET_ZPASS_PIXEL_COUNT_ENABLE, 0);
    gpu::EndPush(push);
    if (drawEvent == profile::NO_EVENT)
        return;
    capture.drawEvents[capture.reports] = drawEvent;
    capture.reports++;
    WriteCaptureReport(capture.reports);
}

void FinishCapturedFrame(Context &context)
{
    FrameCapture &capture = context.frameCapture;
    if (capture.capturedFrameSeen && !profile::CapturesFrame()) {
        // The captured frame ended at the EndFrame before this swap: write its unmeasured draw counts, one counter a
        // cause, for the report and view.
        profile::Count("captured frame unmeasured: query", capture.unmeasuredQuery);
        profile::Count("captured frame unmeasured: slots", capture.unmeasuredSlots);
        profile::Count("captured frame unmeasured: collecting", capture.unmeasuredCollecting);
        capture.unmeasuredQuery = capture.unmeasuredSlots = capture.unmeasuredCollecting = 0;
        capture.capturedFrameSeen = false;
    }
    if (capture.collecting && gpu::HasPassed(capture.fence) && gpu::IsReportWritten(CaptureSlot(capture.reports)))
        RecordReports(capture);
    if (!capture.collecting && capture.reports > 0 && !profile::CapturesFrame()) {
        capture.fence = gpu::InsertFence();
        capture.collecting = true;
    }
}

}  // namespace xodk::graphics::gl
