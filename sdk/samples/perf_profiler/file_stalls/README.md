# File stalls

The game aims for 60 fps, a 16.7 ms frame budget, and hitches every two seconds. An average cannot show that. The
**timeline** finds the long frame, and its **file I/O records** lead to the line that made it.
[Profiler guide](../../../docs/profiler.md#file-io-and-hitches)

## 1. See the problem

![A moving dot at 61 fps, meter reading ON BUDGET](screenshot.png)

A still picture looks fine. On the console the dot jerks every two seconds, and `longest` jumps to about 30 ms.

## 2. Capture it

```sh
make run
../../../bin/xodk profile capture HOST --for quick --symbols build/bin/main.exe --out build/profiles/before.xprof
```

No console? Open the shipped `captures/before.xprof` in VS Code instead.

## 3. Read the verdict

```text
Verdict: OVER BUDGET, budget exceeded. 16.6 ms average against 16.7 ms, 3 of 342 frames over.
  1. 0.08 ms  256 file calls in the 30.5 ms frame 251 take 27.8 ms   ReadPartFromDisc (main.cpp:69)
```

The average is on budget; three frames are not.

## 4. Find the cause

The CPU rows: a bar in a thread's lane means that thread had the CPU. A bar in **CPU idle** means every thread was
waiting. The spans above say what for.

![Whole capture, then a normal frame and the long frame](view_before.png)

1. Three yellow frames, two seconds apart. N jumps to the slowest.
2. A normal frame: 16.7 ms.
3. Most of it is `swap`: 15.4 ms waiting for the display, after 1.4 ms of work.
4. The CPU is idle under `swap`: the frame's work is done early. That is normal.
5. The long frame: 30.4 ms, and no `swap`.
6. `level data` takes 29.0 ms of it. The white triangle is the "next part of the level" mark.
7. Under it, one blue stripe per file call: 256 in this frame.
8. The main thread runs in short bursts between the calls.
9. The CPU is idle in the gaps, inside the calls.

The CPU is idle in both frames. What differs is what the thread waits for: the display, or the drive.

Hover over `level data`, then zoom in on its start (W or the wheel) and hover over a stripe:

![The level data span and its first file calls, with the view's hover text](view_before_reads.png)

1. Of its 29.0 ms, the thread had the CPU for 6.7 ms and waited, CPU idle, for 22.0 ms.
2. The first read takes 1.75 ms, 0.06 ms of it on the CPU.
3. The other 127 reads take about 0.2 ms each, mostly waiting. The 127 seeks take 0.1 ms in all.
4. The hover names the calling line: `ReadPartFromDisc (main.cpp:69)`, from `main.cpp:217`. Click the stripe to
   open it.

The same line heads the **File I/O by call site** table (a click opens it too): 384 calls, 82.6 ms. It reads each
part in 2 KB records with buffering off, so each record is its own wait on the drive:

```cpp
std::setvbuf(file, nullptr, _IONBF, 0);
for (size_t piece = 0; piece < LEVEL_BYTES / PIECE_BYTES; piece++) {
    std::fseek(file, static_cast<long>(PieceOffset(piece)), SEEK_SET);
    std::fread(level.piece.data(), 1, PIECE_BYTES, file);
}
```

## 5. Fix it

Turn on **Preload** (press A, or `../../../bin/xodk pad --console HOST play fix.pad`). The whole 256 KB file is read once at
start-up, before any capture, and each part is copied from memory.

![The same scene with the fix on](screenshot_fixed.png)

## 6. Prove the fix

Capture again as `after.xprof`, or open `captures/after.xprof`. The same place in both is the second "next part of
the level" mark (2122 ms before, 2881 ms after: each capture starts at its own moment), shown at the same zoom.

![Whole capture after, then the same 110 ms before and after](view_after.png)

1. No yellow frame. The marks show the parts still load every two seconds.
2. Before: the frame with the load is 30.4 ms.
3. After, same place and zoom: 16.7 ms, with its `swap` back.
4. `level data` is a sliver at the mark, with no file calls under it.

![The level data span before and after, in the same 35 ms](view_after_load.png)

1. Before: 29.0 ms, 22.0 ms of it waiting for the drive.
2. After: 0.79 ms, all on the CPU, copying from memory.
3. Its frame: 16.7 ms.

| | before | after |
| --- | --- | --- |
| longest frame | 30.54 ms | 16.74 ms |
| `level data` span | 29.0 ms | 0.75 to 0.79 ms |

```sh
../../../bin/xodk profile compare build/profiles/before.xprof build/profiles/after.xprof --expect "frame:longest<20ms"
```

```text
frames:
  longest: 30.54 ms -> 16.74 ms  -13.80 (-45%)  improved
files:
  calls: 768.00 -> 0.00  -768.00 (-100%)  improved
  total time: 83.33 ms -> 0.00 ms  -83.33 (-100%)  improved
```

The check is on the longest frame, because the average never moved. `make verify` runs it on the shipped captures.
