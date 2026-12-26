# Capture options

`bin/xodk profile capture HOST` starts recording in the running title, waits, reads the recording through the
debugger and writes a `.xprof` file. `HOST` is the debugger as `HOST[:PORT]`, or `XODK_CONSOLE` from the capture
environment. Every option below is in the tool's help; `--for` selects a preset and explicit options win over it.
In VS Code, the **XODK: Profiler** form has a field for each option below (its file field stands in for `--label`)
and shows the command its choices make.

## Common

| Option | What it does | Needs |
|---|---|---|
| `debugger` | Debugger `HOST[:PORT]`; default from the environment or `local.mk`. | Debugger answering. |
| `--for PRESET` | Preset: `quick`, `cpu`, `draws`, `gpu`, `memory`, `hitch`, `counters`; default `quick`. | What the preset records. |
| `--seconds SECONDS` | Recording length; default from the preset, else 5. With `--trigger-frame-ms`, seconds of CPU samples kept while waiting. | Time only. |
| `--symbols MAIN_EXE` | The running title's `main.exe`; default `build/bin/main.exe`. | Matching running build. |
| `--kernel-symbols OXOSKRNL_ELF` | Name kernel functions from the console's `oxoskrnl.elf`; default from `XODK_KERNEL_SYMBOLS`. | Kernel symbols and CPU samples. |
| `--label NAME` | Write `build/profiles/NAME.xprof` when `--out` is empty. | None. |
| `--out FILE` | Capture file; default `build/profiles/NAME.xprof` with `--label`, else `build/profiles/profile-DATE-TIME.xprof`. | A writable path. |
| `--budget MS\|FPS` | The frame budget the frames are judged against: the title's own target, as milliseconds (`33.3`, `33.3ms`) or a frame rate (`30fps`, `50hz`). Default: the title's `profile::SetFrameBudget`, else the display's frame period. `--budget-ms` is the same option. Also on `auto`, `report`, `live`, `compare` and `check`. | None. |
| `--help` | Print help. | None. |

## What to record

| Option | What it does | Needs |
|---|---|---|
| `--draws` | Record each OpenGL draw's CPU parts, state sent, staging bytes, call site and NV2A pipeline facts. Costs about 1.7 µs a draw on a 1.4. | OpenGL title; debugger memory reads for the capture. |
| `--samples [HZ]` | Sample stacks at HZ a second (1000 by default); adds call tree, flame graph, source lines and, where supported, GPU fields. Costs about 2% of CPU. | Current OXOS debugger; `main.exe` unwind and line tables. |
| `--allocations` | Record heap allocation call sites and outstanding blocks; 512-byte stack slot per allocation and free, 4 MB of heap. | Recorder with allocation records; rebuild the title if older. |
| `--counters PRESET\|EVENT,EVENT` | Two Pentium III hardware counters on frames, counter scopes and samples; presets `cache`, `branches`, `ipc`, `stalls`, `float`, `bus`. | Console with counters and current OXOS debugger; `xodk doctor` shows support. |
| `--frame [N\|after-trigger]` | Capture one frame draw by draw: per-draw GPU time and pixels, overdraw; N is the Nth frame or the frame after the trigger's slow frame. Default 1. | A console for GPU time and current OXOS debugger; turns draw records on. |
| `--pictures` | Small picture after each draw of one captured frame for frame replay. Slow by design. | Current OXOS debugger; recorder state block version 2 or later. |

## Long captures and hitches

| Option | What it does | Needs |
|---|---|---|
| `--stream` | Fetch events while the title runs so a capture can exceed the ring; unfetched stretches appear in `gaps`. | Current OXOS debugger; recorder state block version 7 or later. |
| `--from-ring` | Read what the ring holds without starting a recording. Conflicts with `--stream`, `--trigger-frame-ms`, `--samples` and `--counters`. | Title that recorded already. |
| `--trigger-frame-ms MS` | Wait for a frame longer than MS, record after-frames more, then freeze the ring. | Current OXOS debugger; recorder state block version 6 or later. |
| `--keep-recording` | Leave the title recording after the capture. | None. |

## Limits

| Option | What it does | Needs |
|---|---|---|
| `--max-frame-ms MS` | Fail when the longest frame is over MS. | Used by `profile check`. |
| `--p99-ms MS` | Fail when p99 frame time is over MS. | Used by `profile check`. |
| `--max-over-budget N` | Fail when more than N frames are over budget. | Used by `profile check`. |
| `--span NAME=MS` | Fail when span NAME's inclusive time a frame is over MS; repeatable. | Used by `profile check`. |
| `--counter NAME=VALUE` | Fail when counter NAME's last value is over VALUE; repeatable. | Used by `profile check`. |

## Troubleshooting

| Option | What it does | Needs |
|---|---|---|
| `--walk-report FILE` | Write where and why each short stack walk stopped, as JSON. | CPU samples. |
| `--raw-samples FILE` | Write the sampler's records as they came, as JSON. | CPU samples. |

## Tuning (rarely needed)

| Option | What it does | Needs |
|---|---|---|
| `--sample-idle` | Sampler mode all: sample every tick including idle, for the CPU rows and GPU lane tables. | CPU samples. |
| `--sample-depth KB` | Starting scan depth up to 64 KB; the host raises it when over 5% of first-second samples are cut. | Current OXOS debugger with scan depth. |
| `--sample-words WORDS` | Stack words a sample (up to 128; 16 with a scan, 64 without). | CPU samples. |
| `--sample-scan N` | Keep up to N words found further up the stack, for whole stacks; 0: none. | CPU samples. |
| `--frame-draws N` | Most draws a captured frame measures, 1 to 8191; default 8191. | `--frame`. |
| `--ring-bytes N` | Ring size when the capture starts recording; default 2 MB. | Recorder allocation at start. |
| `--after-frames N` | Frames recorded after the trigger's slow frame before freezing; default 2. | `--trigger-frame-ms`. |
| `--timeout SECONDS` | Seconds to wait for the slow frame with `--trigger-frame-ms`; default 30. | `--trigger-frame-ms`. |

## Presets

| Preset | Seconds | Options |
|---|---|---|
| `quick` | 5 | frames, spans, waits, memory and file counters |
| `cpu` | 5 | `--samples 1000` |
| `draws` | 2 | `--draws --samples 1000` |
| `gpu` | 3 | `--frame 1` |
| `memory` | 8 | `--allocations` |
| `hitch` | 3 | `--frame after-trigger --trigger-frame-ms 25 --samples 1000`; with `--budget`, the trigger is one and a half budgets |
| `counters` | 5 | `--counters cache --samples 1000` |

## Other profile commands

| Command | What it does |
|---|---|
| `profile report FILE [--json] [--summary]` | Text report, full JSON, or short JSON summary. |
| `profile auto HOST [--for PRESET] [--symbols FILE] [--json] [--summary]` | Quick capture, classify, follow-up capture, one report. |
| `profile features HOST` | The debugger's feature list as JSON. |
| `profile compare BEFORE AFTER [--json] [--expect RULE] [--fail-on-regression]` | Side-by-side measures with a verdict and optional checks; multiple captures with `--`. `--fail-on-regression` exits 1 when a key measure regressed beyond noise. |
| `profile check FILE [limits] [--limits FILE] [--baseline BEFORE] [--max-regression PERCENT]` | Pass or fail against limits (default: one frame over budget); `--baseline` fails when a key measure regressed beyond `--max-regression`; exit 1 on failure. |
| `profile export FILE --format chrome\|speedscope\|folded [--out FILE]` | Export trace or stacks. |
| `profile disassemble FILE --function NAME [--symbols FILE] [--json]` | Disassemble a function with samples and counter deltas. |
| `profile pictures FILE FOLDER` | Write frame replay pictures as PNG. |
| `profile live HOST --symbols FILE [--json-lines]` | Follow a running title's frames and spans. |
| `profile whatif HOST --symbols FILE [--frames N] [--site FILE:LINE] [--json] [SWITCHES]` | Measure what-if switches on the GPU. |
| `profile counters` | List hardware counter events and presets. |

The key measures of `--fail-on-regression` and `--baseline` are the frame average, the longest frame and the GPU
average (each by 0.5 ms or more), a GPU pass more than 1 ms slower, and the lowest free memory. A row that is in one
capture only, such as a GPU pass the fix removed or renamed, is not judged.

## The limits file

`profile check` reads `profile_limits.json` from the title's folder, else from the current folder, or the file
`--limits` names. An option on the command line overrides the same limit in the file; `--span` and `--counter` add to
the file's. Every key is optional, and an unknown key is an error.

| Key | Value | Same as |
|---|---|---|
| `budgetMs` | Frame budget in milliseconds. | `--budget` |
| `maxFrameMs` | Longest frame allowed, in milliseconds. | `--max-frame-ms` |
| `p99Ms` | 99th-percentile frame allowed, in milliseconds. | `--p99-ms` |
| `maxOverBudget` | Frames allowed over budget. | `--max-over-budget` |
| `span` | Object of span name to inclusive milliseconds a frame, or a list of `NAME=MS`. | `--span` |
| `counter` | Object of counter name to its highest last value, or a list of `NAME=VALUE`. | `--counter` |
| `baseline` | Path of a before capture, absolute or relative to the limits file. | `--baseline` |
| `maxRegressionPercent` | Regression allowed against the baseline; 5 without it. | `--max-regression` |

```json
{"budgetMs": 33.3, "maxFrameMs": 40, "p99Ms": 34, "maxOverBudget": 1, "span": {"waves": 6.0}, "counter": {"enemies": 64}}
```

## What each option needs

| Option | Title | Console debugger |
|---|---|---|
| always | Built with XODK's profiler (`xodk_profile_state` in `main.exe`). | Any `oxos_gdb` that reads memory. |
| `--draws`, `--frame` | XODK's OpenGL engine. | Memory reads. |
| `--pictures`, `--allocations` | Recorder state block version 2 or 3 or later. | Memory reads. |
| `--samples` | `main.exe` unwind and line tables. | Current OXOS debugger (`OXOS-SAMPLE`). |
| GPU fields with `--samples` | Recorder state block version 12; `DRAW_POSITION` and `FRAME_POSITION` with `--draws`. | Current OXOS debugger with GPU sampling. |
| `--counters` | Recorder with `FRAME_COUNTERS`, `SCOPE_COUNTERS` and `XODK_PROFILE_COUNTER_SCOPE`. | Current OXOS debugger and working console counters. |
| `--trigger-frame-ms`, `--stream`, live view | Recorder state block version 6 or 7 or later. | Current OXOS debugger. |
| `whatif` | Recorder state block version 11 or later and OpenGL what-if switches. | Current OXOS debugger; GPU time for a conclusion. |
| Thread table and switches | The profiler's state block. | Current OXOS debugger; switches need the kernel's switch hook. |
| Memory map, console log lines | Recorder state block version 9 or later. | Current OXOS debugger; kernel memory and log times where supported. |

xemu supports every option except hardware counters: its `--samples` cover the host CPU, its frame GPU time is 0,
and its memory comes from xemu's own debugger extension. A capture older than the option's recorder version is
refused with a message naming the reason; rebuild the title with the current XODK.
