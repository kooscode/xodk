# Profiler findings for coding agents

Generated from the profiler's rules table (`PROFILE_FINDING_RULES` in `bin/xodk`); do not edit by
hand. Each entry gives what it means, how to confirm it, fixes in order of effort, the metric that must move,
the guide section and the sample. Capture quality findings print before performance findings; a finding never
fires on xemu timings. Work through the loop in `optimize.md`.

## Capture quality

### ring_overflowed

- **Means:** The event ring overwrote events before the capture fetched them.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for hitch`.
- **Fixes, cheapest first:** Capture with --for hitch/--stream or raise --ring-bytes.
- **Metric that must move:** overwritten, captureQuality.trust or gaps.
- **Thresholds:** `minLost` 1.
- **Learn and try:** [guide](../docs/profiler.md#file-io-and-hitches), [sample](../samples/perf_profiler/file_stalls/README.md).

### events_out_of_time

- **Means:** The title's events and the debugger's CPU samples or thread switches come from different times, so their lanes do not line up.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for quick`.
- **Fixes, cheapest first:** Take the capture again. A title short of memory may have no room for a draws capture's 16 MB ring: free memory in the title or pass --ring-bytes.
- **Metric that must move:** overwritten, captureQuality.trust or gaps.
- **Thresholds:** `minApartMs` 100.
- **Learn and try:** [guide](../docs/profiler/reference/messages.md).

### stacks_truncated

- **Means:** A significant share of CPU stacks stopped before reaching the outermost function.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for cpu --sample-depth 64`.
- **Fixes, cheapest first:** Raise --sample-depth or --sample-scan.
- **Metric that must move:** overwritten, captureQuality.trust or gaps.
- **Thresholds:** `minCutShare` 0.05.
- **Learn and try:** [guide](../docs/profiler.md#cpu-sampling), [sample](../samples/perf_profiler/cache_misses/README.md).

### timings_from_xemu

- **Means:** The capture comes from xemu, so timings describe the host PC and only counts, bytes, pixels and static facts are valid.
- **Severity, confidence:** info, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Take timing captures on a console.
- **Metric that must move:** overwritten, captureQuality.trust or gaps.
- **Learn and try:** [guide](../docs/profiler.md#how-you-use-it).

### symbols_mismatch

- **Means:** CPU stacks were recorded but could not be named because symbols do not match the running build.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Use the main.exe from the running build.
- **Metric that must move:** overwritten, captureQuality.trust or gaps.
- **Learn and try:** [guide](../docs/profiler/reference/messages.md).

### feature_missing

- **Means:** Some optional data could not be recorded because the console debugger or kernel lacks the feature.
- **Severity, confidence:** info, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Use a current OXOS debugger; xodk doctor shows what this console supports.
- **Metric that must move:** overwritten, captureQuality.trust or gaps.
- **Learn and try:** [guide](../docs/profiler/reference/messages.md).

## Frame

### over_budget

- **Means:** One or more frames ran longer than the frame budget.
- **Severity, confidence:** low, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Bring the frame under the frame budget; fix the highest-cost finding.
- **Metric that must move:** frames.averageMilliseconds and frames.overBudget.
- **Thresholds:** `minOverBudgetFrames` 1.
- **Learn and try:** [guide](../docs/profiler.md#frame-timeline), [sample](../samples/perf_profiler/draw_calls/README.md).

### hitches

- **Means:** The longest frame is a spike well above the budget while most frames stay within it.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for hitch`.
- **Fixes, cheapest first:** Find the slow frame's span, wait or file call; see docs/profiler.md.
- **Metric that must move:** frames.longestMilliseconds and frames.overBudget.
- **Thresholds:** `minLongestOverBudgetRatio` 1.5, `minLongestOverBudgetMs` 2.0, `maxOverBudgetShare` 0.2.
- **Learn and try:** [guide](../docs/profiler.md#frame-timeline), [sample](../samples/perf_profiler/file_stalls/README.md).

### headroom

- **Means:** The average frame is well under budget and no frame missed it.
- **Severity, confidence:** info, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** The frame is under budget; spend the headroom on the title or keep it as margin.
- **Metric that must move:** frames.averageMilliseconds and frames.overBudget.
- **Thresholds:** `maxAverageBudgetRatio` 0.75.
- **Learn and try:** [guide](../docs/profiler.md#frame-timeline), [sample](../samples/perf_profiler/file_stalls/README.md).

## Bottleneck

### cpu_bound

- **Means:** Frames miss budget while the CPU is busy and the CPU waits little for the GPU.
- **Severity, confidence:** medium, inferred.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for draws`.
- **Fixes, cheapest first:** Use the CPU, spans and draw tables to find the line that fills the frame.
- **Metric that must move:** verdict.bottleneck, waits.swap and gpu.averageMilliseconds.
- **Thresholds:** `maxSwapWaitShare` 0.25, `minGpuShare` 0.75.
- **Learn and try:** [guide](../docs/profiler.md#how-you-use-it), [sample](../samples/perf_profiler/cpu_hot_function/README.md).

### gpu_bound

- **Means:** The GPU frame time or the swap wait is close to the frame time while frames miss budget.
- **Severity, confidence:** medium, inferred.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for gpu`.
- **Fixes, cheapest first:** Capture a GPU frame (--for gpu) and inspect its passes and most expensive draws.
- **Metric that must move:** verdict.bottleneck, waits.swap and gpu.averageMilliseconds.
- **Thresholds:** `minSwapWaitShare` 0.25, `minGpuShare` 0.75.
- **Learn and try:** [guide](../docs/profiler.md#gpu-frame), [sample](../samples/perf_profiler/gpu_overdraw/README.md).

### push_buffer_waits

- **Means:** The CPU waits for room in the GPU push buffer during the frame.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Reserve larger push buffer blocks or raise gpu::SetPushBufferSize.
- **Metric that must move:** verdict.bottleneck, waits.swap and gpu.averageMilliseconds.
- **Thresholds:** `minWaitsPerFrame` 0.5, `minMsPerFrame` 0.5.
- **Learn and try:** [guide](../docs/profiler.md#draw-calls), [sample](../samples/perf_profiler/draw_calls/README.md).

### staging_waits

- **Means:** The CPU waits for room in the array staging ring during the frame.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Put static arrays in vertex buffer objects, or enlarge the staging ring.
- **Metric that must move:** verdict.bottleneck, waits.swap and gpu.averageMilliseconds.
- **Thresholds:** `minWaitsPerFrame` 0.5, `minMsPerFrame` 0.5.
- **Learn and try:** [guide](../docs/profiler.md#draw-calls), [sample](../samples/perf_profiler/draw_calls/README.md).

## CPU

### span_dominates

- **Means:** One named span takes a large share of the frame with its own work (self time).
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Move the work out of the dominant span or narrow it with nested spans.
- **Metric that must move:** the top span's selfMilliseconds a frame.
- **Thresholds:** `minSelfMsPerFrame` 1.0, `minShare` 0.3.
- **Learn and try:** [guide](../docs/profiler.md#spans), [sample](../samples/perf_profiler/cpu_hot_function/README.md).

### hot_function

- **Means:** One function carries a large share of CPU samples.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for cpu`.
- **Fixes, cheapest first:** Open the function in the source lines table and cut the hottest line.
- **Metric that must move:** cpu.self[0].share, cpu.titleLines or cpu.threads.
- **Thresholds:** `minShare` 0.3, `minSamples` 50.
- **Learn and try:** [guide](../docs/profiler.md#cpu-sampling), [sample](../samples/perf_profiler/cpu_hot_function/README.md).

### hot_line

- **Means:** One title source line carries a large share of the thread samples.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for cpu`.
- **Fixes, cheapest first:** Change the hottest title source line; check the disassembly for the instruction.
- **Metric that must move:** cpu.self[0].share, cpu.titleLines or cpu.threads.
- **Thresholds:** `minShare` 0.3.
- **Learn and try:** [guide](../docs/profiler.md#cpu-sampling), [sample](../samples/perf_profiler/cpu_hot_function/README.md).

### kernel_time

- **Means:** The kernel runs for a significant share of sampled time.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for cpu`.
- **Fixes, cheapest first:** Reduce kernel calls in the frame: buffered I/O, fewer locks and sleeps.
- **Metric that must move:** cpu.self[0].share, cpu.titleLines or cpu.threads.
- **Thresholds:** `minShare` 0.1.
- **Learn and try:** [guide](../docs/profiler.md#cpu-sampling), [sample](../samples/perf_profiler/audio_thread/README.md).

### worker_thread_load

- **Means:** A non-main thread carries a large share of CPU samples.
- **Severity, confidence:** medium, inferred.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for cpu`.
- **Fixes, cheapest first:** Move or reduce the work on the worker thread; check that it does not starve the main thread.
- **Metric that must move:** cpu.self[0].share, cpu.titleLines or cpu.threads.
- **Thresholds:** `minThreadShare` 0.35.
- **Learn and try:** [guide](../docs/profiler.md#threads-and-waits), [sample](../samples/perf_profiler/audio_thread/README.md).

## Threads

### lock_contention

- **Means:** Threads block on critical sections or mutexes for measurable time a frame.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Shrink the critical section or hand work to the other thread through a queue.
- **Metric that must move:** blocks and switches (waits, preemptions, ready time).
- **Thresholds:** `minMsPerFrame` 0.5.
- **Learn and try:** [guide](../docs/profiler.md#threads-and-waits).

### preempted_span

- **Means:** Higher-priority threads preempt spans for measurable time a frame.
- **Severity, confidence:** low, inferred.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Raise the span thread's priority or shorten the preempting higher-priority work.
- **Metric that must move:** blocks and switches (waits, preemptions, ready time).
- **Thresholds:** `minPreemptMsPerFrame` 0.5.
- **Learn and try:** [guide](../docs/profiler.md#threads-and-waits).

### sleep_in_frame

- **Means:** Frame-path code sleeps for measurable time a frame.
- **Severity, confidence:** low, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Move sleeps off the frame path; wait on the object that completes the work.
- **Metric that must move:** blocks and switches (waits, preemptions, ready time).
- **Thresholds:** `minMsPerFrame` 0.5.
- **Learn and try:** [guide](../docs/profiler.md#threads-and-waits), [sample](../samples/perf_profiler/file_stalls/README.md).

## Draw submission

### immediate_mode_draws

- **Means:** Many draws each frame use immediate mode or other non-buffer vertex submission.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for draws`.
- **Fixes, cheapest first:** Put static geometry in vertex buffer objects. Sort draws by texture and set state once.
- **Metric that must move:** draws.perFrame, averageMicroseconds, groupsSent or stagedKilobytesPerFrame.
- **Thresholds:** `minDrawsPerFrame` 20, `minShare` 0.5, `minMsPerFrame` 0.5.
- **Learn and try:** [guide](../docs/profiler.md#draw-calls), [sample](../samples/perf_profiler/draw_calls/README.md).

### state_resent_per_draw

- **Means:** Most draws resend one group of GL state (for example texture stages or blend).
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for draws`.
- **Fixes, cheapest first:** Group draws by material: set each kind of state once, then draw its batches.
- **Metric that must move:** draws.perFrame, averageMicroseconds, groupsSent or stagedKilobytesPerFrame.
- **Thresholds:** `minGroupShare` 0.8, `minDrawsPerFrame` 10, `minMsPerFrame` 0.5.
- **Learn and try:** [guide](../docs/profiler.md#draw-calls), [sample](../samples/perf_profiler/draw_calls/README.md).

### combiner_setups_built

- **Means:** Many NV2A combiner set-ups are built each frame compared with the draw count.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for draws`.
- **Fixes, cheapest first:** Use one texture base format and keep the set-ups' keys equal.
- **Metric that must move:** draws.perFrame, averageMicroseconds, groupsSent or stagedKilobytesPerFrame.
- **Thresholds:** `minBuiltPerFrame` 4, `minShareOfDraws` 0.5.
- **Learn and try:** [guide](../docs/profiler.md#draw-calls), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### client_arrays_staged

- **Means:** Client vertex arrays are copied into the staging ring each frame.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for draws`.
- **Fixes, cheapest first:** Put static geometry in vertex buffer objects instead of client arrays.
- **Metric that must move:** draws.perFrame, averageMicroseconds, groupsSent or stagedKilobytesPerFrame.
- **Thresholds:** `minKilobytesPerFrame` 64, `minMsPerFrame` 0.5.
- **Learn and try:** [guide](../docs/profiler.md#draw-calls), [sample](../samples/perf_profiler/draw_calls/README.md).

## GPU

### overdraw

- **Means:** The captured frame writes many more pixels than the screen has.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for gpu`.
- **Fixes, cheapest first:** Draw opaque geometry front to back, merge full-screen passes and draw the sky last.
- **Metric that must move:** capturedFrame.overdraw, costliest or full-screen draws.
- **Thresholds:** `minOverdraw` 3.0.
- **Learn and try:** [guide](../docs/profiler.md#gpu-frame), [sample](../samples/perf_profiler/gpu_overdraw/README.md).

### costly_draw_few_pixels

- **Means:** A draw with a small pixel footprint takes a large GPU time.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for gpu`.
- **Fixes, cheapest first:** Cut the draw's vertex program, texture reads or state; use what-if W1/W2/W4 to isolate it.
- **Metric that must move:** capturedFrame.overdraw, costliest or full-screen draws.
- **Thresholds:** `minGpuMs` 1.0, `maxPixelsShare` 0.25.
- **Learn and try:** [guide](../docs/profiler.md#gpu-frame), [sample](../samples/perf_profiler/gpu_overdraw/README.md).

### full_screen_passes

- **Means:** Several draws fill the whole screen in the captured frame.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for gpu`.
- **Fixes, cheapest first:** Merge full-screen passes into one, or render effects into a smaller target.
- **Metric that must move:** capturedFrame.overdraw, costliest or full-screen draws.
- **Thresholds:** `minFullScreenDraws` 4, `minGpuMs` 0.5, `pixelShare` 0.9.
- **Learn and try:** [guide](../docs/profiler.md#gpu-frame), [sample](../samples/perf_profiler/gpu_overdraw/README.md).

## NV2A pipeline

### nv2a_dead_combiner_stage

- **Means:** A combiner stage output is read by nothing (dead or copy-only stage).
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Remove stages whose outputs nothing reads.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_texture_bound_unread

- **Means:** A texture unit is bound or enabled but no stage reads it.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Disable unused texture units.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_long_combiner_setup

- **Means:** A long combiner set-up runs on a large surface.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Merge passes into fewer general stages.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Thresholds:** `longStageCount` 4, `longStageMinPixels` 10000.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_anisotropy_on

- **Means:** Anisotropic filtering is enabled on a sampled texture.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Leave anisotropic filtering off unless the surface needs it.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_texture_no_mipmaps

- **Means:** A minified large texture has no mipmaps.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Mipmap minified textures.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Thresholds:** `largeTextureSizeClass` 3.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_linear_texture

- **Means:** A large texture uses a linear (non-swizzled) layout.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Use power-of-two swizzled textures.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Thresholds:** `linearTextureSizeClass` 2.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_texture_shader_unused

- **Means:** A texture shader stage contributes nothing to the output.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Disable texture shader stages whose result nothing reads.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_clip_planes_take_stages

- **Means:** Clip planes consume combiner or vertex stages.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Use vertex-program clipping or fewer clip planes.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_heavy_vertex_load

- **Means:** Vertex program work per frame is high.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Shorten vertex programs; reduce vertices or lights.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Thresholds:** `heavyProgramLoad` 2000000, `heavyLightingLoad` 20000.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_depth_culling_off

- **Means:** The render target cannot use NV2A depth culling (reason listed).
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Use a tiled Z24S8 depth buffer and keep depth culling on.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_unmeasured_draws

- **Means:** Some draws in the captured frame have no GPU time measurement.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Shorten the captured frame or raise --frame-draws.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_depth_only_clear

- **Means:** A depth-only clear after stencil was written costs extra work.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Clear depth and stencil together.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_always_depth_write

- **Means:** GL_ALWAYS with depth writes draws a large surface.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Avoid GL_ALWAYS with depth writes on large surfaces.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Thresholds:** `alwaysDepthMinPixels` 10000.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_unindexed_triangles

- **Means:** A large mesh is drawn without indexed elements.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Index the mesh with glDrawElements or glDrawRangeElements.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Thresholds:** `largeMeshVertices` 1000.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_fat_vertices

- **Means:** A large mesh uses wide vertices.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Compact vertex formats; fewer attributes.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Thresholds:** `largeMeshVertices` 1000, `fatVertexBytes` 32.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_vertex_cache_order

- **Means:** A large indexed mesh misses the post-transform vertex cache often.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Reorder indices for the post-transform vertex cache.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Thresholds:** `largeMeshVertices` 1000, `vertexCacheMissRatio` 1.5.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

### nv2a_target_not_cullable

- **Means:** A render target depth buffer cannot be culled.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Use a tiled Z24S8 depth buffer.
- **Metric that must move:** nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms.
- **Learn and try:** [guide](../docs/profiler.md#nv2a-pipeline), [sample](../samples/perf_profiler/nv2a_pipeline/README.md).

## Memory

### leak

- **Means:** Memory remains allocated at the end, or free memory falls and heap use rises over the capture.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for memory`.
- **Fixes, cheapest first:** Free the blocks allocated by the leaking site, or reuse a pool.
- **Metric that must move:** memory counters, allocations.outstandingBytes, churn or resources.
- **Thresholds:** `minOutstandingBytes` 65536, `minFreeDropBytes` 1048576, `minHeapGrowthBytes` 1048576.
- **Learn and try:** [guide](../docs/profiler.md#memory), [sample](../samples/perf_profiler/memory/README.md).

### allocation_churn

- **Means:** Heap allocations and frees happen at a high rate every frame.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for memory`.
- **Fixes, cheapest first:** Allocate once or from a pool instead of every frame.
- **Metric that must move:** memory counters, allocations.outstandingBytes, churn or resources.
- **Thresholds:** `minAllocationsPerFrame` 100, `minBytesPerFrame` 65536.
- **Learn and try:** [guide](../docs/profiler.md#memory), [sample](../samples/perf_profiler/memory/README.md).

### fragmentation

- **Means:** A large free total is spread over small blocks so allocation request sizing suffers.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Allocate the persistent large blocks up front, or reuse them.
- **Metric that must move:** memory counters, allocations.outstandingBytes, churn or resources.
- **Thresholds:** `minFreeBytes` 65536, `maxLargestShare` 0.25, `minFreeBlocks` 20.
- **Learn and try:** [guide](../docs/profiler.md#memory), [sample](../samples/perf_profiler/memory/README.md).

### uncompressed_textures

- **Means:** Large textures use an uncompressed colour format.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Compress textures to DXT1/DXT5 with a mip chain (XODK_TEXTURES).
- **Metric that must move:** memory counters, allocations.outstandingBytes, churn or resources.
- **Thresholds:** `minTextureBytes` 262144.
- **Learn and try:** [guide](../docs/profiler.md#memory), [sample](../samples/perf_profiler/memory/README.md).

### textures_without_mipmaps

- **Means:** Large textures have a single mip level.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Mipmap static textures; use a power-of-two swizzled texture.
- **Metric that must move:** memory counters, allocations.outstandingBytes, churn or resources.
- **Thresholds:** `minSide` 256.
- **Learn and try:** [guide](../docs/profiler.md#memory), [sample](../samples/perf_profiler/memory/README.md).

## File I/O

### file_io_in_frame

- **Means:** A file call of several milliseconds runs inside a frame, often the slowest frame.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first. If the data is missing, capture with `bin/xodk profile capture --for hitch`.
- **Fixes, cheapest first:** Load the file before the frame, behind the splash, into memory.
- **Metric that must move:** files.slowest, files.bySite or files.byPath.
- **Thresholds:** `minCallMs` 2.0, `minPerFrameMs` 0.5.
- **Learn and try:** [guide](../docs/profiler.md#file-io-and-hitches), [sample](../samples/perf_profiler/file_stalls/README.md).

### small_reads

- **Means:** A file is read many times in small blocks.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Read in large blocks with the C library's buffered I/O or a bigger buffer.
- **Metric that must move:** files.slowest, files.bySite or files.byPath.
- **Thresholds:** `maxBytesPerRead` 4096, `minReads` 5, `minMs` 1.0.
- **Learn and try:** [guide](../docs/profiler.md#file-io-and-hitches), [sample](../samples/perf_profiler/file_stalls/README.md).

### long_seeks

- **Means:** File access jumps large distances within a file.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Read a file sequentially or keep its small tail in memory.
- **Metric that must move:** files.slowest, files.bySite or files.byPath.
- **Thresholds:** `minSeekBytes` 65536.
- **Learn and try:** [guide](../docs/profiler.md#file-io-and-hitches), [sample](../samples/perf_profiler/file_stalls/README.md).

## Audio

### software_mixing_cost

- **Means:** Software audio mixing takes a measurable share of a frame on its span.
- **Severity, confidence:** high, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Use APU voices or a lookup table instead of per-sample libm calls.
- **Metric that must move:** audio dryMarks, buffered ms or the audio mix span.
- **Thresholds:** `minMsPerFrame` 4.0.
- **Learn and try:** [guide](../docs/profiler.md#audio), [sample](../samples/perf_profiler/audio_thread/README.md).

### stream_underruns

- **Means:** An audio stream ran dry or stayed near empty.
- **Severity, confidence:** medium, measured.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Feed the stream earlier or increase the buffered milliseconds.
- **Metric that must move:** audio dryMarks, buffered ms or the audio mix span.
- **Thresholds:** `minDryMarks` 1, `minBufferedMs` 5.0.
- **Learn and try:** [guide](../docs/profiler.md#audio), [sample](../samples/perf_profiler/audio_thread/README.md).

## Hardware counters

### cache_misses

- **Means:** L1 or L2 cache line fills run at a high rate.
- **Severity, confidence:** high, inferred.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Pack hot data densely; avoid large strides and pointer chasing.
- **Metric that must move:** cpu.counters.rates and the per-function counts.
- **Thresholds:** `minLinesPerMs` 15000.0.
- **Learn and try:** [guide](../docs/profiler.md#hardware-counters), [sample](../samples/perf_profiler/cache_misses/README.md).

### branch_mispredictions

- **Means:** Retired branches mispredict at a high rate per thousand instructions.
- **Severity, confidence:** medium, inferred.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Make branches predictable or use branchless arithmetic.
- **Metric that must move:** cpu.counters.rates and the per-function counts.
- **Thresholds:** `minRatePer1000` 10.0.
- **Learn and try:** [guide](../docs/profiler.md#hardware-counters).

### float_assists

- **Means:** Floating-point microcode assists run at a high rate (denormals, unsupported values).
- **Severity, confidence:** medium, inferred.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Flush denormals to zero or add a small bias so values stay normal.
- **Metric that must move:** cpu.counters.rates and the per-function counts.
- **Thresholds:** `minRatePer1000` 1.0.
- **Learn and try:** [guide](../docs/profiler.md#hardware-counters).

### partial_register_stalls

- **Means:** The processor stalls on partial-register writes/reads at a high rate.
- **Severity, confidence:** medium, inferred.
- **Confirm:** Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first.
- **Fixes, cheapest first:** Write full registers; avoid partial-register writes before reads.
- **Metric that must move:** cpu.counters.rates and the per-function counts.
- **Thresholds:** `minRatePerMs` 1.0.
- **Learn and try:** [guide](../docs/profiler.md#hardware-counters).
