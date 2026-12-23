# Driving a console or xemu with nobody there

An agent can drive the whole loop itself: build, send the title to a console or xemu, play it with a virtual
controller, watch it, read its log, stop it, attach gdb, bring the dashboard back, and start again. Everything here
runs from a terminal; wrap every command in `timeout`, because a console that hangs does not answer. Paths and
commands are relative to `xodk/` (a title's folder runs `bin/xodk` by its path). The short command table is in
`../AGENTS.md`; the page for people is [`docs/debugging.md`](../docs/debugging.md).

## The set-up it needs

**First, in a new SDK folder:** `bin/xodk doctor`. It checks LLVM 21, Python, gdb, xemu, `/dev/uinput`, and every console on
the network (its dash, its debugger, the wait for gdb), and says what to fix. On Windows the tool runs as `python bin/xodk`
(Python is `python` there, and `bin/xodk` is its script).

**Then ask the person: run on their Xbox, in xemu on this PC, or both?** If `bin/xodk discover` finds a console, offer it.
With no console, use xemu. Offer to show it: xemu in a window they can watch (`make xemu`), or without one
(`XODK_XEMU_WINDOW=no`; the default on a server). Develop in either; judge pictures and speed only on a console (`../AGENTS.md`, "Rules that cost nothing on screen"), and when there is none, say that the speed and pictures are xemu's.

- **A console:** the OXOS BIOS v0.6.0 or later (screenshots need 0.6.8). On a console that has OXOS and an FTP server
  (XODK Dash or OXOS's own), `bin/xodk console setup --ftp HOST --no-boot-video` does the rest, then
  `bin/xodk console reboot`. `--dry-run` says what it would change, and every file it changes is kept as
  `NAME.xodk-backup`. What it sets:
  - XODK Dash installed as `C:\OXOS\apps\xodk_dash.xbe`, first in `[dashboard]` of `C:\OXOS\oxos_settings.ini` (the
    console boots ready for deploys);
  - the debugger extension `oxos_gdb` turned on (`C:\OXOS\oxos_extensions.ini`, settings in
    `C:\OXOS\extensions\oxos_gdb.ini`);
  - the boot video off (about 8 s off each cold boot).

  OXOS ships its debugger turned off: when `discover` or `doctor` says "debugger turned off",
  `bin/xodk console extension oxos_gdb on --reboot` turns it on through XODK Dash and restarts the console
  (`bin/xodk console extensions` lists every extension and why one failed; VS Code: Enable Debugger on the console).
  `bin/xodk console install-dash` updates only the dash; `discover` and `doctor` say when the console's dash is older
  than the SDK's. [`docs/debugging.md`](../docs/debugging.md) has the details.
- **Or xemu as a console**, all from a terminal (VS Code's extension runs these same commands):
  1. `bin/xodk xemu install` once: xemu for this user (Linux: the release's AppImage in `~/.local/bin`; macOS: Homebrew;
     Windows: the release's zip in `~/.xodk/programs/xemu`).
  2. `make xemu_setup` once: OXOS's newest release (a pre-release or not) and its xemu disk (about 16 MB), the debugger on, XODK Dash. No MCPX
     ROM or other file is needed.
  3. `make xemu` (a window) or `XODK_XEMU_WINDOW=no make xemu` (headless). It returns once the console's debugger and
     dash answer (about 20 s). On macOS and Windows xemu's window always shows: running without one needs a video
     driver only Linux has.
  4. `make run XODK_TARGET=xemu`: the build goes to the running xemu, whatever `local.mk` names. Everything else works as
     on a console with `XODK_TARGET=xemu` in the environment (`bin/xodk screenshot OUT.png`, `status`, `log`, `pad`), or
     at the addresses below.
  5. `make xemu_stop` at the end.

  | PC | Console |
  |---|---|
  | `localhost:12121` | XODK Dash's FTP server |
  | `localhost:12159` | the debugger (gdb: `target extended-remote localhost:12159`) |
  | `localhost:12180` | HTTP, port 80 (a title's web server) |

  `xodk xemu start FOLDER --json` prints the addresses as JSON (ports given as 0 are free ones), for scripts. xemu's disk
  runs the debugger of OXOS's latest release. `xodk log` and recovery from dropped gdb sessions need OXOS v0.6.9 (oxos_gdb 1.2.1)
  (`doctor` says which a console has).
- **A console has two network addresses.** With the debugger on, it takes the console's network card and its address
  (and MAC), and gives XODK Dash and titles a card of their own with another address (and a MAC one apart). With the
  debugger off, the dash has the card's. So the dash's address changes when the debugger is turned on or off: leave
  `XODK_FTP` empty (a broadcast finds the dash), and name the console by its debugger and its MAC.
  `bin/xodk discover --save` writes them into `local.mk`. When a named FTP address stops answering, the tools find the
  same console's dash by its MAC and say where it moved; `doctor` flags addresses in `local.mk` that nothing answers.
- **Settings:** `XODK_TARGET` (`console`, the default, or `xemu`), `XODK_CONSOLE_MAC` (the console's MAC, either card's), `XODK_CONSOLE` (the debugger, `HOST[:PORT]`, default
  `oxos-gdb.local:2159`), `XODK_FTP` (XODK Dash's FTP server; found by broadcast when empty), `XODK_DEPLOY_FOLDER`
  (default `E:\XODK-DEV`, or the console's own). Put them in a `local.mk` beside the Makefile, written with `?=` so the
  environment and make's command line win. The make targets and `bin/xodk` (run from that folder) both read it.

## Commands

| Do | Command |
|---|---|
| build | `make -j$(nproc)` (no warnings left behind); `make XODK_DEBUG=yes` for the debug build in `build/debug/` |
| **send and run** | `make run` (or `bin/xodk deploy build/xbox --name NAME --no-wait`): sends to `E:\XODK-DEV\NAME` and starts it at once, turning the debugger's wait for gdb off. The usual choice |
| send for gdb | `make deploy` (no `--no-wait`): the title waits at its first instruction, a black screen, until gdb attaches. Only when gdb is about to attach |
| find consoles | `bin/xodk discover`: XODK Dash's and the debuggers' addresses as JSON |
| the title as a disc | `make iso`: a disc image of the title in `build/<XODK_TITLE>/`, beside XODK's ISO launcher (`default.xbe`); `bin/xodk deploy build/My_Title --name NAME --no-wait` sends that folder and starts the launcher, which mounts the ISO and launches the title on ISO compatible kernels like OXOS. `bin/xodk isonator` makes a launcher for other images |
| drive the controller (xemu; a console with `--console HOST`) | `bin/xodk pad press A`, `bin/xodk pad stick LEFT 1 0 0.5`, `bin/xodk pad play FILE` (one command per line, `wait SECONDS` lines), `bin/xodk pad release`, `bin/xodk pad state`, `bin/xodk pad unplug` / `plug` (the controller pulled out or plugged in): controller port 1 of the xemu in `~/.xodk/xemu` (`--xemu FOLDER` for another), or with `--console HOST [--player N]` a real console's, through OXOS's remote pad (`oxos_gdb` and `oxos_usb` on; it answers with what is missing). `xodk xemu start` makes this virtual pad by default when xemu runs offscreen (`--pad` with a window). It needs write access to `/dev/uinput`, and `xodk pad` says how to get it; without it, and on macOS and Windows, `xodk pad` drives the running xemu through the remote pad too (`xodk xemu setup` turns `oxos_usb` on there). Buttons: `A B X Y BLACK WHITE START BACK LEFT_THUMB RIGHT_THUMB`; stick Y is up. Check the result with a screenshot or the title's log. With pads, an agent can play-test: start, press START, play a script, screenshot, read the log. Presses last 0.5 s by default; in xemu, where titles run slowly, hold 0.5 to 1 s. The pad is for getting through screens and menus (start, confirm, pause, back) more than for real-time play. Before pressing, wait until the title reads input: its `NAME: ready` line (below) through `bin/xodk log --until`, or, where `log` cannot reach (xemu's older debugger), a screenshot that shows the screen that takes input, not just any picture |
| what runs | `bin/xodk status [HOST]`: the running title, `waiting` (1: titles wait for gdb at their start) and `held` as JSON, asked without stopping the console |
| debug | `make debug` (gdb in the terminal), or F5 in VS Code with the extension in `../vscode_extension/` |
| wait for the debugger | `bin/xodk wait HOST[:PORT] --timeout 60` |
| see the screen | `bin/xodk screenshot HOST[:PORT] OUT.png`: the frame on screen as a PNG, while the title runs (about 2 s at 720p). `--wait-for-title NAME` first waits until that title runs and draws. The PNG has the TV's shape: 480-line frames are stretched to 16:9 when the console is set to widescreen (`aspect` in the printed JSON; `--aspect 4:3` for a 4:3-only title), so at 480 lines a title follows that setting (SDL's `XODK.display.widescreen`) with a 16:9 projection |
| ask the debugger | `bin/xodk monitor HOST[:PORT] COMMAND...` (the monitor commands below) |
| what the console holds | `bin/xodk console info`: the dash's facts, the dev builds and the title folders, as JSON |
| list a folder | `bin/xodk console list PATH` (`/` for the drives) |
| start something | `bin/xodk console launch NAME_OR_PATH`: a dev build by name, or any XBE or folder (`E:\Apps\X`), without waiting for gdb |
| **back to XODK Dash** | `bin/xodk console dash`: ends whatever runs and starts the dash (through its FTP server, else through the debugger) |
| delete a dev build | `bin/xodk console delete NAME` |
| restart the console | `bin/xodk console reboot` (cold restart) |
| gdb over a serial cable | `bin/xodk serial-bridge /dev/ttyUSB0`, then gdb at `localhost:2159` |

XODK Dash's FTP server also takes `SITE` commands directly: `SITE LAUNCH PATH`, `SITE INFO`, `SITE TITLES`, `SITE EXTENSIONS`, `SITE EXTENSION NAME ON|OFF`,
`SITE REBOOT`, `SITE POWEROFF`, `SITE DASHBOARD` (`../tools/xodk_dash/README.md`). Paths over FTP are `/E/XODK-DEV/...`
(`SITE LAUNCH /E/XODK-DEV/NAME/default.xbe`); this release's dash also takes `E:\XODK-DEV\...`. A running title has no FTP
server: start the dash first (`console dash`), copy, then launch again. The `console` commands find the FTP server
themselves (`--ftp`, `XODK_FTP`, else a broadcast) and retry a first connection for a few seconds.

## The debugger (`oxos_gdb`)

gdb (`gdb-multiarch`; `i386-elf-gdb` on macOS, w64devkit's `gdb` on Windows) speaks to it over the network (TCP 2159) or a serial cable. It debugs any title, the kernel too:
breakpoints (before the title starts as well), single steps, watchpoints of any size (four debug registers), threads with
their stacks, registers including x87 and SSE, memory reads, writes and searches, `call`, and it follows the console from
one title into the next.

| Monitor command (`monitor ...` in gdb, `-exec monitor ...` in VS Code, or `bin/xodk monitor`) | Does |
|---|---|
| `info` | one line: `name`, `ip`, `mac`, `port`, `transport`, `attached` (a client is connected; the connection asking counts), `peer` (that client's address), `waiting` (the setting, 1: titles stop at their first instruction until gdb attaches), `held` (1: a title is held for gdb right now, at its start or a bug check), `kernel`, `title_id`, `title_name` (percent-encoded), `title` (its path). `bin/xodk status` prints it as JSON |
| `display` | the frame buffer on screen (address, size, pitch, format), whether the GPU is idle, and (oxos_gdb 1.2.2) the output's `aspect` and the console's `widescreen_setting`: what the screenshot reads |
| `launch PATH` | starts another XBE when gdb continues (`launch C:\OXOS\apps\xodk_dash.xbe` brings the dash back) |
| `title NAME` | the title this session debugs (the one whose path contains NAME): needed when attaching by hand while another runs |
| `symbols FILE` | names the title's symbol file for gdb's library list |
| `wait on` / `wait off` | every start of the title waits for gdb at its first instruction, or not; holds over `wait_for_gdb` in `oxos_gdb.ini` until a cold boot |

- **Attach and look, without a person:** gdb's batch mode stops the title, prints, and lets it run on:
  ```
  timeout 60 gdb-multiarch -batch build/debug/bin/main.elf -ex 'target extended-remote HOST:2159' \
      -ex 'info threads' -ex 'thread apply all bt' -ex 'info registers' -ex 'detach'
  ```
  `x/16xw ADDR`, `print variable`, `info locals` (with `frame N`) and `list` work the same way. `run` in that session starts
  the title again; `-ex 'break file.cpp:123' -ex 'continue'` waits for a line to be reached (give `timeout` enough time).
- **A crash:** with gdb attached the debugger stops at the faulting instruction with its source line (exceptions as
  `SIGSEGV`/`SIGILL`/`SIGFPE`-like stops, a bug check as its own stop), and `bt` shows how it got there. Without gdb, turn on
  crash dumps (`save_crash_dump = yes` in `oxos_gdb.ini`): the console saves its memory to `C:\OXOS\crash\*.crash`, which
  FTP copies off; OXOS's crash dump tool (OXOS's `kernel/README.md`, "Crash dumps") turns one into a report or an ELF core.
- **All-stop:** while gdb holds the title, the whole console stops (audio, video, network). Detach or continue promptly.
  Ctrl-C breaks into a running title, except one hung with interrupts off: that needs a power cycle, which only a person can do.
  Every stop (a gdb attach, a screenshot, `bin/xodk monitor`) pauses the title for a moment (a 720p screenshot 0.5 to
  2 s; `status`, `log` and `--wait-for-title`'s watching stop nothing): its clock jumps over
  the pause, so clamp the frame time a title steps its world by (to 0.1 s, say), sound may stutter, and polling state
  with gdb every second changes what it measures. Keep gdb sessions short and few, and end every one with `detach`;
  a gdb that dies without detaching counts as detached (OXOS v0.6.9 on: its breakpoints come out and the title runs on).
- **gdb and C++:** globals in an anonymous namespace need quotes: `print '(anonymous namespace)::state'`. A libc++
  `std::atomic` holds its value in `__a_.__a_value`. `printf "%f %d\n", a, b` prints several values on one line, easy to
  parse. A release build's symbols are in `build/bin/main.exe`; `-ex 'set sysroot'` drops the file-transfer warning, and
  the warning about the kernel's libraries' symbols is harmless.
- **The title's network stays up** under the debugger (XODK's driver shares the card). A title with its own network driver
  takes the card: debug it over serial.
- **Debug builds** put the title's code at -O0 with full symbols in `build/debug/bin/main.elf`; the SDK's libraries stay
  optimised.

## Seeing what the title does

- **Its screen:** `bin/xodk screenshot`, then open the PNG. Do this after every visual change, a few seconds into the run, and
  compare it with what was intended. Black or half-drawn pictures are bugs. It works in xemu too; an xemu folder set up with an
  OXOS older than 0.6.8 answers "no `monitor display`": run `make xemu_setup` again for the newest release.
- **Its output:** OpenGL errors appear there too (the first from each place, naming the function), so read it when
  something is not drawn. `xodk::debug::output::Print` (and `printf`) reach gdb's console, the serial port and the debugger's log
  (`bin/xodk log HOST`); `Print` uses the kernel's formatter, which has no floating point (`printf` and `snprintf` have
  it). Debug output never makes a title wait (OXOS v0.6.9 drops text no one can take). `xodk::debug::screen::Print`
  writes text on the screen without a GPU context. A title run by a person keeps its log in a file too
  (`E:\XODK-DEV\NAME\log.txt`, `fflush` after each line), fetched over FTP once the dash is back.
- **Its numbers:** log a line once a second: frame time, CPU time, GPU time (a `GL_TIME_ELAPSED` query), draws, triangles,
  push buffer waits (`gpu::GetPushBufferStatistics`), free memory (`xodk::runtime::memory::GetAvailableMemoryBytes`). In an
  OpenGL title `<xodk/graphics/gl/frame_statistics.hpp>` does all of it: `gl::CreateFrameStatistics` with a log file,
  `gl::BeginFrame` and `gl::EndFrame` around each frame. Put `gl::BeginPass(statistics, "name")` and
  `gl::EndPass(statistics)` around each pass (up to 8 per frame): its GPU time goes on the same line, with the untimed
  rest, and the title's own timer queries can still run. Set `slowFrameMilliseconds` (about 21 at 60 fps) so each
  slow frame gets a line of its own, and log `xodk::GetVersion()` (the SDK the title was built with) at start.
- **Without stopping it:** `bin/xodk log HOST` prints the title's debug output as it comes (the debugger's log, OXOS's
  OXOS v0.6.9 or later), and `--until "NAME: done" --seconds 120` ends a test run on its last line. It starts from
  now and says how much earlier text the debugger keeps: add `--all` to get a run's first lines too. `--timestamps`
  stamps each line with the PC's time, and `--file PATH` appends everything to one file across title restarts.
  A title that reports on itself is one an agent can tune; then let the console decide (xemu's timer queries return 0).
  The debugger keeps 16 KB: print a summary line at the end of a load (counts, sizes, free memory at its worst point)
  rather than a stream during it.
- **Profiling:** `../AGENTS.md`, "Profiling an agent can drive itself", and [`docs/profiler.md`](../docs/profiler.md).
- **A title that will be play-tested** (by an agent with `xodk pad`) prints `NAME: ready` once it reads its pads, and a
  line for each state change (title screen, playing, paused, menu) and each input it acted on. Then a lost press is
  seen as one, not guessed from screenshots. Keep it sparse: the debugger keeps the last 16 KB of text, and a line per
  frame in a long automated run pushes lines out before `xodk log` reads them ("bytes of the log were lost").
- **Self-checking test titles:** print `NAME: PASS check` or `NAME: FAIL check (detail)` per check and
  `NAME: done, N passed, M failed` at the end, and wait for that line (with a timeout).
- **xemu specifics:** a pad chord that includes BACK is sometimes missed in xemu, so end scripted runs with chords that
  leave BACK out. Its audio effects play only with "Use DSP" on, and files reach it at about 0.2 MB/s: put large data
  on its disk rather than sending it every run.


## Lights-off: building, playing and checking a title with no one at the console

With the set-up done once, an agent can build a title, start it, play it, look at it and measure it with nobody at the
console, the pad or the screen. The order:

1. **Check:** `bin/xodk doctor`. Every line must say `ok` (on a console, `oxos_gdb` and, for its controller, `oxos_usb`).
   What it cannot fix from here it says to ask the person for (a udev rule, root).
2. **The target:** a console (`bin/xodk discover --save` once), or `make xemu` and `XODK_TARGET=xemu` for every command.
3. **Build and start:** `make -j$(nproc) && make run`. The title starts at once, nothing waits for gdb.
4. **Plug the pad in** before the title reads its controllers: `bin/xodk pad --console HOST plug` on a console (OXOS's
   remote pad; `--player 2` for another port), or nothing in xemu (its pad is plugged in from the start). The first
   command plugs the pad in and waits 2 s for the title to find it: presses before that are lost.
5. **Wait until it takes input:** the title prints `NAME: ready` once it reads its pads ("Seeing what the title
   does" above). `bin/xodk log HOST --until "NAME: ready" --seconds 60`. Where `log` cannot reach (xemu's older debugger):
   `bin/xodk screenshot OUT.png --wait-for-title NAME`, then look at the picture: it must show the screen that takes input.
6. **Play:** `bin/xodk pad [--console HOST] press START`, `stick LEFT 1 0 1`, `trigger RIGHT 1 0.5`, or a script
   (`bin/xodk pad play walk.pad`: one command per line, `wait SECONDS` lines). Presses last 0.5 s; hold 0.5 to 1 s in xemu.
   Chords: hold each part (`down BACK`, `down BLACK`, `trigger LEFT 1`, `trigger RIGHT 1`, no seconds), then `release`. `bin/xodk pad state` says what is held and, on a console,
   what the console answered.
7. **Check what happened:** the title logs each state change and each input it acted on, so
   `bin/xodk log HOST --grep NAME --seconds 5` shows whether a press landed. A picture: `bin/xodk screenshot HOST OUT.png`
   (it pauses the title for a moment; space them a few seconds apart).
8. **Measure:** the frame statistics line in the log (`--grep NAME`), per pass with `gl::BeginPass`, and the profiler
   (`make profile`, `../AGENTS.md`). Judge speed on a console only.
9. **Repeat** from 3 for the next change; a title that hangs or crashes: "Recovering a console" below.
10. **Finish:** `bin/xodk pad --console HOST unplug`, then `bin/xodk console dash` (XODK Dash back) or
    `bin/xodk console poweroff` (`make xemu_stop` for xemu). Leave the console as the person left it.

**Large titles and long sessions** (the Quake3 port ran 35 measured runs in an afternoon this way):
- Send hundreds of MB of data to the console once, in one FTP session (about 11.7 MB/s to a 1.6's hard disk), then only
  the XBE and a configuration per run (under a second). In xemu boot an ISO of the folder (`bin/xodk xemu start --iso`):
  files reach xemu at about 0.2 MB/s.
- An unattended run: send, start, wait, read the log (`bin/xodk log HOST --all`: without `--all` it starts from now),
  `bin/xodk console dash`. About 100 s a run.
- Each run's configuration sets every setting it depends on, and changes one thing: settings a title saves carry into
  the next run, and comparisons of several settings in one run, or timed by script waits, misled more than once.
- A run's configuration must not change settings the title saves for its user: set them on the command line or in a
  file the run removes, and check the saved settings afterwards.
- Match the result line by text only it has: a word such as `seconds` or `frames` also matched a load-time line and
  an audio line.
- With AI players or physics no two runs repeat: compare at equal draws per frame, or freeze them for a controlled scene.
  A screenshot proves what was on screen; it pauses the title, so never take one during a timed stretch.
- Stop processes by PID: `pkill -f` and `pgrep -f` match the agent's own command line, which contains the pattern.

What still needs a person: the OXOS BIOS itself, a power cycle of a console that answers nothing, holding B for safe mode,
and the root commands `doctor` prints (`/dev/uinput` for xemu's pad). Ask for them in one message, at the start.

## Recovering a console

| State | Do |
|---|---|
| a title runs, the debugger answers | `bin/xodk console dash --ftp ... --console HOST` |
| the title does not react to the pad | `bin/xodk pad --console HOST state` (what the console answered); `doctor` (is `oxos_usb` on?); `unplug`, then `plug` again, 2 s before the next press |
| a title waits for gdb at its start (black screen, `bin/xodk status` says `waiting` 1) | attach and `continue`, or `bin/xodk monitor HOST wait off` and `console dash`; `make run` turns the wait off itself |
| gdb attached and stopped | `detach` (the title runs on) or `monitor launch C:\OXOS\apps\xodk_dash.xbe` then `continue` |
| XODK Dash answers, the debugger does not (`debugger=disabled` in `discover`) | `bin/xodk console extension oxos_gdb on --reboot` |
| nothing answers (FTP, debugger) | first check the ports (`bin/xodk wait HOST --timeout 30`); a console with no network address or a hard hang needs a power cycle: ask the person |
| a title runs with the debugger off, or the console boots into something that answers nothing | ask the person to switch the Xbox on **holding B**: OXOS starts in safe mode, in its boot manager, from where they can start XODK Dash (FTP) or turn the debugger extension on with the pad. Then carry on from the rows above |
