# Cache misses

A plain loop with no slow call in it takes 30 ms. CPU sampling says where the time is. This sample shows how
**hardware counters** say why. [Profiler guide](../../../docs/profiler.md#hardware-counters)

## 1. See the problem

![Two data layouts side by side at 31 fps, meter reading OVER BUDGET](screenshot.png)

The meter reads OVER BUDGET at about 31 fps. The work is one pass over 8,192 items, 44 times a frame.

## 2. Capture it

```sh
make run
../../../bin/xodk profile capture HOST --for counters --symbols build/bin/main.exe --out build/profiles/before.xprof
```

No console? Open the shipped `captures/before.xprof` in VS Code instead.

## 3. Read the verdict

```text
Verdict: OVER BUDGET, CPU-bound. 34.0 ms average against 16.7 ms, 178 of 178 frames over.
  1.        -  Cache line fills run at 22747.4 per ms         ComputeLayout (main.cpp:103)
  2. 29.99 ms  ComputeLayout is 88% of CPU samples (4410 samples)
```

The second finding is the usual hot function. The first is the reason: the function is filling cache lines at a
rate no working loop should.

## 4. Find the cause

![Timeline and flame graph before the fix](view_before.png)

1. **frames:** every frame is red, about 34.4 ms against a 16.7 ms budget.
2. **The `layout` span:** hover it. It lasts 30.2 ms, and its thread had the CPU for all 30.2 ms. Nothing waits: the
   CPU is busy in this one span.
3. **frame counters:** with `--for counters` the timeline gains this row, and the span and function tables gain a
   column for each counter.
4. **The flame graph:** the widest bar is `ComputeLayout`. Hover it: 88.1% of the samples, mostly at
   `main.cpp:103`. Nothing wide is under it, so no slow call is to blame: its own loop is slow. Click the bar to open
   the line.

Why is a plain loop slow? The counters for the `layout` span, from the report or the spans table:

```text
layout L2_LINES_IN:   371005 a frame     (lines fetched from memory into the L2 cache)
layout DCU_LINES_IN:  366653 a frame     (lines fetched into the L1 data cache)
```

That is about one cache line for every item read. `main.cpp:103` reads 8 bytes out of a 64-byte record, so each
item is on a line of its own:

```cpp
const ScatteredRecord &record = layout.scattered[static_cast<size_t>(index)];
uint32_t tag = record.tag & 63u;
total += record.value * (1.0f + 0.001f * static_cast<float>(tag)) + time;
```

## 5. Fix it

Turn on **Packed layout** (press A, or `../../../bin/xodk pad --console HOST play fix.pad`). The same values are read from
two tight arrays, 64 KB in place of 512 KB.

![The same scene at 60 fps, meter reading ON BUDGET](screenshot_fixed.png)

## 6. Prove the fix

Capture again with the fix on, as `after.xprof`. Open it beside the first, and look at the same 110 ms.

![The same 110 ms before and after, and the flame graph after the fix](view_after.png)

1. **Before:** frames of 34.4 ms.
2. **Before:** `layout` spans of 30.2 ms.
3. **After, the same place:** every frame 16.7 ms.
4. **After, the `layout` span:** hover it, 9.41 ms.
5. **After, the flame graph:** `ComputeLayout` is still the widest bar, because the frame does little else. Hover it:
   70.6% of the samples, mostly at `main.cpp:96`, the packed loop.

| | Before | After |
|---|---|---|
| Frame, average | 34.05 ms | 16.67 ms |
| `layout` span, average | 30.12 ms | 9.34 ms |
| L2 lines fetched a frame | 371,005 | 4,210 |

```sh
../../../bin/xodk profile compare build/profiles/before.xprof build/profiles/after.xprof --expect "span:layout<15ms"
```

```text
frames:
  average: 34.05 ms -> 16.67 ms  -17.38 (-51%)  improved
spans (self, ms/frame):
  layout: 30.12 ms -> 9.34 ms  -20.79 (-69%)  improved
hardware counters by span (per frame):
  layout L2_LINES_IN: 371005.41 -> 4210.51  -366794.90 (-99%)  improved
```

The same code runs three times faster because it fetches 99% fewer lines. `make verify` runs the same compare on
the shipped captures.
