# Memory

Nothing is slow. The console has 64 MB, and this title loses 2 MB of it every second. This sample shows how
**memory tracking** finds a leak and oversized textures before they become a crash.
[Profiler guide](../../../docs/profiler.md#memory)

## 1. See the problem

![Two textured panels at 61 fps, with the memory bar growing](screenshot.png)

The meter reads ON BUDGET. Its second bar, memory used, grows every second: 18.1 of 64 MB here.
At 24 MB kept the sample releases the buffers and the leak starts over, so it can be left running.

## 2. Capture it

```sh
make run
../../../bin/xodk profile capture HOST --for memory --symbols build/bin/main.exe --out build/profiles/before.xprof
```

No console? Open the shipped `captures/before.xprof` in VS Code instead.

## 3. Read the verdict

```text
Verdict: ON BUDGET. 16.6 ms average against 16.7 ms, 0 of 523 frames over.
  1. -  18433 KB in 60 blocks is still allocated at the end      UseBuffer (main.cpp:50)
  2. -  2 uncompressed textures take 2048 KB                     UploadPictures (main.cpp:99)
  3. -  2 textures of 512 pixels or more have no mipmaps         UploadPictures (main.cpp:99)
```

The findings have no milliseconds because they cost memory, not time. Each one names the line that allocated it.

## 4. Find the cause

![Whole capture before the fix](view_before.png)

1. **frames:** every frame is green. Frame time says nothing here.
2. **free memory:** it goes down a step every second, from 41.0 MB to 22.1 MB in under nine seconds.
3. **allocated bytes a frame:** a 2.1 MB spike once a second, at the same moments as the steps.
4. **freed bytes a frame:** the row under it. Its scale is 0 to 32 bytes: almost nothing comes back.
5. **KB kept:** a counter the sample publishes itself climbs from 4,096 to 20,500 in the same steps.

So something allocates 2 MB a second and keeps it. To find what, click the first finding in the view's findings
list. It says 18,433 KB is still allocated at the end, and opens `main.cpp:50`, the line that allocated it. In the
report, `outstanding allocations by site` puts 18,432 KB, the nine 2 MB buffers made during the capture, on that line:

```cpp
auto buffer = std::make_unique_for_overwrite<uint8_t[]>(LEAK_BYTES);
std::memset(buffer.get(), static_cast<int>(kept.size()), LEAK_BYTES);
if (!freeBuffers && kept.size() < LEAK_LIMIT)
    kept.push_back(std::move(buffer));
```

Each second's buffer goes into `kept` and is never released. Findings 2 and 3 open `main.cpp:99`: two 512x512
pictures uploaded as RGBA8 with no mipmaps, 1 MB each.

## 5. Fix it

Turn on **Free buffers** and **DXT1** (`../../../bin/xodk pad --console HOST play fix.pad`). The buffers are released, and the
pictures are compressed with mipmaps.

![The same scene with a flat memory bar](screenshot_fixed.png)

## 6. Prove the fix

Capture again with the fixes on, as `after.xprof`, and compare the same rows over the whole capture.

![The memory rows before and after the fix](view_after.png)

1. **Before, free memory:** a step down every second.
2. **Before, freed bytes a frame:** almost nothing.
3. **After, free memory:** one drop at start-up, then flat at 44.1 to 44.2 MB.
4. **After, allocated bytes a frame:** still a 2.1 MB spike every second, because the sample still uses a buffer.
5. **After, freed bytes a frame:** the same 2.1 MB spike at the same moments. Each buffer is released.

| | Before | After |
|---|---|---|
| Least free memory | 21,552 KB | 43,064 KB |
| Still allocated at the end | 18,433 KB | 0.42 KB |
| Peak GPU heap | 4,846 KB | 3,140 KB |

```sh
../../../bin/xodk profile compare build/profiles/before.xprof build/profiles/after.xprof --expect "allocations:outstanding<64kb"
```

```text
memory:
  min free memory: 21552.00 KB -> 43064.00 KB  +21512.00 (+100%)  improved
  peak GPU heap: 4846.50 KB -> 3140.00 KB  -1706.50 (-35%)  improved
allocations:
  outstanding at end: 18433.30 KB -> 0.42 KB  -18432.88 (-100%)  improved
resources:
  texture: 2056.00 KB -> 349.36 KB  -1706.64 (-83%)  improved
```

The textures shrink from 2,056 KB to 349 KB, which is why the GPU heap peak drops. `make verify` runs the same
compare on the shipped captures.
