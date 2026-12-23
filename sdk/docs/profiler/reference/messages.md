# Messages

Every error and warning the profile commands print, with the cause and the fix. Messages that mention a feature
the console or debugger lacks say what `xodk doctor` shows for that console.

| Message | Cause and fix |
|---|---|
| `no profiler state at ... (the symbols are not the running title's)` | `main.exe` or `--symbols` does not match the running build; profile directly after `make run`. |
| no `xodk_profile_state` in `main.exe` | The symbols are from a title built without the profiler; rebuild with XODK. |
| `the title has not recorded: it ends no frames through XODK ...` | The title never presented a frame through the SDK or calls `xodk::profile::EndFrame()` itself. |
| `the title had no room for a 16 MB event ring` | A draws capture asks for a 16 MB ring. The title had too little free memory, so the capture tries 8 MB, 4 MB and the title's own 2 MB ring in turn and says which it got. |
| `the title could not start recording: it has no free memory for the event ring ...` | No ring size fitted. The ring still holds the last recording, so nothing is saved. Free memory in the title, or pass a smaller `--ring-bytes`. |
| `warning: the console's sampler had no memory for its ring (256 KB) ...` | OXOS takes 256 KB of system memory for CPU samples when sampling starts. The console had less free, so the capture has no CPU samples. Free memory in the title, or capture a scene that uses less. |
| `gpu: no frame or pass times: an OpenGL title records them while its frame statistics run ...` | GPU frame and pass times come from `gl::CreateFrameStatistics` with `BeginFrame`/`EndFrame` and `gl::BeginPass`. The title has none (a canvas or SDL renderer title never has), or a setting of its own turned them off on this console. |
| `warning: the title has not answered the request to record ...` | The title ended no frame within three seconds of the request; the capture goes on and fails if no events arrive. |
| finding `events_out_of_time`, or the view's "out of step" note | The events and the CPU samples or thread switches come from different times, so the lanes do not line up. Captures from an older `xodk` read the last recording when the title could not start; take the capture again. |
| `the ring holds no events: the title ended no frame while recording` | Recording started but no frame ended before the read stopped (stalled title or a custom presenter without `EndFrame`). |
| `the title was built with an XODK whose profiler does not record allocations` / `has no rolling-buffer trigger` / `has no frame summary ring: rebuild it` | The title's recorder state block is older than the option needs; rebuild with the current XODK. |
| `--from-ring cannot be used with --stream, --trigger-frame-ms or --samples` / `--from-ring cannot be used with --counters` / `--stream and --trigger-frame-ms cannot be used together` | Conflicting capture options; remove one. |
| `... does not sample (...)` or `oxos_gdb 1.2.3 or later is required for CPU samples` | The debugger has no sampling or is older; use a current OXOS debugger (`xodk doctor` shows the console's support). |
| `no usable hardware counters on this machine (OXOS-FEATURES reports pmc=0)` / `oxos_gdb 1.2.3 or later is required for hardware counters` / `OXOS-PMC error` | xemu or a console whose counters do not work, an older debugger, or counters are off; `profile counters` lists events. |
| `no frame longer than N ms ended within T s` | The trigger timeout passed without a frame over the threshold, or the title stopped recording. |
| `the title's profiler state block is version N: the what-if switches need version 11 ...` | The title predates the what-if words; rebuild it with the current XODK. |
| `whatIfActive did not show whatIf 0x... at site 0x... within ... s` | The title did not apply the switch (stopped ending frames or another request overwrote it); run again. |
| `FILE:LINE has no call to a GL draw entry point` / `has N draw calls (...)` / `--site wants FILE:LINE` | `--site` points at a line without a GL draw call or with more than one; put each draw on its own line. |
| `the frame summary ring lost frame N: ask for fewer frames` | `--frames` is larger than the summary ring holds (1,024 frames); ask for fewer. |
| `thread switches were not started (...)` | The debugger or kernel has no switch hook or its ring could not be allocated; the capture continues without exact lanes. |
| `could not read the thread list` / `could not read the kernel's memory figures` | The debugger has no thread table or memory query, or the query failed; those optional tables are left out. |
| `kernel symbols from FILE (kernel X)...` mismatch warning | The `oxoskrnl.elf` version differs from the console's kernel; kernel samples keep their level frames. |
| `the debugger at HOST:PORT does not answer ...` | Wrong address, debugger off or an old OXOS; update OXOS/`oxos_gdb` and check with `xodk doctor`. |
| `cannot be compared` | The chosen capture is not a valid `.xprof` file; pick another file. |
| `profile check` prints `[]` and exits 0 | Every limit passed. |
| `profile check` prints failed limits as JSON and exits 1 | One or more limits failed; the JSON names `limit`, `name`, `actual` and `maximum`. |

## Features the console may lack

| Feature | If missing |
|---|---|
| CPU samples | The debugger needs `OXOS-SAMPLE` and the full stack scan. Use spans or frame statistics. |
| Hardware counters | A console with working counters and the debugger's counter interface are required; xemu has none. |
| Thread table and switches | The debugger's thread table and, for exact CPU rows, the kernel's switch hook; the capture leaves them out and continues. |
| Kernel memory breakdown | The debugger's memory query; the memory map uses one computed kernel and extensions block. |
| Console log lines | The debugger's log timestamps; the title's own debug output is still recorded. |
| GPU sampling fields | The debugger's GPU sample fields; CPU samples still work. |
| Hardware target check | The debugger's NV2A register query; the target check is skipped. |
