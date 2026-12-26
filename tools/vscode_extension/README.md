# XODK for VS Code

Debug XODK titles on original Xbox consoles and in xemu through OXOS's debugger (`oxos_gdb`), from one place.

- **XODK Consoles** (in Run and Debug): the consoles on the network (XODK Dash and OXOS's debugger answer on UDP 2161),
  the xemus `xodk xemu setup` made, and consoles added by hand (a debug IP, `NAME.local`, a serial bridge's
  `localhost:2159`). Each shows what runs, its video mode (480p, 720p, 1080i...), its debugger, its kernel and, while XODK Dash runs, its Titles: each title
  folder (the deploy folder marked (Deploy Target)), its titles by path, and their XBEs. Click one to make it the active
  console (the status bar shows it). It works with no folder open.
- **On a console:** Attach, Attach (no symbols) (any title, a retail one too: registers, threads, the call stack,
  disassembly, memory, gdb commands in the Debug Console), Deploy & Start Debugging (F5), Deploy & Start Without Debugging (Ctrl+F5), Launch XBE..., Start XODK Debug Dash,
  Show activity, Screenshot, Profiler, Reboot, Power Off (an xemu: Start Xemu, Power Off, and on a stopped one Delete Xemu Instance…); on a title or an XBE: Launch; on a dev build in the deploy folder: Delete too;
  on another title folder: Set as Deploy Folder. One action at a time per console: another one
  waits until the first ends.
- **Profiler** (the pulse button on a console or xemu, or **XODK: Profiler** in the command palette): a form that
  builds one `bin/xodk profile` run, shows its command line and starts it. Captures go to the workspace's
  `build/profiles/`. End a debug session first.

  | Run | Does |
  |---|---|
  | Capture | records for a set time and opens the capture |
  | Auto | a quick capture, then the follow-up capture its verdict calls for |
  | Live | per-frame figures while the title runs; Pause keeps the ring's contents |
  | What-if | disables one part of the GPU's work at a time and measures each |

  Options: the title's `main.exe` and the console's `oxoskrnl.elf` for symbols, the frame budget, a preset, extra
  records (CPU samples, draw calls, one frame's per-draw GPU time, frame replay, allocations, hardware counters),
  streaming and a slow-frame trigger for long captures, and pass/fail limits. Options the preset already records
  are ticked and greyed; options the console's debugger lacks are marked.
- **The profile view** (a `.xprof` file, or the end of a capture):
  - **Timeline:** frames against the budget, GPU passes, spans per thread, GPU and blocking waits, file calls, CPU
    time per thread, interrupts and DPCs, audio, counters, log lines, vertical blanks.
  - **Panels:** memory map, NV2A pipeline (one card per call site), frame-time and span-duration histograms, flame
    graph, call tree, frame replay.
  - **Tables:** slowest frames, spans, waits, draws, the captured frame, CPU source lines and functions, file I/O,
    allocations, memory, resources, counters.
  - **Navigation:** click a span, file call, draw, flame bar, card, finding or call site to open its source line; the
    search box filters the tables.
  - **Frame budget** evaluates the frames against another budget; **Tables follow zoom** limits the tables to the
    visible range.
  - **Disassemble a function:** samples and counter deltas per instruction and source line.
  - **Compare with…:** a before/after table; **Flame diff** colours the flame graph by the change in self samples
    per frame.
- **Virtual Controller** (on a console or a running xemu, its game-pad button, or the command palette): one panel with an
  Xbox pad that drives the active console and follows it when another is made active (an xemu's port 1, or a real
  console's port 1 to 4 through OXOS's remote pad, as for an xemu started without the virtual pad): click and hold the buttons, drag the sticks, slide the triggers, or use keys while the panel has
  focus (Enter START, Space A, WASD the left stick, arrows the right stick, TFGH or the numpad the d-pad). Buttons at the
  top take a screenshot, restart the console or switch it off (an xemu is stopped). It uses the virtual pad `xodk xemu start` makes
  (Linux, with write access to `/dev/uinput`; setting `xodk.xemuVirtualPad`, on by default, which leaves port 1 to it).
  On macOS and Windows, and on Linux without that access, it drives xemu through OXOS's remote pad, which the instance's setup turns on.
  Real consoles follow once OXOS's debugger takes pad input.
- **Debugger off:** a console whose XODK Dash answers with OXOS's debugger turned off (OXOS ships it off) shows "debugger
  off" and an Enable Debugger button: it turns `oxos_gdb` on through the dash and restarts the console.
- **+ Add a console:** on the network, or on a serial port of this PC (the extension runs the bridge and shows the serial
  log; on Windows the port is a COM port). Serial has so far been tried only on a Modxo modchip's serial port, from Linux.
- **Debug over a serial port…:** per console, for titles that hold the network card for themselves; gdb goes through the
  serial port you pick, files still over the network.
- **Stop or detach:** while a session runs, the debug toolbar has **Stop the title** (gdb detaches and XODK Debug Dash
  replaces the title) and **Detach** (the title keeps running). The red Stop button stops a title F5 launched and only
  detaches from one you attached to.
- **F5:** a launch configuration of type `xodk` builds the open title's debug version (`make XODK_DEBUG=yes`), sends it
  to the active console, which starts it waiting for gdb, and attaches gdb with the title's symbols. `make vscode` in a
  title writes it.

Needs the C/C++ extension (`ms-vscode.cpptools`), `gdb-multiarch` (macOS: Homebrew's `i386-elf-gdb`; Windows: w64devkit's `gdb`), Python 3, and for titles the XODK SDK. Install:
`code --install-extension vscode_extension/xodk.vsix` (in the SDK zip). The SDK's `docs/debugging.md` has the rest.

On Windows the extension runs `python`, and `make` and `gdb.exe` from the PATH (w64devkit's `bin` folder, as the SDK's
build needs it); the settings `xodk.pythonPath`, `xodk.makePath` and `xodk.gdbPath` name others. Start VS Code with that
PATH and with `XODK_LLVM` set, as a terminal that builds a title has them. Without xemu, Start Xemu offers **Install
xemu**, which unpacks xemu's release into `~/.xodk/programs/xemu`.

MIT licence.
