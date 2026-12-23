# The optimization playbook

Use this when a title misses its frame budget or has a measured bottleneck. It is the loop an agent runs from a
capture to a kept, verified fix. The human guide is `docs/profiler.md`; the readings of every finding are in
`findings.md`; how to read a report is in `../AGENTS.md`, "Profiling an agent can drive itself".

The title's look comes first: it was built with every effect the person wanted. This loop makes that picture fit
the frame. Fixes that change no pixel come first and need no permission. What is left after them goes to the person
as a trade-off they decide ([below](#putting-a-trade-off-to-the-person)).

## Guard rails

- **Capture a title that runs without gdb.** Start it with `make run` (VS Code: Ctrl+F5): a title held for gdb has
  nothing to record. Every title records, one frame a swap: the engines' swaps and `gpu::FinishFrame` end the frames.
- **Agree the target once, in writing.** Ask the person: which scene, which resolution, 60 or 30 fps, and what may
  not change visually. Write it in `build/profiles/target.md` and in `profile_limits.json` in the title's folder, the
  limits `profile check` reads. Every key is optional and an unknown key is an error:

  ```json
  {"budgetMs": 33.3, "maxFrameMs": 40, "p99Ms": 34, "maxOverBudget": 1, "span": {"waves": 6.0}, "counter": {"enemies": 64}}
  ```

  `span` limits a span's inclusive ms a frame and `counter` a counter's last value; `baseline` (a capture's path) and
  `maxRegressionPercent` add a regression check (`docs/profiler/reference/capture_options.md`, "The limits file").
- **The picture stays the same unless the person agrees.** Take a screenshot of the settled scene before changing
  anything; after each change, take the same screenshot and compare. A visible trade-off (fewer particles, lower
  resolution, no reflection, no shadows) is the person's decision, not yours: describe what is lost and the measured
  gain on a console, then ask.
- **Never claim a gain from xemu.** xemu runs on the host PC's CPU and GPU and reports no usable GPU times. It is
  for finding counts and static facts, not speed.
- **One change at a time.** Rebuild only after the root cause is confirmed at a source line; if you cannot say why
  the line has this cost, take the capture the finding asks for before changing code.
- **Measure on a console, compare like with like.** Same options, same scene, same preset before and after. Take
  two more captures when a difference is near the noise floor (5%). Code layout alone shifts copy-bound timings
  between builds: compare interleaved runs (A, B, A, B) and judge the parts the change touches.
- **Stop when done.** Stop when `profile check` passes with the agreed headroom, the first finding costs less than
  about 0.3 ms a frame, or three attempts in a row were reverted. Report the log, captures, what is left and what it
  would take to finish.

## What xemu can and cannot tell you

| Trustworthy in xemu | Not trustworthy in xemu |
|---|---|
| Frame count and structure; spans as names and callers | Frame, CPU, span and swap timings (the host PC's) |
| Draws per frame, state groups sent, parts by name, staged bytes | Per-draw CPU microseconds |
| Pixels written, overdraw, captured frame topology (no GPU time) | GPU time per frame, pass or draw; what-if GPU conclusions |
| Allocation counts, churn, outstanding bytes, memory map blocks and fragmentation | Hardware counters (none in xemu) |
| File call counts, bytes, paths, call sites, seeks | File call milliseconds and hitches |
| Texture formats, sizes, mip levels, creation sites; static pipeline facts | Sampler and audio timing differences |

The tool marks an xemu capture `counts_only` and never raises a timing finding from it. Use xemu to prepare a title
and find structural problems, then verify on a console.

## The loop

1. **Agree the target.** The frame rate is the person's choice (60, 50 for PAL, 30, or 1080i at 30), so ask, then
   set it in the title with `xodk::profile::SetFrameBudget(ms)` so every capture carries it, or pass `--budget 30fps`
   to each command. Check the report's `frames.budgetSource`. Write `build/profiles/target.md` and
   `profile_limits.json` as above. If there is no console this session, say that findings are structural or
   count-only and stop before claiming speed.
2. **Make it measurable** (`measurable_title.md`): ready line, fixed scene, runtime switch, pad script, screenshot,
   budget. Keep the title running for the session; a rebuild needs a fresh capture.
3. **Baseline.** Take three captures with the same preset:
   `bin/xodk profile capture HOST --for quick --out build/profiles/base1.xprof` (and `base2`, `base3`). Run
   `profile report --json --summary` on each. If the frame averages differ by more than 5%, fix repeatability first:
   frozen scene, no screenshots during the capture, no debugger stops. Keep a screenshot of the scene. A title with
   AI players or physics needs a recorded run it can replay (0.3 to 0.4 fps apart between runs in the Quake3 port);
   take a second screenshot after the capture, to prove the scene was still the one measured. A person who
   profiles from VS Code uses the **XODK: Profiler** form, which shows the `bin/xodk profile` command it runs: ask
   for that command to repeat their capture exactly.
4. **Diagnose.** Take a preset capture, or let the tool pick its follow-up:
   `bin/xodk profile auto HOST --symbols build/bin/main.exe --json --summary`. Read in this order: capture quality
   (lost events, cut stacks, omitted features, xemu), the verdict and bottleneck, then the findings. Take the first
   performance finding. If the data it needs is missing, take the capture in its `captureMore` field before going on.
5. **Confirm at the line.** Open the file and line named in `where`. Say in one sentence why this line costs this
   time (for example: "one libm call per vertex fills the CPU", "state is rebound for every crate"). If you cannot,
   read the feature page in `findings.md` and take the confirming capture (`--draws`, `--frame`, `--for counters`,
   `--for memory`, `whatif`) before changing anything.
6. **Choose the fix** from `findings.md`, cheapest first: a constant or a loop bound, a cached value, a buffer
   object, a state sort, a texture format, a shorter program, a narrower lock, a preload. Prefer the measured
   recipes in `PERFORMANCE.md`. If the fix changes what the player sees, ask the person first.
7. **Change one thing.** Rebuild, start the same scene, capture `after.xprof` with the same preset and options.
   Keep the screenshot comparison.
8. **Judge.** Run `profile compare before.xprof after.xprof --expect <rule> --fail-on-regression` (the targeted
   metric must improve beyond noise; the flag fails when the frame average, the longest frame, the GPU average, a
   GPU pass or the lowest free memory regresses), and `profile check after.xprof` against the agreed limits. If it
   improved beyond noise and the picture matches: keep, commit the title change, and record the row. Otherwise
   revert and record why.
9. **Log.** Add one row to `build/profiles/optimization_log.md`: finding id, file:line, change, before, after,
   kept or reverted, capture names. Keep the capture files beside it.
10. **Repeat** from step 4 until the stop condition holds, then report: the log, the before/after captures, the
    remaining findings ranked by cost, and what each would cost to fix. Never report a gain without a console
    comparison.

## Putting a trade-off to the person

When the fixes that change no pixel are done and the frame still runs over, do not cut anything. Bring the person
a short list, the smallest picture loss first (`docs/effects.md`, "Quality tiers at 720p", and the table in
`../AGENTS.md`, "Choices that change the picture"). For each option:

1. **Measure it first** on a console: a run-time switch in the title and one capture each way, or `profile whatif`
   for a part of the draw state. A figure from another title is a guide, never the gain to quote.
2. **Show it:** two console screenshots of the same scene, with and without.
3. **Say it in one line:** what changes on screen, the measured gain in ms a frame, and what the frame still
   misses after it. For example: "Shadow map at 256 x 256: edges a little softer up close (shadow_512.png,
   shadow_256.png), 1.2 ms saved, frame at 17.4 of 16.7 ms."
4. **Offer the other ways out too:** a steady 30 fps with everything kept, or a lower resolution.

Apply only what they pick, keep each option on its switch until they have seen it on their TV, and write the
choices in `build/profiles/target.md`.

## Choosing the next capture

| Question | Command |
|---|---|
| Is the frame over budget, and which thread or GPU? | `--for quick` or `profile auto` |
| Which span or function, which line? | `--for cpu` (or `--for draws` if draw submission is suspected) |
| Cache misses, branches, stalls, float assists? | `--for counters` (other presets: `--counters branches`, `stalls` or `float`) |
| Which draw or state group? | `--for draws` |
| Which GPU draw, overdraw or pass? | `--for gpu`, then `profile whatif` for the cost of one part |
| Leak, churn, fragmentation, textures? | `--for memory` |
| A rare hitch or long run? | `--for hitch` or `--stream`; `profile live` to watch |
| Another tool's view of the CPU samples? | `profile export FILE --format FORMAT`: `chrome`, `speedscope` or `folded` |

## Traps

- **Noise:** differences under 5% are run-to-run noise; take two more captures. Different options have different
  overheads; never compare a `quick` capture with a `draws` capture.
- **Ring overflow:** a finding `ring_overflowed` prints first and `verdict.trust` is `reduced`. Shorten, use
  `--stream`, or raise `--ring-bytes`; do not rank findings from an incomplete capture.
- **Events out of time:** `events_out_of_time` means the events and the CPU samples or switches are from different
  recordings, so nothing lines up. Take the capture again; do not rank findings from it.
- **Truncated stacks:** `stacks_truncated` undercounts inclusive time above the cut. Take the capture with the depth
  it asks for; rank by self time and draw records for draw costs.
- **No GPU times:** GPU frame and pass times exist only while the title runs the frame statistics
  (`gl::CreateFrameStatistics`, `BeginFrame`/`EndFrame`, `gl::BeginPass`); a capture without them prints
  `gpu: no frame or pass times`. The GPU's timer works on retail consoles and debug kits alike (checked on a 1.6 and
  a debug kit); only xemu gives 0. When one console shows none, the title did not start them there: check its settings saved on that console before suspecting the console or the SDK.
- **No CPU samples:** a capture with 0 samples and a warning that the console's sampler had no memory for its ring
  means the title left under 256 KB free. Free memory or capture a lighter scene; do not rank CPU findings from it.
- **The measured frame:** `--for gpu` (or `--frame`) measures one frame draw by draw and paces it, so that frame
  is long and some of its draws run slower than usual. The report names it in `frames.measured`, leaves it out of
  the average and the over-budget count, and gives a draw its `typicalGpuMilliseconds` where the two differ: quote
  the typical time. `--pictures` alone also makes one frame long; ignore its duration.
- **A per-pixel NV2A finding on a small draw:** combiner, texture and filter findings are paid per pixel. A call
  site in `sites[]` with the note `not counted` is bound by its vertex work: fix `nv2a_heavy_vertex_load` there.
- **A what-if is a measurement, not a fix:** `profile whatif` shows what a part of the draw state costs (one
  combiner stage, tiny textures, anisotropy off). What it switched off is the picture; cutting it is a trade-off.
- **The capture's end:** a long frame at the very end belongs to reading the capture, not the title.
- **Different consoles or modes:** GPU times depend on the console and display mode; compare on one console.
- **Copy-bound code:** layout changes move timings between builds by up to 20%; compare interleaved runs and judge
  the parts the change touches.
- **False root cause:** an SDK line in `where` means the title calls that SDK function; find the title caller in
  the stack and fix the call, not the SDK.

## Finding ids at a glance

`findings.md` has every id with its meaning, confirmation, fixes in order, metric and sample. The groups are:
capture quality (`ring_overflowed`, `events_out_of_time`, `stacks_truncated`, `timings_from_xemu`,
`symbols_mismatch`, `feature_missing`); frame and bottleneck (`over_budget`, `hitches`, `headroom`, `cpu_bound`,
`gpu_bound`, `push_buffer_waits`, `staging_waits`); CPU and threads (`span_dominates`, `hot_function`, `hot_line`,
`kernel_time`, `worker_thread_load`, `lock_contention`, `preempted_span`, `sleep_in_frame`); draw submission
(`immediate_mode_draws`, `state_resent_per_draw`, `combiner_setups_built`, `client_arrays_staged`); GPU (`overdraw`,
`costly_draw_few_pixels`, `full_screen_passes`, and the `nv2a_*` pipeline findings); memory (`leak`,
`allocation_churn`, `fragmentation`, `uncompressed_textures`, `textures_without_mipmaps`); file I/O
(`file_io_in_frame`, `small_reads`, `long_seeks`); audio (`software_mixing_cost`, `stream_underruns`); hardware
counters (`cache_misses`, `branch_mispredictions`, `float_assists`, `partial_register_stalls`).

## Fixes by symptom

| Symptom | First place to look in PERFORMANCE.md | Samples |
|---|---|---|
| CPU-bound frame, one span or function | section 8; section 5 when the time is in sending draws | `perf_profiler/cpu_hot_function`, `draw_calls` |
| Too many draws or state changes | sections 5 and 6 | `perf_profiler/draw_calls` |
| GPU-bound frame, fill or overdraw | sections 2 and 4 | `perf_profiler/gpu_overdraw` |
| GPU cost from combiners, vertex program or filtering | sections 4 and 7 | `perf_profiler/nv2a_pipeline` |
| Worker thread starving the title or audio | sections 8 and 10 | `perf_profiler/audio_thread` |
| Stutter from file reads or loading | sections 3 and 8 | `perf_profiler/file_stalls` |
| Memory growth, fragmentation or texture memory | sections 7 and 11 | `perf_profiler/memory` |
| Cache misses in a hot loop | sections 1 and 8 | `perf_profiler/cache_misses` |

Read `PERFORMANCE.md` section 1 first for the measurement rules; section 9, the NV2A's hardware rules, applies to
every title.
