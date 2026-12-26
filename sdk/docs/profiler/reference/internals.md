# Internals

This page is for SDK and OXOS developers. User-facing pages describe behaviour and report keys only.

## Recorder

The recorder is a ring of 32-byte events in title memory, 2 MB by default (`profile::Settings::ringBytes`,
`--ring-bytes`), allocated when recording first starts. The host finds it through `xodk_profile_state` in `main.exe`
and reads it through debugger memory reads: while the title runs with the debugger's memory service (`OXOS-MEM?`);
otherwise with the console stopped. A state block holds the ring state, the frame summary ring (1,024 records of
64 bytes: end time, frame, event index, frame cycles, wait cycles, GPU nanoseconds, draws, free memory, flag),
settings and request words. The state block version is 12: v9 memory snapshots and allocation call sites, v10 frame
selection and capture draw limit, v11 what-if words and target events, v12 push buffer base and size.

`Settings::drawFrameInterval` records draws in every Nth frame; `--stream` sets it from the first second's event
rate when draws are recorded. A capture's request word is written over UDP when the debugger's memory service
allows it, else by gdb. Recording starts at the next frame boundary and stops at the next boundary after the request.

## Events and records

The capture format is in [capture_format](capture_format.md). Recorder events include frame, span begin/end, wait
begin/end, mark, count, gpu_frame, gpu_pass, draw, draw_parts, draw_state, draw_gpu, snapshot, resource,
resource_shape, file_begin, file_end, draw_picture, draw_setup, log, vblank, frame_counters, scope_counters,
block_begin, block_end, file_offset, pipeline_combiners, pipeline_program, draw_pipeline, draw_sampling, target,
draw_geometry, draw_position and frame_position. Counters are written at frame end for unmeasured draws by cause.

Hardware frame and scope counter events hold two 32-bit event deltas. Counter scope spans are opt-in with
`XODK_PROFILE_COUNTER_SCOPE`.

## OXOS debugger queries

| Query | Use |
|---|---|
| `OXOS-FEATURES?` | Feature flags: `gdb`, `sample`, `mem`, `pmc`, `threads`, `switch`, `memory`, `logtimes`, `nv2a`, `gpusample`. |
| `OXOS-MEM?` / `OXOS-MEMW` | Read and write the title's memory while it runs; at most 1,000 queries a second. |
| `OXOS-SAMPLE` / `OXOS-SAMPLES?` | Start CPU sampling and fetch samples; stack depth and scan words. |
| `OXOS-PMC` | Set hardware counter selects and read totals/info. |
| `OXOS-THREADS?` | Thread table at capture start and end. |
| `OXOS-SWITCH` / `OXOS-SWITCHES?` | Start the switch hook and drain thread switch records. |
| `OXOS-MEMORY?` | Kernel memory breakdown for the memory map. |
| `OXOS-LOGTIMES?` / `OXOS-LOG?` | Console log text and its time stamps. |
| `OXOS-NV2A?` | GPU tile and compression registers for the hardware target check. |
| `OXOS-PAD` | Remote pad on UDP 2161 (`xodk pad --console`). |

Without the memory service the title stops for about two seconds at the end of the capture. Every debugger client
sends gdb's `D` on every path so OXOS's debugger is not left holding the console.

## Draws, frame capture and NV2A records

`--draws` records every draw path (client arrays, buffers, display lists, immediate mode): CPU time split into ten
parts, state groups sent, client-array bytes staged, call site, and NV2A pipeline facts. Pipeline records cover
combiner liveness, vertex program reads and writes, depth and blend facts and texture filtering/anisotropy. A draw is
attributed to the innermost open span on its thread; when not recording, draws run the same code as without the
profiler (`tests/gl_draw_cost`).

`--frame` counts pixels passing depth and stencil per draw and timestamps draw ends. A draw's GPU time runs from
the previous draw's end, including GPU idle time waiting for the CPU. Draws inside the title's own occlusion
queries and draws beyond the frame draw limit are not measured. `--pictures` drains the GPU after each draw and
samples every Nth pixel into an image about 160 pixels wide.

The vertex cache model is a FIFO of 16 entries by default (`gl::SetVertexCacheSize`, 1 to 1024); it reports misses
per triangle for indexed draws.

## Sampling and stacks

At each sampler tick the debugger records the instruction pointer, the top 16 stack words and up to 160 further
words (`--sample-words`, `--sample-scan`). The host unwinds each sample with the unwind tables in `main.exe`. The
scan covers 16 KB above esp by default (`--sample-depth KB` raises the start; the host watches the first second and
restarts at 32 KB then 64 KB when more than 5% are cut). `--walk-report FILE` writes where a short walk stopped;
`--raw-samples FILE` writes raw records. Kernel time appears under `(kernel, passive or APC)`, `(kernel, dispatch)`
and `(kernel, above dispatch)`; `--kernel-symbols` names functions under those levels after checking `kernel=`.
The idle thread is excluded from samples.

## Allocations, files and memory snapshots

`--allocations` records each allocation made while recording (C heap `malloc`/`free`/`calloc`/`realloc` and aligned
variants, with C++ allocation and delete functions) with a 512-byte stack slot, in a hash table of up to 4 MB of
records; freeing drops the record. Remaining records are read before recording stops. Allocations beyond capacity
count as untracked.

File calls record a 512-byte stack slot in a 512 KB ring; paths keep the last 127 characters, up to 256 paths.
Memory snapshots record system image, heap and GPU heap use, free-block histograms and profiler memory at the
first frame and after each `Snapshot` request. Resource snapshots list textures, buffers, renderbuffers and display
lists with creation sites and sizes.

## What-if switches

The what-if switches change how the OpenGL engine sends draws on purpose and measure the GPU time that moves. The
host writes switches into the title's what-if words, waits until the engine reports the switch active for the
current frame plus 10 frames, measures N frames (default 60) and restores. `--site FILE:LINE` resolves a call site
from `main.exe`'s line table and scopes the switches to draws from that line; site 0 applies them to every draw.
The engine and host agree on the active word per frame; a switch that the title does not apply makes the command
fail with `whatIfActive did not show...`.
