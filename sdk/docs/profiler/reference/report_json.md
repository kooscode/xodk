# Report JSON

`bin/xodk profile report FILE --json` prints one JSON object; `--json --summary` prints the short form
(`reportVersion`, title, console, seconds, `verdict`, `captureQuality`, `findings` (the top five and `totalFindings`),
`frames`, `topSpans`, `topFunctions` and `topLines`). Times are milliseconds unless a key says otherwise. `profile_report_data` in
`bin/xodk` (`tools/xodk/xodk.py` in XODK's source) builds it; the capture file's own format is in [capture_format](capture_format.md).

## Top level

| Key | Unit | Meaning |
|---|---|---|
| `reportVersion` | integer | Report schema version; 1. |
| `title`, `console` | string | Running title and console name. |
| `seconds` | seconds | Recorded length. |
| `threads` | count | Threads seen. |
| `capturedWith` | list | Options inferred or recorded: draws, samples, frame, pictures, allocations, counters, trigger, stream. |
| `verdict` | object | Status, bottleneck, trust and next step; see Verdict. |
| `captureQuality` | object | Trust level, problems, lost events, stack cuts, xemu flag and omitted features. |
| `findings` | list | Capture-quality findings first, then performance findings by severity and, within one severity, by cost; see Findings. |
| `frames` | object | Frame timing; see Frames. |
| `spans`, `waits` | object | Named span and wait totals by name; see Spans and waits. |
| `gpu` | object | GPU frames and passes; see GPU. |
| `counters`, `marks` | object | Count series (`lowest`, `highest`, `last`) and event counts. |
| `blocks` | object | Blocking waits: `count`, `milliseconds`, `longest`, `byKind`, `bySite`, `byObject`, `byThread`. |
| `switches` | object | Thread switches: `count`, `cpu`, `preemptions`, `ready`. |
| `threadsTable` | list | Thread state, priority, switches and `kernelMilliseconds`. |
| `overwritten`, `gaps` | count, list | Lost ring events and streaming gaps. |
| `draws` | object | Draw call CPU cost; see Draws. |
| `files` | object | File I/O; see Files. |
| `pictures` | object | Frame replay count. |
| `cpu` | object | CPU samples, call tree, lines, levels, threads and hardware counters. |
| `allocations` | object | Outstanding allocations and churn. |
| `audio` | object | Voices, stream buffer, DSP load and dry marks. |
| `memory` | object | High-water marks: `freeMemoryLowest`, `heapUsedHighest`, `gpuHeapUsedHighest`, `gpuHeapRegionsHighest`, `stagingBytesAFrameHighest`, `pushBufferBytesAFrameHighest`. |
| `memoryMap`, `snapshotDiff` | object | Physical-memory blocks, fragmentation and change; resource diff between snapshots. |
| `resources` | object | Last inventory: `count`, `bytes`, `at`, `byKind`, `largest`. |
| `capturedFrame` | object | One captured frame draw by draw; see Captured frame. |
| `nv2a` | object | NV2A pipeline records and findings; see NV2A. |
| `gpuSampling` | object | Whole-run GPU sampling estimate and distribution. |
| `oxosMemory` | object | Debugger's physical-memory counts when reported. |
| `threadNames`, `log`, `consoleLog` | object/list | Optional names and debug text; not in the JSON report by default. |

## Verdict, quality and findings

| Key | Unit | Meaning |
|---|---|---|
| `verdict.status` | word | `over_budget`, `within_budget`, `counts_only` or `unknown`. |
| `verdict.bottleneck` | word | `cpu`, `gpu`, `none`, `unknown`. |
| `verdict.summary`, `verdict.next` | string | Verdict sentence and next step. `within_budget` judges frame time only: with a `leak`, `software_mixing_cost` or `stream_underruns` finding, `next` names that finding to fix. |
| `verdict.trust`, `verdict.trustSummary` | word, string | `good`, `reduced` or `counts`, and the reason. |
| `verdict.capturedWith` | list | Options as in the header. |
| `captureQuality.trust`, `summary`, `problems`, `overwritten`, `gaps`, `stacksCutShare`, `xemu`, `omittedFeatures` | mixed | Capture trust and its causes. |
| `findings[]` | object | `id`, `category`, `severity`, `costMsPerFrame`, `summary`, `evidence` (`metric`, `value`, `threshold`), `where[]` (costliest call site first), `fix[]`, `learn`, `sample`, `confidence`, optional `captureMore`, optional `sites[]` (`site`, `draws`, `costMs`, optional `note`) when an NV2A finding has more than one call site. |

## Frames, spans and waits

| Key | Unit | Meaning |
|---|---|---|
| `frames.count`, `counted` | count | Ended frames, and the frames the statistics below count. |
| `frames.measured[]` | object | Frames measured draw by draw (`frame`, `milliseconds`, `at`). The profiler paces them, so they are not in `counted`, the distribution, `overBudget` or `slowest`. |
| `frames.averageMilliseconds`, `longestMilliseconds`, `budgetMs`, `p50Milliseconds`, `p90Milliseconds`, `p95Milliseconds`, `p99Milliseconds` | ms | Distribution and budget. |
| `frames.budgetSource` | text | Where `budgetMs` came from: `--budget`, `set by the title`, `recorded with the capture`, the display's rate (`the display's 60 Hz`), the video mode, or `assumed: the capture holds no refresh rate`. |
| `frames.overBudget`, `longestOverBudgetRun` | count | Frames over budget and longest run. |
| `frames.slowest[]` | object | `frame`, `milliseconds`, `at` (ms into capture). |
| `frames.blanks` | list | Frames by vertical blanks spanned. |
| `frames.histogram` | list | Counts in 1 ms buckets. |
| `spans[NAME]`, `waits[NAME]` | object | `calls`, `milliseconds` (total), `msPerFrame`, `selfMilliseconds` (spans), `selfMsPerFrame`, `longest`, `longestMilliseconds`; spans also `value`. |

## GPU and captured frame

| Key | Unit | Meaning |
|---|---|---|
| `gpu.frames`, `averageMilliseconds`, `longestMilliseconds` | count, ms | GPU frame times. |
| `gpu.passes[NAME]` | object | `frames`, `totalMilliseconds`, `msPerFrame`, `longestMilliseconds`, `averageMilliseconds`. |
| `capturedFrame.draws`, `gpuMilliseconds`, `pixels`, `screenPixels`, `overdraw`, `upsideDown` | count, ms, pixels, ratio, flag | Captured frame totals. |
| `capturedFrame.typicalGpuMilliseconds` | ms | The draws' GPU time on a typical frame: where a span's draws add up to more than its GPU pass takes on the other frames (median), they are scaled down to it. Finding costs use this. |
| `capturedFrame.bySpan`, `bySite` | object/list | Draws, GPU ms and pixels by span or call site. |
| `capturedFrame.costliest[]`, `inOrder[]` | list | `draw`, `span`, `site`, `gpuMilliseconds`, `pixels`, `cpuMicroseconds`, `elements`, `sent`, optional `includesUnmeasured`, optional `typicalGpuMilliseconds` (set when the measured frame ran the draw slower than a typical frame). |
| `capturedFrame.unmeasured`, `totalDraws` | object, count | Draws without GPU time by cause (`query`, `slots`, `collecting`). |

## Draws and files

| Key | Unit | Meaning |
|---|---|---|
| `draws.count`, `perFrame`, `averageMicroseconds`, `elementsPerDraw`, `stagedKilobytesPerFrame` | count, µs, KB | Draw call totals. |
| `draws.parts` | µs/draw | CPU cost by part: `other state`, `vertex program`, `texture stages`, `combiners`, `client-array staging`, `draw checks`, `GPU claim and texture bindings`, `vertex setup`, `push buffer block`, `rest of the draw call`. |
| `draws.groupsSent` | share | Share of draws sending each state group (`transform`, `texture stages`, `blend`, and the other draw groups). |
| `draws.bySpan`, `bySite` | object/list | Draws/frame, µs/frame (`microsecondsPerFrame`), µs/draw, sent shares, site, `stateMicroseconds`. |
| `files.calls`, `milliseconds`, `readBytes`, `writtenBytes`, `seekDistanceBytes` | count, ms, bytes | File I/O totals. |
| `files.byDevice`, `byPath`, `bySite` | object/list | Per device and path: `opens`, `reads`, `readBytes`, `readMilliseconds`, `writes`, `writtenBytes`, `writeMilliseconds`, `seeks`, `failed`, `largestSeekBytes`, `readBytesPerSecond`, `device`; call site adds `site`, `calls`, `milliseconds`, `bytes`, `paths`, `stack`. |
| `files.slowest[]` | list | `at`, `operation`, `path`, `milliseconds`, `bytes`, `from`, `offset`, `seekDistanceBytes`. |

## CPU, memory, audio and resources

| Key | Unit | Meaning |
|---|---|---|
| `cpu.samples`, `hz`, `dropped`, `threads` | count, Hz, count, object | Sampling totals and samples by thread. |
| `cpu.self`, `total` | list | `function`, `samples`, `share`. |
| `cpu.callTree` | object | `function`, `totalMilliseconds`, `selfMilliseconds`, `share`, `children`, `lines`. |
| `cpu.titleLines`, `hottestLines` | list | `line`, `milliseconds`, `share`, `thread`. |
| `cpu.levels`, `bySpan` | object | Samples and shares by level or span. |
| `cpu.counters` | object | `events`, `totals`, `seconds`, `perSecond`, `rates`, `functions`, `spans`, `frames`. |
| `allocations.made`, `perFrame`, `bytesMade`, `outstanding`, `outstandingBytes`, `untracked`, `records`, `bySite`, `churn` | mixed | Allocation tracking; `bySite` has `count`, `bytes`, `firstFrame`, `lastFrame`, `site`, `stack`. |
| `memoryMap` | object | `blocks`, `totalBytes`, `freeBytes`, `titleImageBytes`, `heapUsedBytes`, `heapFreeBytes`, `heapLargestFreeBytes`, `heapFreeBlocks`, `gpuHeapUsedBytes`, `gpuHeapReservedBytes`, `gpuHeapLargestFreeBytes`, `profilerBytes`, `fragmentation` (`heap`, `gpu`), `change`, `oxos`. |
| `audio.voicesInUse`, `voicesTotal`, `streamBufferedMilliseconds`, `dryMarks`, `dspLoadPermille` | mixed | Audio figures; describe objects have `min`, `max`, `average`, `last`, `samples`. |
| `resources.count`, `bytes`, `at`, `byKind`, `largest[]` | count, bytes, seconds | Resource inventory; each largest entry has `kind`, `name`, `bytes`, `levels`, `width`, `height`, `depth`, `format`, `faces`, `madeAt`. |

## NV2A and GPU sampling

| Key | Unit | Meaning |
|---|---|---|
| `nv2a.findings[]` | object | Legacy NV2A finding (`id` F1 to F17, `what`, `advice`, `draws`, `pixels`, `gpuMilliseconds`, `costMilliseconds`, `where`, `sites[]`, `details`, optional `vertexBoundSites`); also mirrored in unified `findings` with `source_finding`. `gpuMilliseconds` is the measured GPU time of every draw that carries the finding. `costMilliseconds` is their typical time, and for a per-pixel finding (F1 to F8) it leaves out draws with a heavy vertex load that cover a quarter of the target or less. `sites[]` and `where` put the costliest call site first. |
| `nv2a.targets[]` | list | Render target size, samples, formats, depth source, tile, compression tags, culling and reasons. |
| `nv2a.combinerSetups[]`, `programs[]`, `sampling`, `drawPipeline`, `geometry` | mixed | Combiner, program, sampling, pipeline and vertex-cache records. |
| `nv2a.hardwareCheck` | object | `available`, `targetsChecked`, `mismatches`. |
| `gpuSampling.gpuSamples`, `samples`, `resolutionMilliseconds`, `mode`, `drawSamples`, `estimatedDrawGpuMilliseconds` | mixed | Whole-run GPU estimate from sampled get/put pointers and its per-site/setup/pass tables. |

## Summary report

| Key | Unit | Meaning |
|---|---|---|
| `totalFindings` | count | Findings before the top-five cut. |
| `topSpans[]`, `topFunctions[]`, `topLines[]` | list | Five entries each with `msPerFrame`; spans carry `msPerFrame` and `selfMsPerFrame`, functions and lines carry their sample share and `msPerFrame`. |

## Versioning

`reportVersion` is 1. It changes when a key is removed or renamed or its unit changes; adding a key does not change it.
`profile report --summary --json` is the small form for agents; the full form is for scripts and the view.

## Units and thresholds

Value names seen in these tables come from the capture: span names (`inner`, `outer`), thread labels (`main thread`), paths (`D:\data.bin`), devices (`disc`), wait names (`swap`) and `(no span)` are data, not schema keys.

Milliseconds use `Milliseconds` or `milliseconds`; microseconds use `Microseconds`/`microseconds`; bytes use `Bytes`/`bytes`;
counts have no suffix. Findings' `costMsPerFrame` is milliseconds a frame; thresholds live in the rules table and
[findings](../findings.md).
