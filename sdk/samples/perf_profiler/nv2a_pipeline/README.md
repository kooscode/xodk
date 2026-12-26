# NV2A pipeline

The GPU is the limit and overdraw is low. The cost is in the NV2A's set-up: the vertex program, the register
combiners and the texture filter. The **NV2A pipeline panel** tells them apart.
[Profiler guide](../../../docs/profiler.md#nv2a-pipeline)

## 1. See the problem

![A terrain mound on a checkered floor at 30 fps, meter reading OVER BUDGET](screenshot.png)

The meter reads OVER BUDGET at 30 fps, for one small mound and a floor.

## 2. Capture it

```sh
make run
../../../bin/xodk profile capture HOST --for gpu --symbols build/bin/main.exe --out build/profiles/before.xprof
```

No console? Open the shipped `captures/before.xprof` in VS Code instead.

## 3. Read the verdict

```text
Verdict: OVER BUDGET, GPU-bound. 34.2 ms average against 16.7 ms, 105 of 105 frames over.
         Not counted: 1 frame the profiler measured draw by draw.
  1. 32.28 ms  heavy vertex load                         DrawTerrain (main.cpp:288)
  3.  1.33 ms  dead or copy only combiner stage          DrawFloor (main.cpp:264): 1.33 ms
                                                         DrawTerrain (main.cpp:288): not counted, vertex work
  4.  1.33 ms  long combiner set up over many pixels     the same two call sites
  5.  1.33 ms  anisotropic filtering on                  the same two call sites
```

Four NV2A findings, ranked by cost. The vertex program is 32 of the frame's 34 ms. The other three are per-pixel
costs, so only the floor's 1.33 ms counts for them.

## 4. Find the cause

![Timeline and NV2A pipeline panel before the fix](view_before.png)

Start with who is late, the CPU or the GPU.

1. **frames:** 33.6 and 49.8 ms against a 16.7 ms budget.
2. **The `terrain` span:** hover it. It lasts 28.0 ms.
3. **Under it, `push buffer room` waits,** about 2.3 ms each: the CPU waits for the GPU to take more commands.
4. **main thread on the CPU:** solid, because the main thread waits by spinning. The GPU is the limit.
5. **The GPU bar:** hover it. One frame is 34.3 ms of GPU work: floor 1.32 ms, terrain 32.3 ms. The terrain draw is
   the frame.

The NV2A pipeline panel says why. It has one card for each call site, costliest first.

6. **The `DrawTerrain (main.cpp:288)` card:** 32.3 ms of GPU for only 24,204 pixels, so vertex work. Click the
   title to open `main.cpp:288`.
7. **Vertices:** 217,800 a frame through a vertex program that fills 105 of its 136 slots: 22.9 million slot runs.
8. **Textures:** unit 0 is filtered with 8x anisotropy (red: a finding).
9. **Combiners:** eight stages enabled, seven struck through. Nothing reads their output.
10. **The `DrawFloor (main.cpp:264)` card:** the same combiners and filter over 162,757 pixels, seven times the
    terrain's, costs 1.33 ms.

Pixel work is cheap here, so the terrain's 32 ms are its long vertex program.

## 5. Fix it

Turn the switches on in the order the panel gives (`../../../bin/xodk pad --console HOST play fix.pad` turns on all three):

- **Short program** cuts the vertex program from 105 slots to 8. This fix matters most.
- **Minimal combiner** enables one stage in place of eight.
- **Anisotropy off** uses plain trilinear filtering.

![The same scene at 60 fps, meter reading ON BUDGET](screenshot_fixed.png)

## 6. Prove the fix

Capture again with the fix on, as `after.xprof`. Open it beside the first, and look at the same 110 ms.

![The same 110 ms before and after, and the NV2A pipeline panel after the fix](view_after.png)

1. **Before:** frames of 33.6 and 49.8 ms.
2. **Before:** the GPU busy the whole frame.
3. **After, the same place:** every frame 16.7 ms.
4. **After, the GPU bar:** 4.40 ms a frame: floor 0.48, terrain 2.40, and 1.52 ms waiting for the CPU.
5. **Vertices:** the program fills 8 slots, 1.7 million slot runs a frame.
6. **Textures:** unit 0 is `mip linear`, with no anisotropy.
7. **Combiners:** one stage enabled, and it is used. No findings are left on either card.

| | Before | After |
|---|---|---|
| Frame, average | 34.21 ms | 16.65 ms |
| GPU, one frame | 34.3 ms | 4.40 ms |
| Terrain pass | 32.50 ms | 2.52 ms |
| Floor pass | 1.24 ms | 0.48 ms |

```sh
../../../bin/xodk profile compare build/profiles/before.xprof build/profiles/after.xprof --expect "span:terrain<10ms"
```

```text
frames:
  average: 34.21 ms -> 16.65 ms  -17.56 (-51%)  improved
GPU passes:
  terrain: 32.50 ms -> 2.52 ms  -29.99 (-92%)  improved
  floor: 1.24 ms -> 0.48 ms  -0.75 (-61%)  improved
```

The floor row is the combiner and filter fixes alone. A card's time is a typical frame's; the frame measured draw
by draw is slower, so its time is in brackets.

To measure each setting before changing code, choose **What-if** in VS Code's Profiler form, or run
`../../../bin/xodk profile whatif`.

`make verify` runs the same compare on the shipped captures.
