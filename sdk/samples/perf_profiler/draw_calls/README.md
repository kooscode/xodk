# Draw calls

Too many small draws: the GPU has little to do, but the CPU spends the frame feeding it. This sample shows how
**draw call records** point at the call site. [Profiler guide](../../../docs/profiler.md#draw-calls)

## 1. See the problem

![A field of crates at about 30 fps, meter reading OVER BUDGET](screenshot.png)

The meter reads OVER BUDGET. The scene is only a field of textured crates.

## 2. Capture it

```sh
make run
../../../bin/xodk profile capture HOST --for draws --symbols build/bin/main.exe --out build/profiles/before.xprof
```

No console? Open the shipped `captures/before.xprof` in VS Code instead.

## 3. Read the verdict

```text
Verdict: OVER BUDGET, CPU-bound. 36.0 ms average against 16.7 ms, 82 of 82 frames over.
  1. 10.49 ms  491 draws a frame are submitted vertex by vertex   DrawCrateImmediately (main.cpp:189)
  3.  2.01 ms  100% of draws resend transform state               DrawCrateImmediately (main.cpp:189)
```

CPU-bound, and the first finding is about how the draws are sent, not about what they draw.

## 4. Find the cause

![Timeline at three frames and at one span's first draws, and the NV2A panel](view_before.png)

1. Every frame is red, 36.6 to 36.9 ms.
2. Hover over a `crates` span: 35.2 ms, and the main thread had the CPU for all of it. The CPU is the limit.
3. The lane under the span has one tick for each draw call. At this zoom it is a solid comb.
4. Zoom in on the span's start (W or the wheel) and hover over a tick. Each is one draw of 24 vertices, about 24 µs
   of CPU, sent `immediate` (vertex by vertex) with its own transform. The box names the line,
   `DrawCrateImmediately (main.cpp:189)`. Click the tick and VS Code opens it.
5. The NV2A pipeline panel gives the same call site a card: 484 draws a frame, quads from `glBegin`. Its title is
   the line, and a click opens it too.

`main.cpp:189` is one `glBegin` for each crate, with its own matrix:

```cpp
glPushMatrix();
glTranslatef(crate.x, CRATE_HALF, crate.z);
glBegin(GL_QUADS);
for (const CrateVertex &corner : crates.model) { ... glVertex3f(corner.x, corner.y, corner.z); }
glEnd();
glPopMatrix();
```

## 5. Fix it

Turn on **Static VBO** and **Sort by texture** (`../../../bin/xodk pad --console HOST play fix.pad`). All crates go into one
vertex buffer at start-up and are drawn with one call for each texture.

![The same crates at 60 fps, meter reading ON BUDGET](screenshot_fixed.png)

## 6. Prove the fix

Capture again as `after.xprof`, or open `captures/after.xprof`. Every frame of this sample is the same scene, so the
same 110 ms at the same zoom is the same place in both captures.

![The same 110 ms before and after, and the NV2A panel after](view_after.png)

1. Before: frames of 36.6 to 36.9 ms.
2. Before: a solid comb of draws.
3. After: 16.6 to 16.7 ms frames. The rest of each frame is `swap`, 14.9 ms waiting for the display.
4. After: the `crates` span takes 0.41 ms.
5. After: two ticks a frame.
6. The panel: the same 11,616 vertices a frame, in 2 draws from a buffer.

| | before | after |
| --- | --- | --- |
| frame, average | 36.00 ms | 16.61 ms |
| `crates` span, average | 34.90 ms | 0.31 ms |
| draws a frame (with the SDK's own) | 491 | 3 |

```sh
../../../bin/xodk profile compare build/profiles/before.xprof build/profiles/after.xprof --expect "span:crates<2ms"
```

```text
frames:
  average: 36.00 ms -> 16.61 ms  -19.40 (-54%)  improved
spans (self, ms/frame):
  crates: 34.90 ms -> 0.31 ms  -34.58 (-99%)  improved
draws:
  per frame: 490.91 -> 3.02  -487.90 (-99%)  improved
```

The hovered spans, 35.2 ms and 0.41 ms, are single frames; the table and the compare average the capture.
`make verify` runs the same compare on the shipped captures.
