# CPU hot function

One function eats the frame. This sample shows how **CPU sampling** and the **flame graph** take you from "the game
is slow" to the line of code. [Profiler guide](../../../docs/profiler.md#cpu-sampling)

## 1. See the problem

![The water grid at 30 fps, meter reading OVER BUDGET](screenshot.png)

The meter at the top left reads OVER BUDGET: the title runs at about 30 fps and the water crawls.

## 2. Capture it

```sh
make run
../../../bin/xodk profile capture HOST --for cpu --symbols build/bin/main.exe --out build/profiles/before.xprof
```

No console? Open the shipped `captures/before.xprof` in VS Code instead.

## 3. Read the verdict

The first lines of the view, and of `../../../bin/xodk profile report`, answer "is it slow, and where do I look" (call sites
shortened here):

```text
Verdict: OVER BUDGET, CPU-bound. 34.4 ms average against 16.7 ms, 175 of 175 frames over.
  1. 23.23 ms  UpdateWaves (main.cpp:99) carries 67% of the thread's samples
```

The CPU is the limit, and one line has two thirds of the samples.

## 4. Find the cause

![Timeline and flame graph before the fix](view_before.png)

1. **frames:** every frame is red, about 34.6 ms against a 16.7 ms budget.
2. **The `waves` span:** hover it. It lasts 27.4 ms, and its thread had the CPU for all but 0.07 ms of it. Nothing
   waits: the CPU is busy in this one span, so the cost is in updating the waves, not in drawing them.
3. **The flame graph:** width is time. The widest bar under `main` is `UpdateWaves`. Hover it: 78.8% of the
   samples, mostly at `main.cpp:99` (86% of them). Click the bar to open the line.
4. **Under it:** most of the width is `sinf` and `cosf` from the C library, so the time goes into the calls the
   line makes.

`main.cpp:99`:

```cpp
height = 0.45f * std::sin(0.45f * x + 1.7f * time) * std::cos(0.38f * z + 1.1f * time)
         + 0.12f * std::sin(0.9f * (x + z) + 2.3f * time);
```

Three library calls for each of 40,000 vertices is 120,000 calls a frame.

## 5. Fix it

Turn on **Sine table** (press A, or `../../../bin/xodk pad --console HOST play fix.pad`). The same line then reads a
1,024-entry table built at start-up.

![The same scene at 60 fps, meter reading ON BUDGET](screenshot_fixed.png)

## 6. Prove the fix

Capture again with the fix on, as `after.xprof`. Open it beside the first, and look at the same 110 ms.

![The same 110 ms before and after, and the flame graph after the fix](view_after.png)

1. **Before:** frames of 34.6 ms.
2. **Before:** `waves` spans of 27.4 ms.
3. **After, the same place:** every frame 16.6 to 16.8 ms.
4. **After, the `waves` span:** hover it, 5.20 ms.
5. **After, the flame graph:** `UpdateWaves` is narrower than `DrawWaves`. Hover it: 41.9% of the samples, mostly
   at `main.cpp:107`, the line that colours each vertex. The `sinf` and `cosf` bars are gone.

| | Before | After |
|---|---|---|
| Frame, average | 34.41 ms | 16.67 ms |
| Frame, longest | 35.07 ms | 16.78 ms |
| `waves` span, average | 27.45 ms | 5.22 ms |

```sh
../../../bin/xodk profile compare build/profiles/before.xprof build/profiles/after.xprof --expect "span:waves<15ms"
```

```text
frames:
  average: 34.41 ms -> 16.67 ms  -17.75 (-52%)  improved
  longest: 35.07 ms -> 16.78 ms  -18.29 (-52%)  improved
spans (self, ms/frame):
  waves: 27.45 ms -> 5.22 ms  -22.23 (-81%)  improved
GPU waits (ms/frame):
  swap: 0.04 ms -> 4.31 ms  +4.27 (+10352%)  regressed
```

The compare also lists the `swap` wait growing from 0.04 ms to 4.31 ms a frame as a regression. That is the
spare time: the frame is ready early and waits for the display. `make verify` runs the same compare on the shipped
captures and fails if the `waves` span is not under 15 ms.
