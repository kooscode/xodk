# Audio thread

The frame rate is perfect and the sound crackles. This sample shows that a profiler has to look past the main thread:
the **CPU rows** and the **Audio row** find a problem the frame meter cannot.
[Profiler guide](../../../docs/profiler.md#threads-and-waits)

## 1. See the problem

![Spectrum bars at 62 fps, with the audio thread bar over budget](screenshot.png)

The frame bar is fine at 62 fps. The meter still reads OVER BUDGET because of its second bar: the audio thread needs
21.7 ms for every 16.7 ms of sound, and the chord breaks up.

## 2. Capture it

```sh
make run
../../../bin/xodk profile capture HOST --for cpu --symbols build/bin/main.exe --out build/profiles/before.xprof
```

No console? Open the shipped `captures/before.xprof` in VS Code instead.

## 3. Read the verdict

```text
Verdict: ON BUDGET. 16.6 ms average against 16.7 ms, 0 of 364 frames over.
  1. 16.55 ms  audio: SDL mix takes 16.55 ms a frame on the audio thread   Synthesize (main.cpp:98)
  3. 10.50 ms  Synthesize (main.cpp:98) carries 63% of the thread's samples
  4.        -  The audio stream runs dry 93 times (lowest buffer 0 ms)
```

On budget, and still the audio thread is working full time, and the stream ran dry 93 times (call sites shortened
here).

## 4. Find the cause

![Timeline before the fix, zoomed to 200 ms](view_before.png)

1. **frames:** every frame is green. The frame row alone says nothing is wrong.
2. **The audio thread's spans:** SDL's audio thread, `SDLAudioP15`, has its own span row. Its `audio: SDL mix`
   spans run back to back with no gap. Hover one: 32.7 ms, of which its thread had the CPU for 28.2 ms and lost it to
   `main` for 4.28 ms. It is computing, not waiting.
3. **`SDLAudioP15` on the CPU:** this row is a bar wherever that thread had the CPU. It is nearly solid, and there
   is no **CPU idle** row at all: the CPU never ran out of work in these 200 ms.
4. **Audio:** the blue line is how much sound is queued. Each red mark is the stream running dry, the gaps you hear.

So the audio thread needs more CPU time than the sound it makes lasts. To find where, click the first finding in the
view's findings list. It opens `main.cpp:98`, inside the audio callback. The third finding says that function has 63% of
the audio thread's samples, mostly at that line:

```cpp
value += gains[partial] * std::sin(chord.phases[partial]);
chord.phases[partial] = std::fmod(chord.phases[partial] + FULL_TURN * chord.frequencies[partial] / SAMPLE_RATE,
                                  FULL_TURN);
```

The functions table agrees: `fmodf`, `sinf` and the helpers under them have about 70% of the CPU samples. That is a
`sin` and an `fmod` for each of 80 partials, for every sample of sound.

## 5. Fix it

Turn on **Wavetable** (press A, or `../../../bin/xodk pad --console HOST play fix.pad`). Each partial then reads a table with
an integer phase.

![The same bars with the audio thread bar within budget](screenshot_fixed.png)

## 6. Prove the fix

Capture again with the fix on, as `after.xprof`. Open it beside the first, and look at the same 200 ms.

![The same 200 ms before and after the fix](view_after.png)

1. **Before:** `audio: SDL mix` spans back to back.
2. **Before:** `SDLAudioP15` on the CPU nearly solid.
3. **After, the same place:** the mix spans are short blocks with time between them. Hover one: 3.06 ms, all of it on
   the CPU.
4. **After, `SDLAudioP15` on the CPU:** short bars.
5. **After, CPU idle:** this row appears, because the CPU runs out of work between frames.
6. **After, Audio:** no red marks. The stream never runs dry.

| | Before | After |
|---|---|---|
| `audio: SDL mix`, ms a frame | 16.55 ms | 2.70 ms |
| Frame, average | 16.60 ms | 16.67 ms |
| Times the stream ran dry | 93 | 0 |
| Least sound queued | 0 ms | 39 ms |

```sh
../../../bin/xodk profile compare build/profiles/before.xprof build/profiles/after.xprof --expect "span:audio: SDL mix<4ms"
```

```text
frames:
  average: 16.60 ms -> 16.67 ms  +0.07 (+0%)  within noise
spans (self, ms/frame):
  audio: SDL mix: 16.55 ms -> 2.70 ms  -13.85 (-84%)  improved
```

The frame time did not change, and was never the problem. `make verify` runs the same compare on the shipped
captures.
