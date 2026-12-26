# GPU overdraw

The CPU is idle and the frame is still late: the GPU is filling the same pixels again and again. This sample shows
how the **GPU frame capture** measures overdraw. [Profiler guide](../../../docs/profiler.md#gpu-frame)

## 1. See the problem

![Towers behind thick haze at 30 fps, meter reading OVER BUDGET](screenshot.png)

The meter reads OVER BUDGET. The scene is a few boxes behind haze.

## 2. Capture it

```sh
make run
../../../bin/xodk profile capture HOST --for gpu --symbols build/bin/main.exe --out build/profiles/before.xprof
```

No console? Open the shipped `captures/before.xprof` in VS Code instead.

## 3. Read the verdict

```text
Verdict: OVER BUDGET, GPU-bound. 35.6 ms average against 16.7 ms, 102 of 102 frames over.
         Not counted: 1 frame the profiler measured draw by draw.
  1. 35.32 ms  Overdraw 38.2x: 62 draws write 11742323 pixels for a 307200-pixel target   DrawHazeLayer (main.cpp:134)
```

GPU-bound: more CPU work would not make this frame slower, and less would not make it faster.

## 4. Find the cause

![Timeline at three frames, the GPU hover, and the NV2A panel](view_before.png)

1. Frames take 33.4 or 50.1 ms: two or three screen refreshes each.
2. The GPU row is full from one frame to the next.
3. On the CPU side the frame is one long `swap` span: the main thread finished its work and waits for the GPU.
4. The CPU rows agree: the main thread has the CPU for a moment at each frame's start, then **CPU idle** has it.
   That is what GPU-bound looks like.
5. Hover over a frame's GPU bar: 35.5 ms from its first command to its last, 34.7 ms of it drawing `haze`. Only
   0.58 ms is the GPU waiting for the CPU.
6. The NV2A pipeline panel puts the costliest call site first, and its title is the line: `DrawHazeLayer
   (main.cpp:134)`, 35.1 ms of GPU, 11,673,600 pixels written a frame, 38 times the 640x480 target. Click the card
   and VS Code opens the line.
7. Blending is on and depth write is off, so every layer is drawn in full over the one before. Nothing is culled.

`main.cpp:134` draws one full-screen quad, and it is called for each of 38 haze layers.

## 5. Fix it

Turn on **Merge layers** (press A, or `../../../bin/xodk pad --console HOST play fix.pad`). The haze becomes one layer with
the combined opacity of the 38.

![The same scene at 60 fps, meter reading ON BUDGET](screenshot_fixed.png)

## 6. Prove the fix

Capture again as `after.xprof`, or open `captures/after.xprof`. Every frame of this sample is the same scene, so the
same 110 ms at the same zoom is the same place in both captures.

![The same 110 ms before and after, and the NV2A panel after](view_after.png)

1. Before: 33.4 and 50.1 ms frames.
2. Before: the GPU busy end to end.
3. After: every frame 16.7 ms.
4. After: the GPU bar is a short block. Hovered, it reads 2.21 ms: `haze` 0.77 ms, `towers` 0.60 ms.
5. The panel: `DrawHazeLayer` writes 307,200 pixels a frame, once over the target, in 1 draw and 0.80 ms.

| | before | after |
| --- | --- | --- |
| frame, average | 35.61 ms | 16.68 ms |
| GPU, one frame | 35.5 ms | 2.21 ms |
| `haze` on the GPU | 34.7 ms | 0.77 ms |
| pixels written by `DrawHazeLayer` | 11,673,600 | 307,200 |

```sh
../../../bin/xodk profile compare build/profiles/before.xprof build/profiles/after.xprof --expect "overdraw<3"
```

```text
frames:
  average: 35.61 ms -> 16.68 ms  -18.93 (-53%)  improved
GPU passes:
  haze: 35.03 ms -> 0.77 ms  -34.26 (-98%)  improved
```

`make verify` runs the same compare on the shipped captures and fails if overdraw is 3x or more.
