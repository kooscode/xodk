# The `.xprof` capture format

`xodk profile capture` writes one JSON document: the events the title's recorder wrote into its ring during the capture,
the strings their names point at, and the data the host tool collected through the debugger (CPU samples, stacks,
pictures, outstanding allocations). `xodk profile report`, `xodk profile compare`, `xodk profile pictures` and the VS
Code extension's profile view read it. [The profiler guide](../../profiler.md) describes how to capture and read one.

## Compatibility

- The top-level value is an object with `"format": "xodk-profile"` and `"version": 1`.
- Further keys may appear at any time. Readers ignore keys they do not know and treat optional keys as absent.
- `version` is raised only for a change an older reader would misread: an existing key's meaning or type changes, or the
  layout of the event tuple changes. A reader refuses a version it does not know.
- Event type numbers never change meaning. Another kind of event takes another number.
- JSON numbers are read as IEEE 754 doubles. Fields that can exceed 53 bits are split into arrays; the rest are single
  numbers.

## Top-level keys

| Key | Type | Present | Meaning |
|---|---|---|---|
| `format` | string | always | `"xodk-profile"` |
| `version` | number | always | `1` |
| `cyclesPerSecond` | number | always | the processor's clock (time-stamp counter ticks a second), measured by the recorder |
| `names` | string array | always | string table; index 0 is `""`; `name` fields index into it |
| `events` | array | always | the ring's events, oldest first (see below) |
| `title`, `console`, `kernel` | string | always | the debugger's facts at capture time; empty when unknown |
| `capturedAt` | string | always | the PC's local time, `YYYY-MM-DD HH:MM:SS` |
| `titleFolder` | string | always | the title's folder on the PC that captured it, for the view's file links |
| `overwritten` | number | always | events overwritten in the ring before the capture read it |
| `lostEvents` | number | when any | events left out because they failed the sequence/check test twice (a live read) |
| `gaps` | array | when any | `[fromSequence, toSequence]` (inclusive) of events a streaming capture could not fetch before the ring overwrote them |
| `pmc` | object | `--counters` without `--samples` | `events` (the two event names), `totals` (`[counter0, counter1]` deltas over the capture), `seconds` |
| `budgetMs`, `budgetSource` | number, string | captures since the budget became a value | the frame budget in milliseconds and where it came from: `--budget`, else the title's own (`frame_budget` events, `profile::SetFrameBudget`), else the display's frame period from the `start` event's refresh rate |
| `cpuSamples` | object | `--samples` | CPU samples and their walked stacks |
| `pictures` | object | `--pictures` | the frame-replay pictures |
| `codeFrames`, `callStacks` | arrays | when stacks were walked | resolved functions with source lines, and stacks of them |
| `allocations` | object | `--allocations` | allocation counts and the outstanding allocations |
| `threads` | array | title with thread names, or a capture with the debugger's thread list | `[thread, name]` pairs from `profile::NameThread`; with the debugger's thread list `[thread, name, state, priority, switches, kernelMilliseconds]` (see `threads`) |
| `log` | array | title with the debug output ring | `[eventIndex, text]`: each `LOG` event's line read from the text ring |
| `switches` | array | capture with the debugger's thread switch records | `[time, oldThread, newThread, oldState, waitReason]`, with `[counter0, counter1]` appended when captured with counter snapshots (see `switches`) |
| `switchDropped` | number | when any | switch records the debugger's ring lost before the host read them |
| `memorySnapshots` | array | capture with a recorder state block of version 9 or later | memory maps taken at the recording's first frame and at each `Snapshot` request (see `memorySnapshots`) |
| `oxosMemory` | object | debugger answered `OXOS-MEMORY?` | the kernel's and extensions' memory in 4 KB pages: `total`, `free`, `kernel`, `extensions`, `extension_rings` and the extension's extras (`cache`, `pool`, `stacks`, `image`, `virtual`, `contiguous`, `system`, `title_pagetables`, `unlisted`, `saved_display`) |
| `consoleLog` | array | console debugger has `logtimes=1` and lines arrived during the capture | `[time, text]`: kernel and extension lines from `OXOS-LOGTIMES?` and `OXOS-LOG?`, in TSC ticks on the capture's clock (title lines already in `log` are left out) |
| `nv2aHardware` | object | debugger has `nv2a=1` and answered `OXOS-NV2A? tiles` at the capture's end | `line` (the answer), `tokens` (each key and value), `tiles` (tile region 0 to 7: `start`, `limit`, `pitch`), `zcomp` (tile 0 to 7 depth compression registers) |
| `pushBuffer` | object | `xodk profile capture` from a recorder state block of version 12 or later with a running GPU | `base`: the push buffer ring's physical base address; `size`: its size in bytes. Used with `DRAW_POSITION` and `FRAME_POSITION` to join the sampler's `GpuGet`/`GpuPut` fields with the draws |

Times on the event timeline are time-stamp counter ticks. To get milliseconds, subtract the first event's `time` and
divide by `cyclesPerSecond / 1000`. The time-stamp counter is one clock for both XODK's recorder and OXOS's sampler: CPU
sample times sit on the same timeline without conversion.

## Events

Each element of `events` is a tuple:

```
[sequence, time, thread, type, name, value, extra]
```

| Position | Type | Meaning |
|---|---|---|
| 0 | number | the event's number since recording started, from 1 |
| 1 | number | the time-stamp counter at the event |
| 2 | number | the kernel thread object address of the thread that wrote it; the same value as `Thread` in CPU samples |
| 3 | number | the event type (table below) |
| 4 | number | index into `names`, or 0 when the event has no name |
| 5 | number or array | the event's value; an array for the types the table marks so |
| 6 | number | a 16-bit field whose meaning depends on the type |

Events are in the order they were written. `sequence` rises by one; a gap is an event that was overwritten in the ring,
or a slot being written when the capture read it. The main thread is the thread that wrote the most `frame` events.

| Type | Number | `name` | `value` | `extra` |
|---|---|---|---|---|
| `start` | 1 | 0 | `cyclesPerSecond` | the display refresh rate in millihertz (0 when no mode was set) |
| `begin` | 2 | span name | 0 | 0 |
| `end` | 3 | span name | the span's value (`Scope::SetValue`), 0 when none | 0 |
| `mark` | 4 | mark name | the mark's value | 0 |
| `count` | 5 | counter name | the counter's value | 0 |
| `frame` | 6 | 0 | the frame number since recording started, from 1 | 0 |
| `wait_begin` | 7 | wait name (`swap`, `push buffer room`, `staging room`) | 0 | 0 |
| `wait_end` | 8 | wait name | 0 | 0 |
| `gpu_frame` | 9 | frame statistics' name | GPU nanoseconds | the frame number, low 16 bits |
| `gpu_pass` | 10 | pass name | GPU nanoseconds | the frame number, low 16 bits |
| `draw` | 11 | call-site label (see below) | `cycles` in bits 0 to 31, `elements` in bits 32 to 63 | 0 |
| `draw_parts` | 12 | 0 | `[state groups, vertex program, texture stages, combiners]` cycles | client-array staging cycles / 16 |
| `draw_state` | 13 | 0 | the `DrawGroup` bitmask | client-array bytes staged / 64, rounded up |
| `draw_gpu` | 14 | 0 | `[drawSequence, gpuNanoseconds, pixelsWritten]` | 0 |
| `snapshot` | 15 | owner (`OpenGL`) | the number of resources that follow | 0 |
| `resource` | 16 | kind (`texture`, `buffer`, `renderbuffer`, `display list`, `staging ring`, `framebuffers`) | `bytes` in bits 0 to 31, GL name in bits 32 to 63 | mipmap levels |
| `resource_shape` | 17 | creation-site label (see below) | `[width, height, depth, format]` | faces |
| `file_begin` | 18 | path | the stack's index in `callStacks` plus 1 (1-based); 0 for none | operation: 0 open, 1 read, 2 write, 3 seek |
| `file_end` | 19 | path | bytes moved; a seek's target position; -1 on failure | operation, as `file_begin` |
| `draw_picture` | 20 | 0 | `[drawSequence, pictureOffset, upsideDown]` | 0 |
| `draw_setup` | 21 | 0 | `[draw checks, GPU claim and texture bindings, vertex setup, push buffer block]` cycles | 0 |
| `log` | 22 | 0 | `[position, length]` of the line in the debug output's 64 KB text ring | 0 |
| `vblank` | 23 | 0 | 0; `time` is the vertical blank's time-stamp counter reading | 0 |
| `frame_counters` | 24 | 0 | `[counter0, counter1]` deltas over the frame | the frame number, low 16 bits |
| `scope_counters` | 25 | span name | `[counter0, counter1]` deltas over the span (`XODK_PROFILE_COUNTER_SCOPE`) | 0 |
| `block_begin` | 26 | the blocked object's address (0: none) | the stack's index in `callStacks` plus 1 (1-based); 0 for none | the `BlockKind`: 0 sleep, 1 critical section, 2 event, 3 semaphore, 4 mutex, 5 thread join, 6 other |
| `block_end` | 27 | the blocked object's address (0: none) | 0 | the `BlockKind` |
| `file_offset` | 28 | path | the file position after the call, in bytes from the file's start (-1 unknown) | operation, as `file_begin` |
| `frame_budget` | 29 | 0 | the title's frame budget in microseconds (`profile::SetFrameBudget`; 0: the display's frame period); written at the start when the title set one, and at each change; the latest wins | 0 |
| `pipeline_combiners` | 64 | the combiner set-up's number (not a names index) | packed analysis: dead stages (bits 0-7), copy-only stages (8-15), texture units the combiners read (16-19), units enabled (20-23), constants read per stage (24-39), final combiner inputs in use (40-47), flags (48-50: fog, secondary colour, per-stage constants), texture shader inputs read (51-54); written as `[low 32 bits, high 32 bits]` | general stages |
| `pipeline_program` | 65 | the program serial's low 32 bits (not a names index) | kind (bits 0-1: 0 ARB, 1 NV, 2 clip-plane variant), attributes read (2-17), outputs written (18-33), constants read (34-41) | slot count |
| `draw_pipeline` | 66 | the combiner set-up's number (not a names index) | program serial low 16 bits (0-15), bytes per vertex (16-23), depth facts (24-31: culling on bit 0, stencil fail op bit 1, 16-bit depth bit 2, title turned it off bit 3), blend (32), alpha test (33), depth write (34), stencil (35), colour write mask (36-39) | the draw's primitive kind (0-3), indexed (4), vertex source (5-6: 0 buffer, 1 client arrays, 2 immediate, 3 display list), vertex program on (7), enabled lights (8-11), texture shader on (12), `GL_ALWAYS` with depth writes on (13) |
| `draw_sampling` | 67 | 0 | 16 bits per texture unit: enabled (0), mipmaps (1), minify filter class (2-3: nearest, linear, mip nearest, mip linear), magnify linear (4), anisotropy log2 (5-6), swizzled (7), compressed (8), texture shader mode class (9-11: none, plain, dependent read, dot product, cull or clip plane, depth replace), taken by a clip plane (12), texture size class (13-15: 1..32, 64, 128, 256, 512, 1024, 2048, 4096); written as `[low 32 bits, high 32 bits]` | units whose stage runs without a texture read (bit n) |
| `target` | 68 | the target's number in the recording (not a names index) | width (0-11), height (12-23), samples code (24-25: 0 one, 1 two, 2 four), colour format code (26-29: 0 none, 1 RGB565, 2 RGB555, 3 RGBA8888, 4 RGB888, 5 RGBA4444, 6 other), depth format code (30-32: 0 none, 1 Z16, 2 Z24S8), flags (33-39: has colour, has depth, has stencil, swizzled power-of-two, colour stand-in, depth tiled, depth compressed), depth source (40-42: 0 none, 1 window, 2 multisampled buffers, 3 renderbuffer, 4 texture), depth tile (43-45), depth compression first tag (46-62), multisample filter nicest (63); written as `[low 32 bits, high 32 bits]` | 0 |
| `draw_geometry` | 69 | 0 | FIFO vertex cache model misses (low 32 bits) and triangles (high 32 bits); written as `[misses, triangles]` | the cache's entries |
| `draw_position` | 70 | 0 | byte offset in the push buffer ring where the draw's first block starts; follows the draw's `DRAW`/pipeline records | 0 |
| `frame_position` | 71 | 0 | put position in the push buffer ring in bytes at the swap | the frame number, low 16 bits |

Details of the value encodings:

- **Packed four-part cycle counts** (`draw_parts`, `draw_setup`): each part is a 16-bit count, clipped at 65 535. In
  `draw_parts` the state-groups count includes the three parts after it; the readers subtract them to show "other state"
  and put what the four miss from `draw`'s total in "rest of the draw call".
- **`draw`**: `cycles` is the whole draw call's CPU time; `elements` is its indices, or vertices without indices. A
  `draw` event is followed by its `draw_parts`, `draw_state` and `draw_setup` events.
- **`draw_gpu` and `draw_picture`**: `drawSequence` is the `sequence` of the `draw` event they describe, not a `names`
  index. `pictureOffset` is the `offset` of the entry in `pictures.items`.
- **`resource_shape`**: the four fields are 16-bit numbers. `format` is the GL internal format for a texture or
  renderbuffer, or a buffer's usage; the readers map the common GL constants to names. A `resource` event is followed by
  its `resource_shape`.
- **`draw_state` bits** (`DrawGroup`): 0 transform, 1 texture matrices, 2 lights, 3 fog, 4 texture stages, 5 combiners,
  6 combiner constants, 7 raster, 8 blend, 9 depth, 10 stencil, 11 scissor, 12 vertex program, 13 program constants,
  14 viewport, 15 other.
- **Call-site labels** (`draw`, `resource_shape`): the host tool resolves the recorded code address to
  `function (file:line)` in title code, else `function (file:line)` in the SDK or another non-library frame, else the
  innermost library frame, and stores that string in `names`. 0 means the event had no address (the SDK's own draw).
- **`file_begin`/`file_end`**: the value is the stack's index in `callStacks` plus 1 (1-based). `file_end`'s path
  name is the same as the matching `file_begin`'s.
- **`block_begin`/`block_end`**: a blocking wait's start and end on the thread that waited; the start's value is the
  stack's index in `callStacks` plus 1, the call site of the wait. `name` is the blocked object's address, not an index
  into `names`; `block_end`'s name and kind match the matching `block_begin`'s. The recorder takes the stack copy only
  when the wait is about to block (an uncontended critical section or a zero-timeout poll writes nothing).
- **`file_offset`**: follows its `file_call_end` on the same thread; the value is the position after the read, write,
  seek or open (from `FilePositionInformation`, or a seek's target position). A file call without one (an overlapped
  transfer, a failed call, an older recorder) has no `offset` in the report.
- **`draw_position`, `frame_position`**: written while recording (`draw_position` only while draws are recorded): the
  push buffer ring's byte offsets at each draw's block start and at each swap, for joining GPU sampler fields (`GpuGet`,
  `GpuPut`) with draws across the whole capture.
- **`pipeline_combiners`, `pipeline_program`, `draw_pipeline`, `draw_sampling`, `target`, `draw_geometry`** (NV2A
  records): the pipeline records are written only while draws are recorded (`--draws`), and only when a set-up or
  program is seen for the first time in a recording or the sampling state changed. `pipeline_combiners`,
  `pipeline_program` and `target` carry their number in `name` rather than an index into `names`; `draw_sampling` and
  `draw_geometry` have no name. `draw_pipeline` follows the draw's `draw_setup`; a draw without one (an older recorder
  or a capture without draws) has no pipeline facts. `target` is written whenever the render target changes while
  recording, with or without `--draws`. `draw_geometry` follows an indexed draw's `draw_pipeline` in a captured frame.
  The host resolves them into the report's `nv2a` key.

## Stacks and code frames

`codeFrames` and `callStacks` are present when the capture resolved code addresses: file calls and blocking waits
record a stack copy, and CPU samples and allocations do when they were captured.

- `codeFrames[i]` is `[function, location, kind]`: two indices into `names` and a number: 0 library/runtime/profiler,
  1 SDK or other non-title code, 2 title code. `location` is `""` or `"file:line"`, relative to `titleFolder` for the
  title's own files, else the file's name.
- `callStacks[i]` is a stack of `codeFrames` indices, innermost first.
- A `file_begin` or `block_begin` event's value is its stack's index plus 1: `callStacks[value - 1]`.
- An entry of `allocations.outstanding` holds the stack's `callStacks` index directly, 0-based.

## `cpuSamples`

| Key | Meaning |
|---|---|
| `hz` | the sampling rate in hertz |
| `words` | stack words the sampler read per sample |
| `scan` | maximum scan entries kept up the stack; 0 without a scan |
| `dropped` | samples the sampler lost |
| `gpu` | with the sampler's `gpu` option (`gpusample=1`): per sample, `[GpuGet, GpuPut, busy]` (`busy` is 1 when the GPU was not idle), or null for a record without the fields |
| `stacks` | stacks of `names` indices, innermost first |
| `frameStacks` | the same stacks as `codeFrames` indices, innermost first; absent in captures from before lines were resolved |
| `samples` | `[time, thread, stackIndex]`: the time-stamp counter, the kernel thread object address, and the index into `stacks` and `frameStacks` |
| `counters` | `--counters` with `--samples`: `events` (the two event names) and `deltas` (`[counter0, counter1]` per sample, in step with `samples`) |
| `levels` | one per sample: 0 title passive, 1 title dispatch or above, 2 kernel passive or APC, 3 kernel dispatch, 4 kernel above dispatch, 5 OXOS extension (from the sampler's Where and IRQL); absent in older captures |
| `mode` | the sampler's mode: `title` (title code only, the default) or `all` (`--sample-idle`, every tick including idle; the view builds sampled CPU rows from these when the capture has no `switches`); absent in older captures |
| `eips` | the instruction pointer of each sample, in step with `samples` (for `xodk profile disassemble`'s per-instruction counts); present later within version 1, absent in older captures |

Special frames are plain `names` entries: `(kernel, passive or APC)`, `(kernel, dispatch)`, `(kernel, above dispatch)`
or `(kernel)` for a stretch in the kernel that the walk skipped (named by the sample's level when `levels` is present),
`(OXOS extension)` for the debugger extension's own code, and `(deeper than the sample)` when the stack went past what
the sample held. At 1 ms sampling the frames are statistical: a sample stands for `1000 / hz` milliseconds.

## `pictures`

```
"pictures": {"format": "RGB565", "items": [[offset, width, height, base64], ...]}
```

Each item is a picture taken after one draw: `offset` is its offset in the console's picture memory (as `draw_picture`
names it), `width` and `height` are its size, and `base64` decodes to `width * height * 2` bytes of little-endian
RGB565 pixels, rows top to bottom as the memory held them. A `draw_picture` event's `upsideDown` is 1 when the rows run
bottom to top (a framebuffer object's) and the readers flip them.

## `allocations`

```
"allocations": {"made": 10, "untracked": 0, "bytesMade": 5000, "records": 100,
                "outstanding": [[bytes, frame, callStacksIndex], ...],
                "churn": [[allocations, bytes, frees, freedBytes, callStacksIndex], ...]}
```

| Key | Meaning |
|---|---|
| `made` | allocations made while recording |
| `untracked` | allocations made while recording that got no tracking record (the table was full) |
| `bytesMade` | bytes those allocations asked for |
| `records` | tracking records (slots) the table held |
| `outstanding` | allocations made while recording and not freed by its end: bytes, the frame they were made in, and the `callStacks` index of their stack |
| `churn` | `--allocations` only: the allocation call-site table (state block version 9), each entry the site's allocations and bytes, the frees and freed bytes of blocks allocated at it, and the `callStacks` index of the site's first stack. The always-on per-frame counts are `COUNT` events named `allocations a frame`, `frees a frame`, `allocated bytes a frame` and `freed bytes a frame`. |

## `memorySnapshots`

```
"memorySnapshots": [{"time": TSC, "snapshot": 1, "frame": 1, "titleImageBytes": ..., "heapUsedBytes": ...,
                     "heapFreeBytes": ..., "heapLargestFreeBytes": ..., "heapFreeBlocks": ...,
                     "gpuHeapUsedBytes": ..., "gpuHeapReservedBytes": ..., "gpuHeapLargestFreeBytes": ...,
                     "gpuHeapAllocations": ..., "gpuHeapRegions": ..., "profilerBytes": ...,
                     "freeMemoryBytes": ..., "totalMemoryBytes": ..., "heapHistogram": [8 counts],
                     "gpuHistogram": [8 counts]}, ...]
```

The recorder's memory map at its first frame of a recording and at each `Snapshot` (`profile::Snapshot()` or the PC's
snapshot request), oldest first, from the state block's memory-snapshot ring. `titleImageBytes` is the title image's
committed pages (`MmQueryStatistics`), `heapUsedBytes`/`heapFreeBytes`/`heapLargestFreeBytes`/`heapFreeBlocks` the C
heap, `gpuHeap*` the GPU heap, `profilerBytes` the recorder's rings and tables, `freeMemoryBytes`/`totalMemoryBytes`
the system's free and total physical memory, and the histograms the counts of free blocks in the eight buckets of
`src/profile/memory_buckets.hpp` (at most 256 B, 1 KB, 4 KB, 16 KB, 64 KB, 256 KB, 1 MB, above). The `snapshot` number
matches the `extra` of the `snapshot` event that inventoried the resources at the same `Snapshot`.

## `threads`

```
"threads": [[thread, name], ...]
"threads": [[thread, name, state, priority, switches, kernelMilliseconds], ...]
```

The first form is what the title gave with `xodk::profile::NameThread`: the kernel thread object address (the same
value as `thread` in events and samples) and the name, at most 27 bytes of UTF-8. The key is present in captures from
titles whose recorder state block is version 4 or later, and absent from older ones.

When the debugger answered `OXOS-THREADS?` (contract C4a, `threads=1`), the host reads the list at the capture's start
and end and stores the second form: `state` (0 fresh, 1 ready, 2 running, 3 standby, 4 ended, 5 waiting), `priority`, the
thread's `switches` and `kernelMilliseconds` over the capture (its `sw` and `ktime` difference; `ktime` counts the
kernel's 1 ms clock ticks). A thread with no `NameThread` name takes its start routine's symbol from the title's
`main.exe` or the kernel's `--kernel-symbols` file, else `thread xxxxxxxx`. Threads named in the title's table but
absent from the debugger's end list have `null` state and priority and zero deltas. The idle thread is first in the
debugger's list.

## `log`

```
"log": [[eventIndex, text], ...]
```

The title's debug output lines (`printf`, `OutputDebugStringA`, `xodk::debug::output::Print`) written while recording,
one entry per line the recorder saw, in order. `eventIndex` is the entry's index in `events` (a `log` event, type 22);
its `time` places the line on the timeline. The recorder keeps the lines' bytes in a 64 KB ring in title memory and the
event's `value` gives a line's position and length there; the host reads the ring and resolves the text. A line the ring
overwrote before the capture read it has empty text. The key is present in captures from titles whose recorder state block
is version 5 or later.

## `switches`

```
"switches": [[time, oldThread, newThread, oldState, waitReason], ...]
"switches": [[time, oldThread, newThread, oldState, waitReason, counter0, counter1], ...]
```

The debugger's thread switch records (contract C4b, `switch=1`), oldest first, from `OXOS-SWITCHES?` while the capture
ran. `time` is the time-stamp counter at the switch; `oldThread` switched out and `newThread` switched in (kernel
thread object addresses, the same values as `thread` in events). `oldState` is the state the old thread was left in: 1
ready (preempted or yielded), 5 waiting, 4 ended, or 2 for the idle thread; `waitReason` is the old thread's wait
reason when it was waiting. With `--counters`, each record also holds the free-running low 32 bits of both hardware
counters at the switch, so the host can subtract other threads' counts from a preempted `XODK_PROFILE_COUNTER_SCOPE`
span. A switch record's running interval is from its `time` to the next record's; the host clamps the timeline to the
capture's event window.

## `consoleLog`

```
"consoleLog": [[time, text], ...]
```

The console's debug output lines (kernel and extension `DbgPrint`/extension logs) written while recording, from
`OXOS-LOGTIMES?` marks in the capture's window (`time` is the mark's time-stamp counter, the same clock as events) and
the `OXOS-LOG?` text at the marks' positions. Lines whose text the title already logged in `log` are left out. The key
is absent when the debugger has no log times (`logtimes=1`), no lines arrived, or the capture read an existing ring.

## Version history

- **Version 1:** the keys and event types above. Keys appearing later without changing an existing meaning stay version 1.
