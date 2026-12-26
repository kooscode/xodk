# Profiler samples

Eight small titles. Each one has a single performance problem and a switch that fixes it, and each README walks the
same six steps with pictures: see the problem, capture it, read the verdict, find the cause, fix it, prove the fix.
[The profiler guide](../../docs/profiler.md) explains the profiler itself.

| Sample | What you see | Profiler feature it teaches | Cause |
|---|---|---|---|
| [cpu_hot_function](cpu_hot_function/README.md) | about 30 fps, CPU busy | CPU sampling and the flame graph | `sin` and `cos` for every vertex |
| [cache_misses](cache_misses/README.md) | about 30 fps, no slow call anywhere | hardware counters | 8 bytes read from each 64-byte record |
| [draw_calls](draw_calls/README.md) | about 30 fps, CPU busy drawing | draw call records | 484 small draws a frame |
| [gpu_overdraw](gpu_overdraw/README.md) | 30 fps or less, CPU idle | GPU frame capture and overdraw | 38 blended full-screen layers |
| [nv2a_pipeline](nv2a_pipeline/README.md) | about 30 fps, GPU busy | the NV2A pipeline panel | a long vertex program, dead combiner stages, anisotropy |
| [file_stalls](file_stalls/README.md) | 60 fps with a hitch every two seconds | the timeline and file I/O records | unbuffered 2 KB reads in the game loop |
| [audio_thread](audio_thread/README.md) | 60 fps, sound crackles | the CPU rows and the Audio row | `sin` and `fmod` for every sample in the audio callback |
| [memory](memory/README.md) | 60 fps, memory shrinking | memory tracking | a buffer kept each second, uncompressed textures |

First time with a profiler? Start with `cpu_hot_function`, then `file_stalls`.

## Before you start

- **Build:** `make` in a sample's folder. `make run` sends the title to the console and starts it.
- **A console** running OXOS 0.6.11 or later with its debugger on, for steps 1, 2, 5 and 6.
  [Debugging](../../docs/debugging.md) has the set-up, and installs the VS Code extension that opens `.xprof` files.
  With no console, read steps 3, 4 and 6 on the shipped captures.
- **`HOST`** in a command is the console's name or address: `oxos-gdb.local`, or its IP address.
- **`../../../bin/xodk`** is the SDK's tool, `xodk/bin/xodk`, as a sample's folder reaches it.

## What every sample has

- **A meter,** top left on the screen: frame time against the frame budget (`profile::GetFrameBudget`, the
  display's 16.7 ms for these 60 fps samples), and ON BUDGET or OVER BUDGET.
- **Fix switches,** bottom right. Choose with the D-pad and press A. `fix.pad` is a script that presses them for
  you: `../../../bin/xodk pad --console HOST plug`, then `../../../bin/xodk pad --console HOST play fix.pad`.
- **Shipped captures.** `captures/before.xprof` and `captures/after.xprof` were recorded on a 1.6 console. With no
  console, open them in VS Code or run `../../../bin/xodk profile report captures/before.xprof`.
- **`view_before.png` and `view_after.png`.** The profile view of those two captures, with numbered circles that the
  README explains one by one.
- **`make verify`.** Compares the two shipped captures and fails unless the fix meets its goal.

## Reading the numbers

- Every figure in the READMEs comes from the shipped captures. Your console will differ by a few percent.
- After a fix the `swap` span often grows. That is the frame waiting for the next screen refresh: the work is done
  early and the title idles until the display is ready. It is the sign of a frame that fits.
- Under xemu the samples run, but timings are your PC's. Use a console to measure.

## How the pictures were made

`view_before.png` and `view_after.png` are drawn by the profile view's own code from the shipped captures. The
caption strips and numbered circles are put on afterwards. The verdict, findings and compare rows in the READMEs are
the tool's text output, shown as text. `tools/profile_view_pictures` in XODK's source makes the pictures again after a
change to the view.
