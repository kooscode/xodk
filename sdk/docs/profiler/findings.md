# Findings

A finding is one thing the profiler noticed in a capture. The report and the profile view list findings by the
milliseconds a frame they cost, each with the call site it was measured at. Look the finding's id up here for what
it means and what to change. The last two columns link to the part of [the guide](../profiler.md) that shows how
to read it and to a sample that has it.

Capture quality findings come first in a report: fix those before trusting the rest. No finding is drawn from
xemu timings. This page is generated from the rules table in the tool; `bin/xodk profile report FILE --json`
carries the same text.

## Capture quality

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `ring_overflowed` | The event ring overwrote events before the capture fetched them. | Capture with --for hitch/--stream or raise --ring-bytes. | [File I/O and hitches](../profiler.md#file-io-and-hitches) | [file_stalls](../../samples/perf_profiler/file_stalls/README.md) |
| `events_out_of_time` | The title's events and the debugger's CPU samples or thread switches come from different times, so their lanes do not line up. | Take the capture again. A title short of memory may have no room for a draws capture's 16 MB ring: free memory in the title or pass --ring-bytes. | [Messages](reference/messages.md) |  |
| `stacks_truncated` | A significant share of CPU stacks stopped before reaching the outermost function. | Raise --sample-depth or --sample-scan. | [CPU sampling](../profiler.md#cpu-sampling) | [cache_misses](../../samples/perf_profiler/cache_misses/README.md) |
| `timings_from_xemu` | The capture comes from xemu, so timings describe the host PC and only counts, bytes, pixels and static facts are valid. | Take timing captures on a console. | [How you use it](../profiler.md#how-you-use-it) |  |
| `symbols_mismatch` | CPU stacks were recorded but could not be named because symbols do not match the running build. | Use the main.exe from the running build. | [Messages](reference/messages.md) |  |
| `feature_missing` | Some optional data could not be recorded because the console debugger or kernel lacks the feature. | Use a current OXOS debugger; xodk doctor shows what this console supports. | [Messages](reference/messages.md) |  |

## Frame

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `over_budget` | One or more frames ran longer than the frame budget. | Bring the frame under the frame budget; fix the highest-cost finding. | [Frame timeline](../profiler.md#frame-timeline) | [draw_calls](../../samples/perf_profiler/draw_calls/README.md) |
| `hitches` | The longest frame is a spike well above the budget while most frames stay within it. | Find the slow frame's span, wait or file call; see docs/profiler.md. | [Frame timeline](../profiler.md#frame-timeline) | [file_stalls](../../samples/perf_profiler/file_stalls/README.md) |
| `headroom` | The average frame is well under budget and no frame missed it. | The frame is under budget; spend the headroom on the title or keep it as margin. | [Frame timeline](../profiler.md#frame-timeline) | [file_stalls](../../samples/perf_profiler/file_stalls/README.md) |

## Bottleneck

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `cpu_bound` | Frames miss budget while the CPU is busy and the CPU waits little for the GPU. | Use the CPU, spans and draw tables to find the line that fills the frame. | [How you use it](../profiler.md#how-you-use-it) | [cpu_hot_function](../../samples/perf_profiler/cpu_hot_function/README.md) |
| `gpu_bound` | The GPU frame time or the swap wait is close to the frame time while frames miss budget. | Capture a GPU frame (--for gpu) and inspect its passes and most expensive draws. | [GPU frame](../profiler.md#gpu-frame) | [gpu_overdraw](../../samples/perf_profiler/gpu_overdraw/README.md) |
| `push_buffer_waits` | The CPU waits for room in the GPU push buffer during the frame. | Reserve larger push buffer blocks or raise gpu::SetPushBufferSize. | [Draw calls](../profiler.md#draw-calls) | [draw_calls](../../samples/perf_profiler/draw_calls/README.md) |
| `staging_waits` | The CPU waits for room in the array staging ring during the frame. | Put static arrays in vertex buffer objects, or enlarge the staging ring. | [Draw calls](../profiler.md#draw-calls) | [draw_calls](../../samples/perf_profiler/draw_calls/README.md) |

## CPU

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `span_dominates` | One named span takes a large share of the frame with its own work (self time). | Move the work out of the dominant span or narrow it with nested spans. | [Spans](../profiler.md#spans) | [cpu_hot_function](../../samples/perf_profiler/cpu_hot_function/README.md) |
| `hot_function` | One function carries a large share of CPU samples. | Open the function in the source lines table and cut the hottest line. | [CPU sampling](../profiler.md#cpu-sampling) | [cpu_hot_function](../../samples/perf_profiler/cpu_hot_function/README.md) |
| `hot_line` | One title source line carries a large share of the thread samples. | Change the hottest title source line; check the disassembly for the instruction. | [CPU sampling](../profiler.md#cpu-sampling) | [cpu_hot_function](../../samples/perf_profiler/cpu_hot_function/README.md) |
| `kernel_time` | The kernel runs for a significant share of sampled time. | Reduce kernel calls in the frame: buffered I/O, fewer locks and sleeps. | [CPU sampling](../profiler.md#cpu-sampling) | [audio_thread](../../samples/perf_profiler/audio_thread/README.md) |
| `worker_thread_load` | A non-main thread carries a large share of CPU samples. | Move or reduce the work on the worker thread; check that it does not starve the main thread. | [Threads and waits](../profiler.md#threads-and-waits) | [audio_thread](../../samples/perf_profiler/audio_thread/README.md) |

## Hardware counters

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `cache_misses` | L1 or L2 cache line fills run at a high rate. | Pack hot data densely; avoid large strides and pointer chasing. | [Hardware counters](../profiler.md#hardware-counters) | [cache_misses](../../samples/perf_profiler/cache_misses/README.md) |
| `branch_mispredictions` | Retired branches mispredict at a high rate per thousand instructions. | Make branches predictable or use branchless arithmetic. | [Hardware counters](../profiler.md#hardware-counters) |  |
| `float_assists` | Floating-point microcode assists run at a high rate (denormals, unsupported values). | Flush denormals to zero or add a small bias so values stay normal. | [Hardware counters](../profiler.md#hardware-counters) |  |
| `partial_register_stalls` | The processor stalls on partial-register writes/reads at a high rate. | Write full registers; avoid partial-register writes before reads. | [Hardware counters](../profiler.md#hardware-counters) |  |

## Threads

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `lock_contention` | Threads block on critical sections or mutexes for measurable time a frame. | Shrink the critical section or hand work to the other thread through a queue. | [Threads and waits](../profiler.md#threads-and-waits) |  |
| `preempted_span` | Higher-priority threads preempt spans for measurable time a frame. | Raise the span thread's priority or shorten the preempting higher-priority work. | [Threads and waits](../profiler.md#threads-and-waits) |  |
| `sleep_in_frame` | Frame-path code sleeps for measurable time a frame. | Move sleeps off the frame path; wait on the object that completes the work. | [Threads and waits](../profiler.md#threads-and-waits) | [file_stalls](../../samples/perf_profiler/file_stalls/README.md) |

## Draw calls

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `immediate_mode_draws` | Many draws each frame use immediate mode or other non-buffer vertex submission. | Put static geometry in vertex buffer objects. Sort draws by texture and set state once. | [Draw calls](../profiler.md#draw-calls) | [draw_calls](../../samples/perf_profiler/draw_calls/README.md) |
| `state_resent_per_draw` | Most draws resend one group of GL state (for example texture stages or blend). | Group draws by material: set each kind of state once, then draw its batches. | [Draw calls](../profiler.md#draw-calls) | [draw_calls](../../samples/perf_profiler/draw_calls/README.md) |
| `combiner_setups_built` | Many NV2A combiner set-ups are built each frame compared with the draw count. | Use one texture base format and keep the set-ups' keys equal. | [Draw calls](../profiler.md#draw-calls) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `client_arrays_staged` | Client vertex arrays are copied into the staging ring each frame. | Put static geometry in vertex buffer objects instead of client arrays. | [Draw calls](../profiler.md#draw-calls) | [draw_calls](../../samples/perf_profiler/draw_calls/README.md) |

## GPU frame

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `overdraw` | The captured frame writes many more pixels than the screen has. | Draw opaque geometry front to back, merge full-screen passes and draw the sky last. | [GPU frame](../profiler.md#gpu-frame) | [gpu_overdraw](../../samples/perf_profiler/gpu_overdraw/README.md) |
| `costly_draw_few_pixels` | A draw with a small pixel footprint takes a large GPU time. | Cut the draw's vertex program, texture reads or state; use what-if W1/W2/W4 to isolate it. | [GPU frame](../profiler.md#gpu-frame) | [gpu_overdraw](../../samples/perf_profiler/gpu_overdraw/README.md) |
| `full_screen_passes` | Several draws fill the whole screen in the captured frame. | Merge full-screen passes into one, or render effects into a smaller target. | [GPU frame](../profiler.md#gpu-frame) | [gpu_overdraw](../../samples/perf_profiler/gpu_overdraw/README.md) |

## NV2A pipeline

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `nv2a_dead_combiner_stage` | A combiner stage output is read by nothing (dead or copy-only stage). | Remove stages whose outputs nothing reads. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_texture_bound_unread` | A texture unit is bound or enabled but no stage reads it. | Disable unused texture units. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_long_combiner_setup` | A long combiner set-up runs on a large surface. | Merge passes into fewer general stages. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_anisotropy_on` | Anisotropic filtering is enabled on a sampled texture. | Leave anisotropic filtering off unless the surface needs it. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_texture_no_mipmaps` | A minified large texture has no mipmaps. | Mipmap minified textures. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_linear_texture` | A large texture uses a linear (non-swizzled) layout. | Use power-of-two swizzled textures. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_texture_shader_unused` | A texture shader stage contributes nothing to the output. | Disable texture shader stages whose result nothing reads. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_clip_planes_take_stages` | Clip planes consume combiner or vertex stages. | Use vertex-program clipping or fewer clip planes. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_heavy_vertex_load` | Vertex program work per frame is high. | Shorten vertex programs; reduce vertices or lights. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_depth_culling_off` | The render target cannot use NV2A depth culling (reason listed). | Use a tiled Z24S8 depth buffer and keep depth culling on. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_unmeasured_draws` | Some draws in the captured frame have no GPU time measurement. | Shorten the captured frame or raise --frame-draws. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_depth_only_clear` | A depth-only clear after stencil was written costs extra work. | Clear depth and stencil together. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_always_depth_write` | GL_ALWAYS with depth writes draws a large surface. | Avoid GL_ALWAYS with depth writes on large surfaces. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_unindexed_triangles` | A large mesh is drawn without indexed elements. | Index the mesh with glDrawElements or glDrawRangeElements. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_fat_vertices` | A large mesh uses wide vertices. | Compact vertex formats; fewer attributes. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_vertex_cache_order` | A large indexed mesh misses the post-transform vertex cache often. | Reorder indices for the post-transform vertex cache. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |
| `nv2a_target_not_cullable` | A render target depth buffer cannot be culled. | Use a tiled Z24S8 depth buffer. | [NV2A pipeline](../profiler.md#nv2a-pipeline) | [nv2a_pipeline](../../samples/perf_profiler/nv2a_pipeline/README.md) |

## Memory

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `leak` | Memory remains allocated at the end, or free memory falls and heap use rises over the capture. | Free the blocks allocated by the leaking site, or reuse a pool. | [Memory](../profiler.md#memory) | [memory](../../samples/perf_profiler/memory/README.md) |
| `allocation_churn` | Heap allocations and frees happen at a high rate every frame. | Allocate once or from a pool instead of every frame. | [Memory](../profiler.md#memory) | [memory](../../samples/perf_profiler/memory/README.md) |
| `fragmentation` | A large free total is spread over small blocks so allocation request sizing suffers. | Allocate the persistent large blocks up front, or reuse them. | [Memory](../profiler.md#memory) | [memory](../../samples/perf_profiler/memory/README.md) |
| `uncompressed_textures` | Large textures use an uncompressed colour format. | Compress textures to DXT1/DXT5 with a mip chain (XODK_TEXTURES). | [Memory](../profiler.md#memory) | [memory](../../samples/perf_profiler/memory/README.md) |
| `textures_without_mipmaps` | Large textures have a single mip level. | Mipmap static textures; use a power-of-two swizzled texture. | [Memory](../profiler.md#memory) | [memory](../../samples/perf_profiler/memory/README.md) |

## File I/O

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `file_io_in_frame` | A file call of several milliseconds runs inside a frame, often the slowest frame. | Load the file before the frame, behind the splash, into memory. | [File I/O and hitches](../profiler.md#file-io-and-hitches) | [file_stalls](../../samples/perf_profiler/file_stalls/README.md) |
| `small_reads` | A file is read many times in small blocks. | Read in large blocks with the C library's buffered I/O or a bigger buffer. | [File I/O and hitches](../profiler.md#file-io-and-hitches) | [file_stalls](../../samples/perf_profiler/file_stalls/README.md) |
| `long_seeks` | File access jumps large distances within a file. | Read a file sequentially or keep its small tail in memory. | [File I/O and hitches](../profiler.md#file-io-and-hitches) | [file_stalls](../../samples/perf_profiler/file_stalls/README.md) |

## Audio

| Finding | What it means | What to change | Read | Sample |
|---|---|---|---|---|
| `software_mixing_cost` | Software audio mixing takes a measurable share of a frame on its span. | Use APU voices or a lookup table instead of per-sample libm calls. | [Audio](../profiler.md#audio) | [audio_thread](../../samples/perf_profiler/audio_thread/README.md) |
| `stream_underruns` | An audio stream ran dry or stayed near empty. | Feed the stream earlier or increase the buffered milliseconds. | [Audio](../profiler.md#audio) | [audio_thread](../../samples/perf_profiler/audio_thread/README.md) |
