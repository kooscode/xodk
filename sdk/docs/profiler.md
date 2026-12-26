# The XODK profiler

## What a profiler is

A game builds each frame in a fixed time, its frame budget, which the game chooses: 16.7 ms at 60 fps, 20 ms at
PAL's 50 fps, 33.3 ms at 30 fps. A frame that takes longer is late, and the game stutters. A profiler records what
the console did in those milliseconds on a timeline, so you see where the time went.

For every recording, which it calls a capture, the XODK profiler gives you:

- **A verdict:** is the frame on budget, and if not, is the CPU or the GPU the limit.
- **Findings:** what costs the time, by severity and then milliseconds a frame, each with a source line and a fix.
- **A view:** the capture drawn on a timeline in VS Code, so you can confirm the finding with your own eyes.

![The profile view](images/profiler_view.png)

Time runs left to right. Each row is one kind of record:

1. **frames:** one bar for each frame. Green is on budget, yellow is late, red is more than two budgets.
2. **GPU:** when the GPU was busy, and how much work was queued for it.
3. **spans:** the named parts of your frame, such as `waves` or `ui`, on each thread's own track.
4. **CPU:** one row for each thread, with a bar where that thread had the CPU. **CPU idle** has a bar where no
   thread had work, so every thread was waiting.
5. **interrupts and Log:** time taken from the title by interrupts, and the title's log lines.
6. **memory:** free memory, heap use and allocations a frame.
7. **counters:** per-frame numbers such as bytes sent to the GPU, and any counter your title publishes.

Zoom with the wheel or W and S, pan with A and D, press 0 for the whole capture and N for the slowest frame.
Hover anything for its numbers. Click a span, file call, flame bar, card or call site to open its source line.

## Before you start

- **A console** running OXOS 0.6.11 or later with its debugger on. [Debugging](debugging.md) sets up both it
  and the VS Code extension.
- **`HOST`** is the console's name or IP address. `make profile` uses `oxos-gdb.local` unless `XODK_CONSOLE` names
  another.
- **`bin/xodk`** is the SDK's tool. From a sample's folder its path is `../../../bin/xodk`.

## How you use it

Every problem is worked the same way. Each [sample](../samples/perf_profiler/README.md) walks these six steps on a
real problem, with pictures.

1. **See the problem.** Run the title on a console: `make run`.
2. **Capture it.** In the title folder, `make profile` records five seconds and prints the report. To choose what is
   recorded, name a preset: `make profile FOR=cpu`, or without make:

   ```sh
   bin/xodk profile capture HOST --for cpu --symbols build/bin/main.exe --out build/profiles/before.xprof
   ```

   In VS Code, start the title with Ctrl+F5, then in **XODK: Profiler** pick the run, console, budget and what to
   record, and press Start.

3. **Read the verdict.** The first lines of the report say whether the frame is late and name the first finding
   (call site shortened here):

   ```text
   Verdict: OVER BUDGET, CPU-bound. 34.4 ms average against 16.7 ms, 175 of 175 frames over.
   Findings (ms a frame they cost):
     1. 23.23 ms  MEDIUM  UpdateWaves (main.cpp:99) carries 67% of the thread's samples
   ```

4. **Find the cause.** Open the `.xprof` file in VS Code: the same verdict and findings, over the timeline. Follow
   the finding to its frames, and click through to its line.
5. **Fix it,** one change at a time.
6. **Prove the fix.** Capture again as `after.xprof` and compare the two:

   ```sh
   bin/xodk profile compare build/profiles/before.xprof build/profiles/after.xprof --expect "span:waves<15ms"
   ```

A capture records only what its preset asks for:

| Preset | Records | Use it when |
|---|---|---|
| `quick` | frames, spans, GPU passes, memory, file calls | first look: is the frame late, and where |
| `cpu` | CPU samples as well | you need the function or the line |
| `draws` | a record for each draw call as well | the CPU is busy feeding the GPU |
| `gpu` | one frame measured draw by draw as well | the GPU is the limit |
| `memory` | allocation call sites as well | memory shrinks or runs out |
| `hitch` | waits for a frame over 25 ms, then records it | a stutter that comes and goes |
| `counters` | Pentium III hardware counters as well | the code is slow with no slow call in it |

`bin/xodk profile auto HOST --symbols build/bin/main.exe` takes a quick capture and then the follow-up capture its
verdict calls for.

Measure speed on a console. xemu's timings are your PC's, so its captures give counts, bytes and pixels, not times.

## Tools and features

| You see | Use | Sample |
|---|---|---|
| The frame rate is low | [Frame timeline](#frame-timeline), then [Spans](#spans) | every sample |
| One part of the frame is slow | [CPU sampling](#cpu-sampling) | [cpu_hot_function](../samples/perf_profiler/cpu_hot_function/README.md) |
| The code is slow and calls nothing slow | [Hardware counters](#hardware-counters) | [cache_misses](../samples/perf_profiler/cache_misses/README.md) |
| The CPU is busy drawing | [Draw calls](#draw-calls) | [draw_calls](../samples/perf_profiler/draw_calls/README.md) |
| The CPU waits and the GPU is busy | [GPU frame](#gpu-frame) | [gpu_overdraw](../samples/perf_profiler/gpu_overdraw/README.md) |
| A draw is expensive on the GPU | [NV2A pipeline](#nv2a-pipeline), [What-if](#what-if) | [nv2a_pipeline](../samples/perf_profiler/nv2a_pipeline/README.md) |
| A stutter every few seconds | [File I/O and hitches](#file-io-and-hitches) | [file_stalls](../samples/perf_profiler/file_stalls/README.md) |
| The sound breaks up | [Threads and waits](#threads-and-waits), [Audio](#audio) | [audio_thread](../samples/perf_profiler/audio_thread/README.md) |
| Memory runs out | [Memory](#memory) | [memory](../samples/perf_profiler/memory/README.md) |
| Did the fix work | [Compare and check](#compare-and-check) | every sample, step 6 |

### Verdict and findings

Every report, and every capture opened in VS Code, starts with the verdict, a trust line that says whether the
capture is complete, and the findings: the most severe first, then by cost. Each names a call site and a fix; click
the site to open it. A title within budget can still leak memory or break up its sound: the next step then names
that finding.
[The findings table](profiler/findings.md) explains each one.

### Frame timeline

The frames row shows how long each frame took against the budget. A solid red row is a title that is always late.
A green row with a few yellow bars is a stutter. Press N to jump to the slowest frame and read what is under it.

The budget is your title's target. Set it in the title with `xodk::profile::SetFrameBudget(33.3f);`, which goes into
every capture, or give it to any command: `--budget 30fps`, `--budget 20`. Without either, it is the display's frame
period (16.7 ms at 60 Hz, 20 ms at 50 Hz). The report says where its budget came from. In VS Code, set it in the
Profiler form before a run, or with **Frame budget** in the view after.

Capture with `--for quick`. Every sample starts on this row.

### Spans

A span is a named stretch of your code. `XODK_PROFILE_SCOPE("waves");` at the top of a block records when the block
starts and ends. The widest span is the slow part. Spans are cheap enough to keep.

Capture with `--for quick`. Sample: [cpu_hot_function](../samples/perf_profiler/cpu_hot_function/README.md).

### CPU sampling

A thousand times a second the profiler notes which function the CPU is in and how it got there. The flame graph
draws the result: each bar is a function, its width is its time, and the bars under it are the functions it calls.
The widest bar with nothing wide under it is the hot spot. Click it for the source line.

![Timeline and flame graph of a hot function](../samples/perf_profiler/cpu_hot_function/view_before.png)

Capture with `--for cpu`. Sample: [cpu_hot_function](../samples/perf_profiler/cpu_hot_function/README.md).

### Hardware counters

The Pentium III can count events inside itself: cache lines fetched from memory, mispredicted branches, stalls.
The profiler samples two of these counters with the CPU and charges them to spans, functions and lines. Use it when
CPU sampling points at a plain loop: the counters say whether the loop is waiting for memory.

![Timeline and flame graph of a loop that waits for memory](../samples/perf_profiler/cache_misses/view_before.png)

Capture with `--for counters`. `--counters branches`, `ipc`, `stalls`, `float` or `bus` picks another pair. Needs a
console. Sample: [cache_misses](../samples/perf_profiler/cache_misses/README.md).

### Threads and waits

Each thread has its own span track and a CPU row that shows when it had the CPU. A solid row is a thread that never
rests. A broken row is a thread that keeps waiting, and the waits table says for what: a lock, a sleep, the disc.

![An audio thread that never rests](../samples/perf_profiler/audio_thread/view_before.png)

Capture with `--for quick`, or `--for cpu` to get the line. Sample:
[audio_thread](../samples/perf_profiler/audio_thread/README.md).

### Draw calls

Every draw call costs CPU time before the GPU sees it. Each draw is recorded with its call site, vertices and
state, and drawn as a tick under its span. A solid comb of ticks is too many small draws. The fix is fewer,
larger draws from a buffer.

![Hundreds of draws inside one span](../samples/perf_profiler/draw_calls/view_before.png)

Capture with `--for draws`. Sample: [draw_calls](../samples/perf_profiler/draw_calls/README.md).

### GPU frame

The GPU row shows when the GPU is busy. If it is busy for the whole frame while the CPU sits in `swap`, the title is
GPU-bound. `--for gpu` then measures one frame draw by draw: GPU time and pixels written for each draw, and overdraw,
the number of times the average pixel is written. Overdraw above 3 is worth fixing.

The profiler paces that frame, so the verdict leaves it out and the frames row draws it hatched grey. A draw it
slowed is given its typical time, with the measured one beside it.

![A GPU-bound frame that writes each pixel 38 times](../samples/perf_profiler/gpu_overdraw/view_before.png)

Capture with `--for gpu`. GPU times need a console. Sample:
[gpu_overdraw](../samples/perf_profiler/gpu_overdraw/README.md).

### NV2A pipeline

The NV2A pipeline panel draws what each call site asks of the GPU, stage by stage: the vertices and the length of
the vertex program, the four texture units and their filtering, the eight register combiner stages, and the blending
and depth settings. Anything the profiler has a finding for is red: combiner stages whose result is never used, a
long vertex program over many vertices, anisotropic filtering, a texture that is bound and never read.

![The NV2A pipeline panel, one card for each call site](../samples/perf_profiler/nv2a_pipeline/view_before.png)

An NV2A finding lists every call site that carries it, costliest first. Per-pixel findings skip draws that cover
little of the screen.

Capture with `--for gpu`. Sample: [nv2a_pipeline](../samples/perf_profiler/nv2a_pipeline/README.md).

### What-if

What-if answers "would it help?" before you write the fix. While the title runs, it turns one part of the draws
down at a time (tiny textures, one combiner stage, anisotropy off and more) and measures the frame with and without
it. It reports a saving only when it is larger than the frame's normal spread.

```sh
bin/xodk profile whatif HOST --symbols build/bin/main.exe
```

Needs a console and a scene that holds still. In VS Code, choose What-if in the Profiler form. Sample:
[nv2a_pipeline](../samples/perf_profiler/nv2a_pipeline/README.md).

### Memory

The console has 64 MB and no swap file. The memory rows show free memory, heap use and the bytes allocated and freed
each frame, and a pie chart shows what holds the memory at the end of the capture. With `--for memory` the report
also lists every allocation that was made and never freed, by call site, and the largest textures and buffers.

![Free memory falling one step a second](../samples/perf_profiler/memory/view_before.png)

Capture with `--for memory`. Sample: [memory](../samples/perf_profiler/memory/README.md).

### File I/O and hitches

Every file call is recorded with its path, size, time and call site, and drawn as a stripe under the span that made
it. A long frame full of stripes is a load running inside the game loop. For a stutter that is hard to catch,
`--for hitch` waits for a frame over 25 ms, or over one and a half budgets with `--budget`, and records it.

![One long frame with 256 file calls in it](../samples/perf_profiler/file_stalls/view_before.png)

Capture with `--for quick` or `--for hitch`. Sample: [file_stalls](../samples/perf_profiler/file_stalls/README.md).

### Audio

The Audio row plots the active voices, how many milliseconds of sound are buffered and the load on the audio DSP.
A red mark is the stream running dry, which you hear as a click. The report also charges software mixing to its own
span, so you see what the audio callback costs.

Capture with `--for quick`. Sample: [audio_thread](../samples/perf_profiler/audio_thread/README.md).

### Compare and check

`profile compare` puts two captures side by side and says what improved and what got worse. `--expect` turns the
goal into a test, and `--fail-on-regression` fails when frame time, GPU time or free memory got worse. In VS Code,
**Compare with…** does the same in the view.

![The same title after the fix](../samples/perf_profiler/cpu_hot_function/view_after.png)

```text
frames average: 34.41 ms -> 16.67 ms  (-52%)  improved
spans  waves:   27.45 ms ->  5.22 ms  (-81%)  improved
```

`bin/xodk profile check after.xprof` fails a build when a frame is over budget, or breaks a limit such as
`--max-frame-ms`. Limits can also live in a `profile_limits.json` file beside the title; its keys are in
[capture options](profiler/reference/capture_options.md#the-limits-file).

### Live view and export

`bin/xodk profile live HOST --symbols build/bin/main.exe`, or Live in the Profiler form, follows a running title.

`bin/xodk profile export before.xprof --format chrome --out trace.json` writes a capture for another tool. The
formats are `chrome`, `speedscope` and `folded`.

## Reference

- [Findings](profiler/findings.md): every finding, what it means and how to fix it.
- [Capture options](profiler/reference/capture_options.md): every command and option.
- [Report JSON](profiler/reference/report_json.md): the report's keys, for scripts and agents.
- [Messages](profiler/reference/messages.md): what the tool's warnings and errors mean.
- [Overhead and limits](profiler/reference/overhead_and_limits.md): what recording costs.
- [Capture format](profiler/reference/capture_format.md) and [internals](profiler/reference/internals.md).

The pictures here and in the samples are drawn by the profile view's own code from each sample's shipped
captures; captions and numbered circles are drawn on afterwards.
