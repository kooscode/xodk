# Overhead and limits

## Measured overhead while recording

| Option or record | Cost |
|---|---|
| always | About 0.7 µs a span; a 512-byte stack slot per file call and per blocking wait; two atomics per heap allocation or free while recording; a heap walk per snapshot (first frame and each snapshot request). |
| thread switches | 80 to 82 cycles a switch plain; 209 to 246 with counter snapshots (measured by OXOS on a console). |
| `--draws` | About 1.7 µs a draw on a 1.4, plus the NV2A pipeline records (under 1 µs a draw; measured with `tests/gl_draw_cost`). |
| `--samples` | About 2% of CPU for a title idle a third of the time; about 3% for one that never idles; 21,000 cycles per retained sample; 1 to 3% for deep stacks. |
| `--sample-idle` | Same sampler cost. |
| `--counters` | 260 cycles (0.35 µs) more a counter span on a 1.4 (measured by `tests/profile`'s probe). |
| `--allocations` | A 512-byte stack slot per allocation and free, a spin lock per allocation and free, 4 MB of heap. |
| `--frame` | Only the captured frame; draw records are one report slot per draw (16 bytes a slot; 132 KB in all). |
| `--pictures` | The replay frame stalls on the GPU after every draw; about 280 draws at 720p with 8 MB of image memory (capped at a third of free memory). |
| `--kernel-symbols` | None. |
| always (debug lines) | A copy per debug line and one event. |

## Noise

Differences under 5% are run-to-run noise; take two more captures before claiming a change. Code and data layout
alone move copy-bound timings by up to 20% between builds: compare builds in interleaved runs (A, B, A, B) and
judge the parts the change touches. Compare only captures taken with the same options. A capture's last long
frame belongs to reading the capture, not the title.

## Ring, counters and limits

- The event ring is 2 MB by default (`--ring-bytes`), allocated when recording first starts; a span costs about
  500 cycles while recording. Events write with non-temporal stores.
- The frame summary ring holds 1,024 frames of 64 bytes; `--frames` asks for no more than that.
- `--frame-draws` limits a captured frame to 1 to 8191 draws (default 8191). Draws inside the title's own
  occlusion queries and draws beyond that limit are counted as unmeasured.
- `--allocations` keeps up to 4 MB of tracking records; allocations beyond its capacity count as untracked.
- File paths keep the last 127 characters; up to 256 paths per recording. Each call records a 512-byte stack
  slot in a 512 KB ring.
- A file opened before recording starts appears as "(a file opened before the recording)".
- The sampler starts with a 16 KB stack scan; the host raises it to 32 KB then 64 KB after the first second when
  more than 5% of samples had their scan cut (`--sample-depth KB` sets it, up to 64 KB). A stack that cannot be
  fully unwound ends in `(deeper than the sample)`.
- CPU stacks need `main.exe` unwind and line tables; a title's XBE strips them.
- xemu has no GPU timings and its CPU timings are the host PC's; hardware counters are unavailable.
- A title that presents frames without the SDK's swap calls `xodk::profile::EndFrame()` once a frame.

## Measured anecdotes

- A title drawing 44 times a frame at 73 µs CPU each, 20 µs of it state emission, fills a 16.7 ms frame.
- Sampling 1 000 times a second at 21 000 cycles per retained sample costs about 2% of a title idle a third of
  the time.
- A Quake3 port main thread had 87% of samples truncated with a debugger scan that did not keep return addresses
  first and 14% with one that keeps them first and a 32 KB scan; inclusive draw time then matched `--draws`
  (7.4 against 7.1 ms a frame).
