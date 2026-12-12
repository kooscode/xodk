# Building titles with XODK: a guide for coding agents

This file is for an AI coding agent (Claude Code, or any agent that reads it) helping someone make a title for the original
Xbox with the XODK SDK in this folder. It sums up what the SDK's documents say, in the order an agent needs it, and points to
them for the details. Paths here are relative to this `xodk/` folder.

**Read before writing code:** [`README.md`](README.md) (the API at a glance), [`PERFORMANCE.md`](PERFORMANCE.md) (all of
it: it is short, and every rule in it was measured on a console), then the topic page for what the title does
([`docs/`](docs/)), the sample closest to it ([`samples/README.md`](samples/README.md)), and the code style the SDK and the
samples are written in ([`docs/cpp_style.md`](docs/cpp_style.md), section 11 here).

**Never start writing code before reading these guides.** Code that was written without following them is hard to change
later. Follow them every time, unless the person explicitly says otherwise. When the person
asks for something that breaks them, warn them first: say that it goes against XODK's best practices and why doing it
their way would be worse. If they still want it their way, that is fine: do it their way.

## 1. The machine

- **CPU:** Pentium III at 733 MHz: MMX and SSE, **no SSE2**. Use `float` and the `f` functions (`sinf`, `sqrtf`), not `double`.
- **GPU:** the NV2A (a GeForce 3 relative): vertex programs, eight register combiner stages, four texture units with texture
  shaders, Z-cull, DXT textures. It is fast at what it does in hardware and slow at anything the CPU must do for it.
- **Memory:** 64 MB shared by everything: the kernel, the title, its heap, every framebuffer, texture, vertex buffer and
  sound. The bus is shared too, so colour, depth, textures and the CPU compete for bandwidth.
- **Audio:** the APU mixes, pitches, envelopes and positions (HRTF 3D) up to 256 voices in hardware; a DSP runs effects.
- **Video out:** 480i/480p at 640 x 480 or 720 x 480, 720p, 1080i, at 32, 16 or 15 bits a pixel.
- **Storage:** `D:` is the title's own folder (or disc), `E:` the hard disk (saves under `E:\UDATA`). FATX names: at most
  42 ASCII characters, paths at most 259 bytes.

A title that respects this runs at 60 fps with rich effects. One that treats the console as a small PC runs at 15.

## 2. Golden rules

1. **PERFORMANCE.md is the rulebook** for drawing each effect the fast way. Follow it from the first line of code, not as
   a clean-up at the end. Re-read the section that matches what you are about to build (fill, draws, textures, memory,
   CPU). It is not a reason to leave an effect out: rule 14 says when effects are traded for speed.
2. **xemu is neither a speed nor a correctness reference** (PERFORMANCE.md section 1). It runs on the PC's GPU, ignores
   Z-cull and tiles, does not dither and accepts things the NV2A refuses. Develop in xemu for speed of iteration; **judge
   speed and pictures only on a console.**
3. **Find what bounds the frame before optimising:** CPU, GPU, or the wait between them. A GPU saving does nothing for a
   CPU-bound frame and the other way round.
4. **Use what the SDK provides, never your own copy:** `xodk.hpp` APIs, SDL3, OpenGL, cglm-shaped maths in `xodk::math`, the
   bundled zlib, libpng, libjpeg and FreeType, the image and DDS loaders, the video decoder, the safe-save, INI, JSON and zip
   modules. A second zlib or FreeType is a link error. Menus, options, dialogs, lists and on-screen keyboards come from XODK
   UI (`xodk::ui`, "Menus and tool screens" in section 5), skinned with its theme, never drawn by hand.
5. **Compress textures, mipmap them, use power-of-two sides** (section 5 here).
6. **16-bit colour first** (R5G6B5 with dithering) unless the picture truly needs 32: it halves bandwidth and framebuffer memory.
7. **Draw opaque things front to back**, sky last, so Z-cull rejects hidden pixels before they are textured.
8. **Fewer, bigger draws from buffer objects**, sorted by state. No `glBegin`/`glEnd` for more than a few dozen vertices.
9. **Never read GPU memory back on the CPU** (`glReadPixels` in a frame, CPU copies of render targets).
10. **A splash first, then load behind it.** The screen is black from the launch until the title's first swap, so swap a
    splash before loading anything and keep it moving (a meter, an animation) while the title loads (PERFORMANCE.md
    section 3; `showcase/neon_alley`). Allocate everything up front behind it: textures, render targets, buffers,
    sounds, and touch each once before the first real frame.
11. **Every wait has a timeout** (sockets, files on slow media, polling loops, threads), and every result is checked: the
    APIs return `[[nodiscard]]` enums with a `Describe...` function that names the failure; log it.
12. **Write "title", not "game", and use only art, music and names the user owns or that are openly licensed.**
13. **Make it look stunning, with the NV2A's whole feature set from the start:** register combiners, texture shaders,
    vertex programs, render targets and shadow maps ([`docs/effects.md`](docs/effects.md) maps each look to its feature,
    a sample and its cost; section 5 here has a 3D title's default look). Fixed function is a fallback, never a finished
    look: a title's pictures make or break it as much as its play, and GPU time left over goes into effects.
14. **Looks and function first, then fast.** Build a title in two phases:
    1. **Working and stunningly gorgeous:** amazing graphics, and play mechanics that are intuitive and amazing. Give it the
       absolute best visuals possible, and accept a lower frame rate to get them.
    2. **Fast and still great looking:** once all the graphics, visual effects and mechanics are in, make it go fast and
       trim the fat: find the trade-offs that give the most speed for the least loss of look, keeping the title as
       stunning as possible. **Never cut a visual effect without asking the person.** Give them options with measured
       trade-offs (which effect buys how many milliseconds and frames a second, measured on a console) and recommend what
       to keep based on what the title is about: a racing title may need fog least, and particles, reflections, bump
       mapping and specular lighting most.
    `showcase/neon_alley` was made this way: its full effects (A steps to them) looked and felt right before it was fast,
    then trades such as 16-bit colour for 32-bit made it fast (21.3 to 17.0 ms a frame on a console, PERFORMANCE.md
    section 2).

**Before calling a title done**, check it against this list and fix what fails:
1. 16-bit colour, unless the picture needs 32 (and the reason is written down)?
2. Depth as Z24S8 where fill matters (Z-cull)?
3. Render targets BGRA, as small as the effect allows?
4. Every static mesh in a buffer object or display list?
5. Textures compressed, mipmapped, power-of-two?
6. Frame, CPU and GPU time logged once a second, and the frame inside its budget on a console?
7. Each pass measured after adding it (`gl::BeginPass`/`gl::EndPass`), on a console? Copied effects re-tuned (a glow's
   strength depends on how much of the screen emits)?
8. The GPU budget spent? A 3D title at 5 ms of a 16.7 ms frame is not done: list which of `docs/effects.md`'s looks it
   uses and why the others do not fit, and add effects until the GPU's frame is about 11 to 13 ms on a console.
9. A splash on screen within a fraction of a second of the start, loading behind it, never a frozen or black screen?
10. Heavy work off the main thread?
11. Regular logging to a file, not only to the debugger?
12. Music and effects balanced against each other (normalised assets, one gain per voice)?
13. Tried as a player would start it: `make run` (no wait for gdb), from XODK Dash, with a screenshot of each screen shown
    to the person, naming the NV2A features behind each look, before calling a visual change done?

## 3. A title's project

```make
XODK_TITLE := My Title                         # the name the dashboard shows
XODK_TITLE_ID := AB-001                        # two letters and a number, or eight hex digits: names the saves folder
XODK_SOURCES := src/main.cpp src/world/world.cpp  # every source, relative to the Makefile
XODK_DISC_FILES := assets/sounds assets/music  # files and folders copied into build/xbox/ (the title's D:)
XODK_TEXTURES := assets/textures/wall.png      # pictures compressed into DDS files at build time (section 5)
include /path/to/xodk/xodk.mk
```

By default, lay the title's folder out as [`docs/cpp_style.md`](docs/cpp_style.md) section 3.1 shows: `src/` by functional area with
each header beside its code, `assets/` for everything the title loads, `third_party/` for other people's code (a pinned
release the Makefile fetches, else a submodule pinned to a commit, rather than a copy), and `build/` for all output,
ignored by git. These are defaults weighed in context: where the title needs something else, write the reason down
beside it. Check the pins for newer versions when working on what uses them, and tell the person; a pin moves only on their word.

Every setting is listed at the top of [`xodk.mk`](xodk.mk). The ones an agent reaches for:

| Setting | Use |
|---|---|
| `XODK_EXCEPTIONS := yes` | C++ exceptions in the title's code (off by default; costs unwind tables) |
| `XODK_THREAD_STACK_SIZE` | the stack of threads made without a size (128 KB by default) |
| `XODK_MEMORY_128MB := yes` | use a 128 MB console's extra memory for the heap (GPU memory stays in the first 64 MB) |
| `XODK_CA_BUNDLE := yes` | the certificate authorities on the disc, for HTTPS |
| `XODK_CXXFLAGS_EXTRA`, `XODK_CFLAGS_EXTRA`, `XODK_LIBRARIES_EXTRA` | extra flags and archives |
| `XODK_TEXTURE_OPTIONS` | options for every picture in `XODK_TEXTURES` (`--format dxt5`, `--no-mipmaps`, ...) |
| `XODK_DEBUG := yes` | the debug build in `build/debug/` (the title's code at -O0) |

- `make` writes `build/xbox/` (`default.xbe` and the data files: what goes on the console); `make iso` builds a disc image of the title that
  xemu or an ISO launcher can mount, in `build/<XODK_TITLE>/` (beside it, XODK's ISO launcher as `default.xbe`).
- The build checks that the title imports only the retail kernel's functions; that is not optional.
- `main` runs with a 256 KB stack; more with `extern "C" const unsigned long xodk_main_thread_stack_size = ...;`
  ([`docs/porting.md`](docs/porting.md)).
- Start a new title by copying the zip's `hello_world/` folder (beside `xodk/`) to a folder of its own beside `xodk/`, or copy
  the sample closest to the idea (section 10). Keep its `CLAUDE.md`: its `@../xodk/CLAUDE.md` line brings this guide in.

## 4. The loop: build, run, look, debug, measure

An agent can drive the whole loop itself: build, send the title to a console or xemu, play it with a virtual controller,
watch it, read its log, stop it, attach gdb, bring the dashboard back, and start again ("Lights-off" below puts it in
order). Everything below runs from a terminal; wrap every command an agent runs in `timeout`, because a console that hangs
does not answer.

### The set-up it needs

**First, in a new SDK folder:** `bin/xodk doctor`. It checks LLVM 21, Python, gdb, xemu, `/dev/uinput`, and every console on
the network (its dash, its debugger, the wait for gdb), and says what to fix.

**Then ask the person: run on their Xbox, in xemu on this PC, or both?** If `bin/xodk discover` finds a console, offer it.
With no console, use xemu. Offer to show it: xemu in a window they can watch (`make xemu`), or without one
(`XODK_XEMU_WINDOW=no`; the default on a server). Develop in either; judge pictures and speed only on a console (golden
rule 2), and when there is none, say that the speed and pictures are xemu's.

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
  than the SDK's. [`docs/debugging.md`](docs/debugging.md) has the details.
- **Or xemu as a console**, all from a terminal (VS Code's extension runs these same commands):
  1. `bin/xodk xemu install` once: xemu for this user (Linux: the release's AppImage in `~/.local/bin`; macOS: Homebrew).
  2. `make xemu_setup` once: OXOS's latest release and its xemu disk (about 16 MB), the debugger on, XODK Dash. No MCPX
     ROM or other file is needed.
  3. `make xemu` (a window) or `XODK_XEMU_WINDOW=no make xemu` (headless). It returns once the console's debugger and
     dash answer (about 20 s).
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

### Commands

| Do | Command |
|---|---|
| build | `make -j$(nproc)` (no warnings left behind); `make XODK_DEBUG=yes` for the debug build in `build/debug/` |
| **send and run** | `make run` (or `bin/xodk deploy build/xbox --name NAME --no-wait`): sends to `E:\XODK-DEV\NAME` and starts it at once, turning the debugger's wait for gdb off. The usual choice |
| send for gdb | `make deploy` (no `--no-wait`): the title waits at its first instruction, a black screen, until gdb attaches. Only when gdb is about to attach |
| find consoles | `bin/xodk discover`: XODK Dash's and the debuggers' addresses as JSON |
| the title as a disc | `make iso`: a disc image of the title in `build/<XODK_TITLE>/`, beside XODK's ISO launcher (`default.xbe`); `bin/xodk deploy build/My_Title --name NAME --no-wait` sends that folder and starts the launcher, which mounts the ISO and launches the title on ISO compatible kernels like OXOS. `bin/xodk isonator` makes a launcher for other images |
| drive the controller (xemu on Linux; a console with `--console HOST`) | `bin/xodk pad press A`, `bin/xodk pad stick LEFT 1 0 0.5`, `bin/xodk pad play FILE` (one command a line, `wait SECONDS` lines), `bin/xodk pad release`, `bin/xodk pad state`, `bin/xodk pad unplug` / `plug` (the controller pulled out or plugged in): controller port 1 of the xemu in `~/.xodk/xemu` (`--xemu FOLDER` for another), or with `--console HOST [--player N]` a real console's, through OXOS's remote pad (`oxos_gdb` and `oxos_usb` on; it answers with what is missing). `xodk xemu start` makes this virtual pad by default when xemu runs offscreen (`--pad` with a window). It needs write access to `/dev/uinput`, and `xodk pad` says how to get it. Buttons: `A B X Y BLACK WHITE START BACK LEFT_THUMB RIGHT_THUMB`; stick Y is up. Check the result with a screenshot or the title's log. With pads, an agent can play-test: start, press START, play a script, screenshot, read the log. Presses last 0.5 s by default; in xemu, where titles run slowly, hold 0.5 to 1 s. The pad is for getting through screens and menus (start, confirm, pause, back) more than for real-time play. Before pressing, wait until the title reads input: its `NAME: ready` line (below) through `bin/xodk log --until`, or, where `log` cannot reach (xemu's older debugger), a screenshot that shows the screen that takes input, not just any picture |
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
`SITE REBOOT`, `SITE POWEROFF`, `SITE DASHBOARD` (`tools/xodk_dash/README.md`). Paths over FTP are `/E/XODK-DEV/...`
(`SITE LAUNCH /E/XODK-DEV/NAME/default.xbe`); this release's dash also takes `E:\XODK-DEV\...`. A running title has no FTP
server: start the dash first (`console dash`), copy, then launch again. The `console` commands find the FTP server
themselves (`--ftp`, `XODK_FTP`, else a broadcast) and retry a first connection for a few seconds.

### The debugger (`oxos_gdb`)

gdb (`gdb-multiarch`) speaks to it over the network (TCP 2159) or a serial cable. It debugs any title, the kernel too:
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

### Seeing what the title does

- **Its screen:** `bin/xodk screenshot`, then open the PNG. Do this after every visual change, a few seconds into the run, and
  compare it with what was intended. Black or half-drawn pictures are bugs. It works in xemu too; an xemu folder set up with an
  OXOS older than 0.6.8 answers "no `monitor display`": run `make xemu_setup` again for the latest release.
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
  `gl::EndPass(statistics)` around each pass (up to 8 a frame): its GPU time goes on the same line, with the untimed
  rest, and the title's own timer queries can still run.
- **Without stopping it:** `bin/xodk log HOST` prints the title's debug output as it comes (the debugger's log, OXOS's
  OXOS v0.6.9 or later), and `--until "NAME: done" --seconds 120` ends a test run on its last line.
  A title that reports on itself is one an agent can tune; then let the console decide (xemu's timer queries return 0).
- **A title that will be play-tested** (by an agent with `xodk pad`) prints `NAME: ready` once it reads its pads, and a
  line for each state change (title screen, playing, paused, menu) and each input it acted on. Then a lost press is
  seen as one, not guessed from screenshots. Keep it sparse: the debugger keeps the last 16 KB of text, and a line per
  frame in a long automated run pushes lines out before `xodk log` reads them ("bytes of the log were lost").
- **Self-checking test titles:** print `NAME: PASS check` or `NAME: FAIL check (detail)` per check and
  `NAME: done, N passed, M failed` at the end, and wait for that line (with a timeout).
- **xemu specifics:** a pad chord that includes BACK is sometimes missed in xemu, so end scripted runs with chords that
  leave BACK out. Its audio effects play only with "Use DSP" on, and files reach it at about 0.2 MB/s: put large data
  on its disk rather than sending it every run.

### Lights-off: building, playing and checking a title with no one at the console

With the set-up done once, an agent can build a title, start it, play it, look at it and measure it with nobody at the
console, the pad or the screen. The order:

1. **Check:** `bin/xodk doctor`. Every line must say `ok` (on a console, `oxos_gdb` and, for its controller, `oxos_usb`).
   What it cannot fix from here it says to ask the person for (a udev rule, root).
2. **The target:** a console (`bin/xodk discover --save` once), or `make xemu` and `XODK_TARGET=xemu` for every command.
3. **Build and start:** `make -j$(nproc) && make run`. The title starts at once, nothing waits for gdb.
4. **Plug the pad in** before the title reads its controllers: `bin/xodk pad --console HOST plug` on a console (OXOS's
   remote pad; `--player 2` for another port), or nothing in xemu (its pad is plugged in from the start). The first
   command plugs the pad in and waits 2 s for the title to find it: presses before that are lost.
5. **Wait until it takes input:** the title prints `NAME: ready` once it reads its pads (section "Seeing what the title
   does"). `bin/xodk log HOST --until "NAME: ready" --seconds 60`. Where `log` cannot reach (xemu's older debugger):
   `bin/xodk screenshot OUT.png --wait-for-title NAME`, then look at the picture: it must show the screen that takes input.
6. **Play:** `bin/xodk pad [--console HOST] press START`, `stick LEFT 1 0 1`, `trigger RIGHT 1 0.5`, or a script
   (`bin/xodk pad play walk.pad`: one command a line, `wait SECONDS` lines). Presses last 0.5 s; hold 0.5 to 1 s in xemu.
   Chords: hold each part (`down BACK`, `down BLACK`, `trigger LEFT 1`, `trigger RIGHT 1`, no seconds), then `release`. `bin/xodk pad state` says what is held and, on a console,
   what the console answered.
7. **Check what happened:** the title logs each state change and each input it acted on, so
   `bin/xodk log HOST --grep NAME --seconds 5` shows whether a press landed. A picture: `bin/xodk screenshot HOST OUT.png`
   (it pauses the title for a moment; space them a few seconds apart).
8. **Measure:** the frame statistics line in the log (`--grep NAME`), per pass with `gl::BeginPass`. Judge speed on a
   console only.
9. **Repeat** from 3 for the next change; a title that hangs or crashes: "Recovering a console" below.
10. **Finish:** `bin/xodk pad --console HOST unplug`, then `bin/xodk console dash` (XODK Dash back) or
    `bin/xodk console poweroff` (`make xemu_stop` for xemu). Leave the console as the person left it.

What still needs a person: the OXOS BIOS itself, a power cycle of a console that answers nothing, holding B for safe mode,
and the root commands `doctor` prints (`/dev/uinput` for xemu's pad). Ask for them in one message, at the start.

### Recovering a console

| State | Do |
|---|---|
| a title runs, the debugger answers | `bin/xodk console dash --ftp ... --console HOST` |
| the title does not react to the pad | `bin/xodk pad --console HOST state` (what the console answered); `doctor` (is `oxos_usb` on?); `unplug`, then `plug` again, 2 s before the next press |
| a title waits for gdb at its start (black screen, `bin/xodk status` says `waiting` 1) | attach and `continue`, or `bin/xodk monitor HOST wait off` and `console dash`; `make run` turns the wait off itself |
| gdb attached and stopped | `detach` (the title runs on) or `monitor launch C:\OXOS\apps\xodk_dash.xbe` then `continue` |
| XODK Dash answers, the debugger does not (`debugger=disabled` in `discover`) | `bin/xodk console extension oxos_gdb on --reboot` |
| nothing answers (FTP, debugger) | first check the ports (`bin/xodk wait HOST --timeout 30`); a console with no network address or a hard hang needs a power cycle: ask the person |
| a title runs with the debugger off, or the console boots into something that answers nothing | ask the person to switch the Xbox on **holding B**: OXOS starts in safe mode, in its boot manager, from where they can start XODK Dash (FTP) or turn the debugger extension on with the pad. Then carry on from the rows above |

## 5. Graphics

**Pick the layer:**
- 2D title: SDL3's renderer (`SDL_CreateRenderer`), on the NV2A ([`docs/sdl3.md`](docs/sdl3.md)), for menus and simple
  sprites. A 2D title that should look rich (glow, light, distortion, particles, parallax) draws with OpenGL in an
  orthographic projection instead: sprites as textured quads in buffer objects, and every effect below is open to it.
- 3D title: **OpenGL 1.5 through SDL** (`SDL_GL_CreateContext`) with the NV2A's extensions ([`docs/opengl.md`](docs/opengl.md)).
- Menus, tools, dashboards and 2D titles made of menus: XODK's widgets (`xodk::ui`: panels, tabs, buttons, lists, trees,
  dialogs, in a theme) on the canvas (`xodk::graphics::canvas`), with gamepad button events (`xodk::input::gamepad`); no
  SDL or OpenGL ([`docs/ui.md`](docs/ui.md), `samples/ui/ui_gallery`). The canvas owns the GPU while it is open: a 3D
  title draws its menus with OpenGL instead.
- Ports of OpenGL ES 1.1 code: `GLES/gl.h`. Expert work straight on the push buffer: `xodk::graphics::gpu`.

**Menus and tool screens: XODK UI first.** Any screen that is not drawn with OpenGL or SDL's renderer (a title's start
menu, options, save slots, a tool, a launcher, a 2D title made of menus) is built from XODK UI's widgets
([`docs/ui.md`](docs/ui.md)), not drawn by hand: tabs, panels, box and round buttons, button hints, lists, trees, menus,
radio buttons and choices, progress bars, lamps, dialogs, text boxes with the on-screen keyboard, and toasts already work
with every controller, at 480p and 720p, for a few dozen triangles each. Writing a menu, a scrolling list or a keyboard
again costs time and comes out worse.
- **Start from the closest sample** and change it: `ui_menu` (a start screen), `ui_settings` (options in tabs), `ui_saves`
  (a save manager), `ui_file_browser` (a tree and launching), `ui_text_editor` (editing lines on the keyboard),
  `ui_network` (addresses, URLs and logins), `ui_fonts` (a TrueType font), `ui_gallery` (every widget).
- **Make it the title's own with the theme, never by redrawing widgets.** Start from `ui::PlainTheme()`, change its
  fields and pass it to `ui::Open(theme)` (or `ui::SetTheme`): the accent's five shades, the text colours, panel glass
  and button plates, corner radii, glow strength, `capitals`, the tabs' label colours, the background (`NONE`,
  `GRADIENT`, `GRID` or `PICTURE` with the title's own art), `scanlines` and `darkSides`, and the font: the built-in
  Modern DOS 8x8 and 8x16, or the title's TrueType font (`canvas::LoadFontFile`). `ui_menu` (an orange accent),
  `ui_fonts` (Orbitron in every widget) and XODK Dash (`DashTheme` in `tools/xodk_dash/screen.cpp`: green glass, a grid,
  scanlines) are three looks from one set of widgets. Work the look out with the person, like a 3D title's.
- **The frame:** take the gamepad events (`gamepad::NextButtonEvent`), `ui::BeginFrame()`, draw back to front,
  `ui::EndFrame()` (it waits for the vertical blank). The widgets are immediate: the title keeps its state (which tab,
  which row) and the small state structures (`ui::TabsState`, `ui::ListState`, `ui::MenuState`, `ui::TextBoxState`,
  `ui::KeyboardState`) alive between frames, never as locals of the frame.
- **Lay out in logical units** from `ui::GetScreenArea()` (854 x 480, squeezed into 640 x 480 at 480p), never in pixels,
  and screenshot every screen at 480p and 720p. Content that slides or scrolls stays inside its panel with
  `ui::ClipScope`.
- **Short tools need no loop:** `ui::Ask`, `ui::Notify` and `ui::Wait` run their dialog's frames; `ui::Screen` adds a
  heading and printed lines (`Print`, `Choose`, `WaitForButton`).
- **Text entry:** a `ui::TextBoxState` typed with `ui::OpenKeyboard` (layouts `TEXT`, `EMAIL`, `URL`, `NUMBER`, `IPV4`)
  and `ui::PressKeyboard`.
- **Leaving:** `ui::PlayLaunch("STARTING " + name)`, then `title::LaunchTitle`; the controllers are stopped for the
  next title by themselves. A menu that starts tools and wants them back uses `title::LaunchTitleAndReturn`.
- **The one limit:** the canvas owns the GPU while it is open, so a title whose play is drawn with OpenGL or SDL's
  renderer draws its in-game menus and HUD with those (`gl::PrintString` for text).

**Set up the context for speed** (SDL GL attributes before the window; [`docs/opengl.md`](docs/opengl.md), "Context attributes"):
- `SDL_GL_RED_SIZE`/`GREEN`/`BLUE` 5/6/5 for 16-bit colour; depth 16 with no stencil for Z16, or 24 with 8 of stencil for Z24S8
  (Z24S8 keeps Z-cull for equal depths; prefer it where fill costs most).
- Triple buffering is the default. Swap interval 1 (60 fps) or 2 (a steady 30): a frame that misses 16.7 ms at interval 1
  alternates 30 and 60, which feels worse than 30.
- Multisampling multiplies framebuffers and fill: 2x at 720p draws 2560 x 720, about three times a pass's cost (a world
  pass went from 3.3 to 9 ms); 4x only at 480p. The same time buys more look as combiner effects.
- 720p costs 3.5 MB per 32-bit colour buffer, 1080i 7.9 MB: 480p or 720p is the sensible default, 1080i an option.

**The NV2A's own features beat extra passes** (PERFORMANCE.md section 4):
- Register combiners (eight general stages and the final combiner; `NV_register_combiners`, `NV_register_combiners2`):
  per-pixel lighting, bump, specular, fog in **one pass**.
- Texture shaders (`NV_texture_shader`, `NV_texture_shader2`): dependent reads for water, heat haze, reflections.
- Vertex programs (`ARB_vertex_program`): skinning, tangent-space lights, waves; free CPU time. `glClipPlane` clips an
  ARB program's draws (mirrors, water) only when the program applies the projection last (`state.matrix.mvp`, or
  projection times model-view): XODK works the plane out from the program's clip-space position. NV programs and
  `ARB_position_invariant` ones are not clipped (the debug output says so): clip those by alpha test
  ([`docs/effects.md`](docs/effects.md), "Planar floor reflection").
- Shadow maps (`ARB_shadow`) with `glPolygonOffset`; occlusion queries for flares and culling (read last frame's answer);
  framebuffer objects for post effects, **drawn into small targets** and added once.

**A 3D title's default look** at 720p and 60 fps, with what each cost in one title on a console
([`docs/effects.md`](docs/effects.md), "A default effects stack"):
- surfaces lit per pixel, bump-mapped, with specular (eight combiner stages): about 5 ms for a screen of them;
- a shadow map from the key light, 256 x 256: about 0.8 ms;
- bloom from small targets, added once: about 2 ms;
- water with a planar reflection rippled by an offset read: about 0.5 ms with a cheaply lit reflection and culled chunks;
- mist (two scrolling noise textures multiplied in the combiners): about 1 ms;
- rim light and specular on characters in the combiners: about 0.3 ms.

With the SDK's untimed 1 to 2 ms that is 11 to 13 ms (about 14 in busy scenes), still 60 fps; the cookbook lists what to
cut first. Art without normal maps gets them made from its
pictures (`docs/effects.md`), not left flat.

**Making it look great** is part of the work from the first frame, not a polish pass at the end:
1. **Decide the look** with the person before the code: the mood, the light (time of day, the key light, its colour),
   what shines, what reflects, what moves. Then give every surface and object a look from
   [`docs/effects.md`](docs/effects.md) (its first table maps looks to features, samples and costs).
2. **Build on the default stack**, copying the samples' code (`gl_per_pixel_lighting`, `gl_shadow`, `gl_water`,
   `gl_glow`, `showcase/neon_alley`), not on fixed-function lighting with plans to upgrade.
3. **Measure each pass** on a console (`gl::BeginPass`) and spend the frame: GPU time left under about 13 ms at 60 fps
   (or 28 ms at 30) goes into more looks. Over it, keep building the look; cutting waits for the second phase
   (rule 14), where the cookbook's "Quality tiers" list and the measured costs become options for the person.
4. **Look at it** with `bin/xodk screenshot` after each change, and judge it against this list:
   - light with contrast: per-pixel diffuse and specular, a clear key light, shadows that ground things (not blobs);
   - depth: fog or mist, darker and bluer with distance; reflections where surfaces are wet, polished or water;
   - glow and mood: emissive parts and lights bloom; colour grading in the scene's light colours and a vignette by a
     multiplying pass over the screen's edge (an additive bloom cannot darken or tint);
   - life: water, mist, flames, foliage and lights move; particles where things happen;
   - detail: mipmapped, normal-mapped textures, no stretched or blurry surface in view, no banding (16-bit is dithered);
   - edges: rim light on characters, Fresnel on water;
   - the title's own font and HUD art, not the debug text.
5. **Show the person** the screenshots, naming the NV2A features behind each look, and ask what to push further.

**Keeping it fast while it looks great** (PERFORMANCE.md has the numbers):
- The NV2A's features are the cheap way to a look: one eight-stage combiner pass beats several blended passes, a texture
  shader's offset read beats a CPU-made texture, a vertex program beats CPU animation.
- Fill is the usual limit at 720p: Z-cull (24-bit depth, opaque front to back), 16-bit colour, effects drawn into small
  targets and added once, blended full-screen layers merged.
- Vertices are the next: a pass that draws geometry again (reflections, shadows, see-through walls) pays its vertex program
  again, so cull it to what the pass needs and light it with a short program.
- The CPU feeds it all: buffer objects, few draws sorted by state, 4-byte or float attributes, no read-backs.

**Textures:**
- Put the pictures in `XODK_TEXTURES`: the build writes DDS files of DXT blocks with every mipmap level (DXT1 for opaque,
  DXT1 with one-bit alpha for cut-outs, DXT5 for smooth alpha). At run time:
  ```cpp
  xodk::graphics::image::CompressedImage wall;
  if (xodk::graphics::image::LoadDDS("D:\\art\\wall.dds", &wall) == xodk::graphics::image::LoadResult::SUCCESS) {
      glBindTexture(GL_TEXTURE_2D, texture);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
      xodk::graphics::gl::UploadCompressedImage(wall);
  }
  ```
  DXT1 is an eighth of 32-bit. Other tools' DDS files load too; `bin/texture_compressor` runs by hand for cube maps
  (`--cube-map +X -X +Y -Y +Z -Z OUT.dds`). Pixels made at run time: `image::Compress` on a worker thread.
- **Power-of-two sides** (swizzled, mipmapped, fastest). Other sizes are linear, unmipmapped and clamped.
- Grey pictures as `GL_LUMINANCE`/`GL_LUMINANCE_ALPHA`, not RGBA. Render targets made as `GL_BGRA`.
- Big surfaces (floors, terrain): split into a grid of tiles with small texture coordinates, not one huge quad repeating
  its texture hundreds of times.

**Text on screen** (scores, menus, a debug HUD): `<xodk/graphics/gl/text.hpp>`, `gl::CreateTextFont` once, then
`gl::PrintString(font, x, y, style, "%d", score)`: one draw a string, the title's GL state kept (`.scale = 3` reads well at
720p). It is for debug HUDs,
menus in tools and overlays (`.outlineColor` adds an outline in the same draw); a title with a look of its own draws its
own font.

**Draws** (PERFORMANCE.md sections 5 to 7): XODK's OpenGL sends only changed state, so sort by texture and combiner setup;
buffer objects or display lists for anything that does not change every frame; 16-bit indices with
`glDrawRangeElements`; vertex attributes as floats or 4-byte groups (3-byte colours are converted on the CPU every draw);
merge static geometry; cull in chunks of about 1 000 triangles (tile and voxel worlds: index runs by small regions,
`docs/effects.md`); bake static lighting. If the CPU waits for the push buffer
with many triangles, `gpu::SetPushBufferSize(2 * 1024 * 1024)` before the window.

**The hardware's rules** (PERFORMANCE.md section 9) are obeyed by XODK's OpenGL and SDL renderer; a title that writes push
buffer methods itself must obey them all. The ones an OpenGL title still meets: enable the depth test explicitly, texture
coordinates drift slightly down tall screen-aligned copies, the fixed-function specular power is not `pow`, and vertex
indices stay below 65 536 per draw.

## 6. Memory

- Budget it like a console title: the display mode, then textures, then everything else (PERFORMANCE.md section 11 has a
  720p table). Print `GetAvailableMemoryBytes()` at start, after loading, and in the per-second log.
- Depth buffer only if something draws with depth; double buffering saves a colour buffer when frames fit easily.
- Each thread costs its stack while it lives; join or reuse workers.
- Free parsed documents (JSON, XML) once read; stream big files instead of loading them whole.
- Title size: `<iostream>` costs 250 KB, `std::format` 430 KB, `SDL_Init` of everything about 950 KB
  ([`docs/porting.md`](docs/porting.md), "Title size"). `snprintf` costs nothing extra.

## 7. CPU and threads

- Load on a worker thread while the main thread draws a 60 fps loading screen and turns finished data into textures
  (`samples/system/threads`). A lower-priority worker gets no time while the main thread draws flat out: sleep the main
  thread until shortly before the vertical blank, or give both the same priority (`xodk::runtime::threads`).
- Sleep with `std::this_thread::sleep_for` (or `SDL_Delay`); `xodk::runtime::threads` sets priorities, it has no sleep of
  its own.
- Avoid libm and `double` in inner loops; precompute tables at load. That goes for generated content too: sound or
  textures made with `pow`, `exp` or `sin` per sample take seconds; step them by multiplying, or use tables
  (PERFORMANCE.md section 8).
- GPU memory is write-combined: write it in order, never read it.
- Profile with the clock (`std::chrono::steady_clock`), not with guesses, and compare on a console.

## 8. Sound, input, video, saves, network

| Need | Use | Read |
|---|---|---|
| sound effects, music | SDL_mixer on SDL audio, or APU voices directly (`xodk::audio::apu`: hardware mixing, pitch, envelopes, HRTF 3D); one-shot effects on a voice pool (`<xodk/audio/voice_pool.hpp>`: `CreateVoicePool`, `PlaySound`), loops restarted with `RestartVoice`; balance them (gain staging in `docs/audio.md`) | [`docs/audio.md`](docs/audio.md), `samples/audio/` |
| reverb and effects | the DSP (`xodk::audio::apu`, `<xodk/audio/effects.hpp>`): I3DL2 reverb, chains; costs in PERFORMANCE.md section 10 | [`docs/audio.md`](docs/audio.md) |
| controllers | SDL3 gamepads (rumble, hot-plug), `xodk::input::gamepad` for button presses and releases without SDL (menus, tools), or `xodk::input::xid` for every Xbox input device | `samples/input/`, [`docs/ui.md`](docs/ui.md) |
| menus, options, dialogs, text entry, tool screens | `xodk::ui` on the canvas, in a theme the title sets (`ui::SetTheme`); text boxes typed on its on-screen keyboard (SDL's layouts) | [`docs/ui.md`](docs/ui.md), `samples/ui/ui_gallery` |
| text entry | SDL's text input shows XODK's on-screen keyboard; without SDL, `ui::TextBoxState` typed with `ui::OpenKeyboard` and `ui::PressKeyboard` (the same layouts) | [`docs/sdl3.md`](docs/sdl3.md), [`docs/ui.md`](docs/ui.md) |
| video | `xodk::media::video`: full screen with sound, or frame by frame into a texture | [`docs/media.md`](docs/media.md) |
| a menu that starts tools and gets them back | `title::LaunchTitleAndReturn` in the menu, `title::ReturnToCaller` at the tool's end (the dashboard when nothing called it) | [`docs/system.md`](docs/system.md) |
| saves | `xodk::console::saves` (dashboard-listed saves) with `xodk::runtime::files::safe_save` (power-cut safe) | [`docs/system.md`](docs/system.md), [`docs/files.md`](docs/files.md) |
| settings files | `xodk::runtime::files::ini` and `json` | [`docs/files.md`](docs/files.md) |
| a transition from one screen to the next, or from the title that started this one | `<xodk/graphics/gl/transitions.hpp>`: `gl::CreateTransition` once, the scenes drawn between `gl::BeginOldScreen`/`BeginNewScreen` and `EndScreen` (or `SetPreviousTitleScreen` after `video::TakePreviousTitleFrame` before the mode is set), `gl::DrawTransition` | [`docs/opengl.md`](docs/opengl.md), [`docs/system.md`](docs/system.md) |
| network | POSIX or Winsock sockets, `xodk::network`, TLS and HTTPS | [`docs/networking.md`](docs/networking.md) |

## 9. Porting existing code

- `bin/xodk-cc`, `xodk-c++`, `xodk-link`, `xodk-ar` build a library's own Makefile or configure script with the SDK's flags;
  link it with `XODK_LIBRARIES_EXTRA`.
- `_WIN32` is defined (with `_XBOX` and `XODK`), the MSVC CRT headers (`<io.h>`, `<direct.h>`, ...) and POSIX headers are
  there, `<windows.h>` is not: guard Windows-only code with `&& !defined(XODK)` and use SDL or `xodk.hpp` instead.
- Use the bundled libraries, not the port's own copies. Paths are `D:\...` or relative; `/` works as a separator.
- Code written for the original XDK maps onto familiar shapes: Direct3D-style work goes to OpenGL with the NV2A's
  extensions, DirectSound-style voices to `xodk::audio::apu`, XInput-style pads to SDL gamepads or `xodk::input::xid`.
  Existing DDS art loads as it is.

## 10. Samples to start from

Each sample in [`samples/`](samples/README.md) is a complete title with a README; copy the one closest to the idea.

| Idea | Sample |
|---|---|
| a 2D title with SDL3 | `graphics_sdl/sdl_game` |
| a 3D scene with OpenGL, meshes, mipmaps | `graphics_opengl/gl_mesh`, `gl_lighting` |
| compressed textures from the build | `graphics_opengl/gl_compressed_textures` |
| per-pixel lighting, water, glow (short, one effect each; the effects cookbook links them) | `gl_per_pixel_lighting`, `gl_water`, `gl_glow` |
| bump mapping, reflections, shadows | `gl_bump`, `gl_envmap`, `gl_shadow`, `gl_stencil` |
| HUD text and frame statistics | `gl_particles` |
| post effects, GPU timing | `gl_post_effects`, `gl_frame_pacing`, `gl_fill_rate_lab` |
| culling with occlusion queries | `gl_occlusion_queries` |
| skinned characters, particles | `gl_skinning`, `gl_particles` |
| screen transitions (fades, wipes, shatter, dust) | `graphics_opengl/gl_transitions` |
| everything together | `showcase/neon_alley` |
| video on a mesh | `media/video_on_mesh` |
| 3D sound, effects, music | `audio/audio_spatial`, `audio_effects`, `audio_midi` |
| loading on a thread, saves, files | `system/threads`, `system/saves`, `system/files` |
| controllers, text input | `input/gamepad`, `input/text_input` |
| every widget on one screen (no SDL or OpenGL) | `ui/ui_gallery` |
| a start menu, an options screen, a save manager | `ui/ui_menu`, `ui/ui_settings`, `ui/ui_saves` |
| a file browser that launches titles, a text editor | `ui/ui_file_browser`, `ui/ui_text_editor` |
| typing addresses, URLs, numbers and logins; a TrueType font in every widget | `ui/ui_network`, `ui/ui_fonts` |
| networking | `network/https_client`, `http_server`, `lan` |

## 11. Code style

XODK's own code and every sample follow [`docs/cpp_style.md`](docs/cpp_style.md). A title may have its own style. When the
person has none, write the title in this one, so it reads like the SDK and the samples it is built from. The parts of that
guide about XODK's own source tree (section 3 before 3.1, the C API forwarders, public headers, nxdk names) do not apply
to a title. The rest does:

- **Language:** C++23 (C17 for C files). `constexpr`, not `#define`, for constants; `nullptr`; `static_cast`, not C casts;
  `enum class` with a fixed underlying type (`enum class Weapon : uint8_t`); `auto` only where the type is spelled on the
  same line. No comma operator, no `goto`, no VLAs.
- **Names a reader understands:** descriptive and never abbreviated (`PlayerShip`, not `PlrShp`).
  - Functions are PascalCase, verb first: `SpawnEnemy`, `LoadLevel`.
  - Types are PascalCase.
  - Data members and locals are camelCase, with no prefixes.
  - Constants and enumerators are UPPER_SNAKE_CASE.
  - Files and folders are lower_snake_case with underscores: `enemy_waves.cpp`, `levels/`.
  - Format names are capitalised inside identifiers: `LoadDDS`, `ParseJSON`.
  - A name is a label, never a sentence: no articles, no `Is` after the first word, no `When` or `Unless` clauses. A test
    function is one to four words after `Test` (`TestSaveSlots`), and what it shows is the comment above it.
- **Errors as values:** a function that can fail returns a `[[nodiscard]]` `bool`, `std::optional` or result enum with a
  `Describe...` function beside it, as the SDK's do. Check every result the SDK returns and log the description on failure.
- **Each file in the same order:**
  1. a comment saying what it does;
  2. its includes (its own header first);
  3. file-wide constants and types;
  4. file-wide state, each item with a comment;
  5. sections under `// --- Title` headers, each starting with its own constants and helpers.

  Declarations of other files' code come from headers, never re-declared in a `.cpp`.
- **Comments describe what is directly below them**: what a function does and what a caller must know, not each line, and
  why where the code cannot say it. They stay true as the code changes. No commented-out code, no history, no dead code.
- **Statements:** function bodies span several lines; `if`, `for` and `while` bodies on their own line, with braces once a
  body spans lines or another branch has them; early returns over deep nesting; one statement per line.
- **Formatting:** four spaces, no tabs; K&R braces; lines of at most 160 characters; one blank line between functions.
- **Warnings are errors** in the SDK's own build: keep a title's build free of warnings too.
- **Text on screen** is short and plain: the fewest words that say what happened and what to do.

## 12. Licences

XODK's code is MIT, so a title may use any licence, closed included. Bundled components keep their own licences
([`THIRD_PARTY.md`](THIRD_PARTY.md)); ship their notices (`LICENSES/third_party/`) with a released title. Use only code and
assets the user may use.
