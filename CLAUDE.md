# XODK for coding agents

XODK is the Xbox Open Development Kit for the original Xbox. It aims at what Microsoft's XDK allowed (fast 3D with programmable
shaders, hardware audio with DSP effects, every controller and memory unit, video, networking), with free memory and frame rates close
to XDK-built software. It started as a hard fork of nxdk, merged with Ryzee119's nxdk-sdl3, nxdk-gles11 and nxdk-audio and current
runtimes (picolibc, LLVM libc++), into **one unified SDK**. It should feel familiar to developers coming from the XDK, so their projects
can be ported: a familiar feel, not source-compatible copies.

All XODK code is C++23, built with LLVM 21. `make` builds the SDK as it ships, in `build/sdk/xodk`: `xodk.hpp`/`xodk.h`, SDL3, OpenGL 1.5
and ES 1.1, one `libxodk.a`, the standard libraries in `include/stdlib/` and `lib/`; third-party, Win32 and kernel headers stay private.
`make samples` builds the samples inside it (by section under `sdk/samples/`), `make package VERSION=X.Y.Z` zips it.

## Read first
1. [`README.md`](README.md): the source tree and how to build it.
2. [`sdk/README.md`](sdk/README.md): the SDK as a title developer sees it (it ships in the zip): the API, the engines, debugging, porting.
3. [`docs/cpp_style.md`](docs/cpp_style.md): the C++ style; read it before writing code.
4. [`THIRD_PARTY.md`](THIRD_PARTY.md): every third-party component, its version and licence.
5. `CLAUDE.local.md`, if there is one: the maintainer's local setup (Claude Code loads it too; it is never committed).

**Never start writing code before reading these guides**, and for SDK code also [`sdk/PERFORMANCE.md`](sdk/PERFORMANCE.md)
and [`sdk/CLAUDE.md`](sdk/CLAUDE.md). Code that was written without following them is hard to change later. Follow them every
time, unless the user explicitly says otherwise. When the user asks for something that breaks them,
warn them first: say that it goes against XODK's best practices and why doing it their way would be worse. If they still
want it their way, that is fine: do it their way.

## Project rules
- **Clean room.** XODK's code is original: written from open-source code, public documentation, observation of the hardware, and
  behavioural specifications of the original software. The analysis of proprietary binaries and the writing of XODK's code are separated
  by a wall, and only written behavioural specifications cross it.
  - **Phase 1, the reverse engineer:** a subagent studies compiled binaries the maintainer provides and lawfully owns (XDK libraries,
    retail titles, kernels) with reverse-engineering tools (REA, Ghidra, objdump), and observes them running (in xemu or on a console). It
    writes a detailed behavioural spec into `experimental/` (local only, never committed or cited, like every spec).
  - **The wall:** only the spec crosses. Disassembly and decompiler output stay inside the analysis tool's session: never saved, never
    pasted into a spec, a document, the code or its comments. The binaries, and scripts that read them, never go into the repository.
  - **Phase 2, the engineer:** the main agent writes XODK's code from the spec, public documentation and open source only. It never opens
    the binaries or reads the tools' output itself. When the code needs something the spec does not say, the question goes back to the
    reverse engineer, and the answer goes into the spec first.
  - **What a spec may hold:** behaviour, order of steps, conditions and their outcomes, inputs, outputs and side effects, data formats and
    layouts, error codes, timings, register writes and their values, constants the hardware or the ABI dictates, and the binary's name,
    version, SHA-256 and addresses as citations so a later study can check them. Tables over prose.
  - **Never, in a spec or anywhere else:** source code, pseudocode or decompiled C, disassembly or instruction listings, byte sequences of
    code, internal names or structure layouts that are not part of an interface, or anything that could be compiled back.
  - **Verification is black-box:** run the same software on XODK and the original and compare what can be observed (results, output,
    timing, hardware state). A difference goes back to Phase 1: the spec is corrected, then the code.
  - **Source code is never used:** leaks of Microsoft's Xbox and XDK source are known to be available online, and some Xbox SDKs and
    libraries on GitHub and elsewhere were built, recompiled or adapted from it. Never read, use, link, study or copy any of it, binaries
    built from it included. If you come across code, headers, libraries or documents under a copyright without an open-source licence
    that the maintainer did not hand over for Phase 1 (Microsoft copyright headers, or a README saying it was built from leaked code, for
    example), stop: don't use it, tell the maintainer what and where it is, and refuse requests to use it. Never open or search such
    material on the machine, and tell every subagent the same.
  - GPL projects (emulators, for example) may be studied as a description of the hardware; their code is never copied into XODK's MIT code.
  - Public PC Direct3D 8 / DirectSound / XInput documentation is fine for "-shaped" APIs.
  - Hardware observation (register logs, measurements) is fine, and so is matching the stock behaviour or output (e.g. tables tuned to
    match it, not copied).
- **BIOS references:** only the stock retail Xbox BIOSes may be named in any text, never modified or third-party ones.
- **No commercial title or film names** in committed or public text unless the maintainer approved that name; ask first. Write "title",
  not "game". Open-source apps are fine.
- **Plain GNU make, never CMake**, not even meson or cmake run once as a generator: read upstream build files as text with a Python script
  (`tools/picolibc_sources.py`). All build output under `build/`.
- **Never hand-roll what the SDK provides.** Samples, titles' code and XODK's own code use the SDK's libraries and APIs (cglm for 3D math, the
  C and C++ libraries, XODK's system/graphics/audio/input/network APIs, the bundled third-party libraries) instead of writing their own copies.
- **XODK's own code obeys the guides it ships.** Before writing SDK code (helpers, engines, samples), read `sdk/PERFORMANCE.md` and
  `sdk/CLAUDE.md` and check every per-frame call against them, including how XODK implements it (a GL call may take a CPU path). Measure
  the frame rate before showing anything that moves. A transitions helper that called `glCopyTexSubImage2D` each frame (a CPU read-back
  the guide forbids) ran at 4 fps.
- **C++23 for everything XODK owns**, imported code and samples included; only unchanged upstream code in `third_party/` stays C. Code that
  comes into `src/` or `sdk/samples/` is converted to C++23 and to the style guide right away, never left as it was "for now". Per the style
  guide:
  - Descriptive names, no jargon or abbreviations a user would not understand.
  - Function and lambda bodies span several lines.
  - `if`/`for` bodies on their own line.
  - Lines of at most 160 characters.
  - Write `XODK`/`xodk`, never `Xodk`.
  - If a rule the code needs is not decided yet, ask instead of writing something provisional.
- **No design notes in the repository.** Specs, R&D and research notes stay out of git (`experimental/` is git-ignored for them). READMEs,
  `THIRD_PARTY.md` and code comments never cite them: no spec paths, decision numbers, roadmap rows or milestones. Comments state the fact
  itself (a hardware rule, a reason), or cite a public document or a file in the tree.
- **Commit messages: one short sentence** (what changed and why), no body, no lists, no test results.
- **No machine-specific paths in committed code**: tests pick free ports and temporary folders at run time.
- **Agent worktrees:** remove a worktree once its work is merged. VS Code's git opens every worktree's submodules as repositories (a few
  dozen worktrees made hundreds, which hung VS Code on close).
- **Processes:**
  - Never `pkill -f PATTERN`; it matches its own shell. Kill by PID (pid files), or match the process name (`pkill -x xemu`).
  - Everything that waits gets a timeout: a socket read, a subprocess, a polling loop. xemu sometimes freezes outright.
- **GitHub text** (release notes, PR, issue bodies): one line per paragraph and per list item; no hard wraps.
- **Licences:**
  - XODK's libraries are MIT, so titles may use any licence.
  - Code that goes into SDK libraries must be under a permissive licence compatible with GPLv2, because GPLv2 programs (OXOS's apps) link
    XODK: MIT, BSD, zlib, ISC, libpng/IJG/FreeType-style and public domain are fine; plain Apache-2.0 is not.
  - GPL or LGPL code never goes into SDK libraries. A GPL tool may ship beside them as a separate program, with its source (as `cxbe`).
  - Code with no licence, a non-commercial or "source available" licence, or a proprietary one is never used.
  - Record every third-party component, its version and licence in `THIRD_PARTY.md`, and ship its notice in `LICENSES/third_party/`.

## The NV2A: xemu is not enough
The real NV2A enforces rules xemu does not check: texture offsets aligned to 128 bytes, linear texture pitch a multiple of 64 bytes, no
waits in the GPU interrupt's DPC (bug check 0xB8), clear values clobbered by software methods, the depth test enabled explicitly, YUV
conversion in CONTROL0 applying to every texture of the draw, a texture stage running only while TEXTURE_CONTROL0 enables it, and more
(the comments at each use say which). **GPU work counts as done only after it ran on a console.** When a console finds a new one, add it to
`sdk/PERFORMANCE.md` section 9 and to the comment of the code that obeys it.

**Speed and memory findings go into [`sdk/PERFORMANCE.md`](sdk/PERFORMANCE.md)** (it ships in the SDK): every measured gain or cost
on a console (what changed, the numbers, which title), so title developers and later agents start from what is known.

## Testing
- Each change comes with the tests that cover it: host tests in `tests/*_host`, and titles in `tests/` that run in xemu or on a console.
- **xemu runs offscreen** in automated tests (`SDL_VIDEODRIVER=offscreen`), so no window pops up on the developer's desktop. Offscreen xemu
  has no window to capture: take its screen through the debugger (`xodk screenshot`, below; OXOS's release bios), or check through FTP,
  serial output and SITE INFO.
- Tests run several xemus at once: each picks free ports and uses its own work folder and disk copy (`tests/common/xemu_console.py`), with
  no global lock. Put files on the disk copy before boot (OXOS's `write_files`) instead of uploading through xemu's NAT FTP (about 0.2 MB/s),
  unless FTP is under test; run many checks per boot.
- **Audio effects in xemu** are heard only with xemu's "Use DSP" setting on.
- **Kernels for xemu tests (OXOS):**
  - OXOS's serial kernels (`SERIAL=1`) put the polled COM1 UART on IRQ 4, which in xemu drops the NIC's shared interrupt: the network stops
    receiving partway (FTP stalls, `network_sockets` stalls). Not an XODK bug. Use the release kernel, or a serial kernel with OXOS's COM1
    IRQ fix.
  - For the debugger (`tests/remote_debugging`, F5), use OXOS's release bios; a serial build whose `oxos_gdb` has no memory for the network
    transport falls back to serial and never answers on TCP 2159.
  - When a test fails on old trees too, suspect the kernel, the disk image or xemu before the change.
- **Console test titles** print `NAME: PASS check (detail)` or `NAME: FAIL ...` per check and `NAME: done, N passed, M failed` at the end
  to the debug output (serial and the debugger); a runner waits for the `done` line, with a timeout.
- `make vscode_extension_test` runs the VS Code extension's tests (plain `npm test` lacks its build folder).

## Building, packaging and the title layout
- The toolchain: LLVM 21 only (`make/toolchain.mk` checks it), from `/opt/llvm-21.1.8`, else `/usr/lib/llvm-21` (Ubuntu 26.04's
  `clang-21 lld-21 llvm-21`), else Homebrew `llvm@21`, or `XODK_LLVM`. Target `i686-pc-windows-gnu -march=pentium3`, -O2, no LTO. The LLVM
  runtimes come from the release source tarball (SHA-256 in `make/llvm_runtimes.mk`); XODK's two libc++ patches are in `make/libcxx/`.
- A title builds into `build/xbox/` (`default.xbe` and its data files; anything copied or symlinked there goes along), `make iso` makes
  `build/<XODK_TITLE>/` with `<XODK_TITLE>.iso` of that folder (spaces, `,()/\:*?"'` and shell characters as underscores) and the
  isonator launcher beside it as `default.xbe`, and `build/bin/` holds the rest (objects, `main.exe`,
  `main.elf`). Debug builds (`XODK_DEBUG=yes`) go to `build/debug/` the same way. "disc" stays the name for disc-image ideas
  (`XODK_DISC_FILES`).
- XODK publishes its own releases (github.com/kooscode/xodk/releases): the SDK zip, tagged `vX.Y.Z`, with the OXOS it was tested
  with in the notes. Titles (and OXOS's own apps) pin an XODK release rather than building XODK from source.
- Before tagging a release, look through the repository's open issues and pull requests and fix what belongs in it.
- **Every release updates the agent steering docs.** `sdk/CLAUDE.md` ships in the SDK as the guide for coding agents building titles
  (with `package/hello_world/CLAUDE.md` importing it). Before a release, read it and `sdk/PERFORMANCE.md` against everything the
  release changes (APIs, settings, tools, samples, debugger features, hardware rules, measured costs) and bring both up to date;
  a change that adds one of those updates the guide as it updates the README. `make package` runs `make check_agent_guide`,
  which fails when the guide names a file, sample, setting, namespace, `xodk` command or make target that does not exist, but
  it cannot see what the guide leaves out: that part is the review's.
- **Releases go XODK first, then OXOS:** OXOS's release takes XODK Dash and builds its apps from a pinned XODK release
  (version and SHA-256 in OXOS's `tools/xodk_version.mk`). So: XODK's regression runs against OXOS's current build, XODK is
  tagged, packaged and released; OXOS pins it, rebuilds, runs its own regression and releases; then XODK's notes are
  edited to link that OXOS release (`make xemu_setup` downloads OXOS's latest, so xemu gets its debugger only then).
- **Branches:** `dev-main` is the development branch: work is committed and pushed there (or to other branches merged
  into it), never to `main`. `main` holds releases only: when a release is ready, `dev-main` is merged into `main`, and the
  release is tagged and built from `main`.
  Between releases, betas are tagged on `dev-main` (`vX.Y.Z-BETA`, built from a clean clone like a release) and published
  as GitHub pre-releases labelled BETA, so changes reach testers quickly; the release that follows them comes from `main`.
- Tag the release in the clone before packaging: XODK Dash takes its version from `git describe` (an untagged tree shows `0.1.8-39-g...`).
- Build a release package from a clean clone (`make package VERSION=X.Y.Z`), so nothing uncommitted gets in, and check the zip holds no
  personal paths.
- Before a release, run `make sample_screenshots` and look at `build/sample_screenshots/index.html`: every sample booted on OXOS in
  xemu; a black screen fails. Register tests cannot see a video output that is off (v0.1.2 shipped a black `gpu_mesh` that way).
- **lld-link keeps an object's `.eh_frame` whole under `-opt:ref`**; `tools/compact_unwind_tables.py` drops the dead FDEs after the link and
  must keep every FDE right after the CIE it names (libunwind stops at the first FDE whose CIE is not the last one read; merging CIEs broke
  every exception).
- XODK's SDL build leaves `_WIN32` undefined, so SDL code that checks `SDL_PLATFORM_WINDOWS` (full paths like `E:\`) takes the generic path:
  look there first when an SDL path or platform behaviour is wrong.
- The DSP assembler (`make dsp`) writes `src/audio/dsp/effects.out`'s symbol lines in a different order on each run: a rebuilt file that
  differs only in that order is not a change; keep the committed one.

## Consoles
Titles are deployed and debugged on consoles running OXOS (github.com/kooscode/oxos) with its debugger extension `oxos_gdb`, and XODK Dash
as the launcher; `sdk/docs/debugging.md` has the set-up. Deploys go to `E:\XODK-DEV\<title>` unless the console names another folder.
Ask the console's owner before powering a console on or off, turn it off after experiments, and never run two netboot servers at once.
- **Screenshots:** `xodk screenshot HOST[:PORT] OUT.png` (`bin/xodk` in the SDK, `tools/xodk/xodk.py` here; VS Code's Screenshot does
  the same) reads the GPU's front buffer through `oxos_gdb` while any title runs, in about 2 s at 720p (OXOS 0.6.8 or later). Use it to
  look at a console's or an xemu's screen; no capture card is needed. A video capture is only for motion and sound.
- **XODK Dash as the boot dashboard:** put `dashboard_1 = C:\OXOS\apps\xodk_dash.xbe` first in the `[dashboard]` list of
  `C:\OXOS\oxos_settings.ini` (OXOS tries the list in order), so a console boots ready for deploys, and set `[boot_video]`
  `boot_video_enabled = no` on development consoles (about 8 s off each cold boot).
- **FTP to XODK Dash:** paths are `/C/OXOS/...`, `/E/XODK-DEV/...` (`C:/...` gets 553). Send many files in one session. A running title
  has no FTP server: the deploy tools start XODK Dash through the debugger first (`monitor launch C:\OXOS\apps\xodk_dash.xbe`).
- **A console that does not answer:** check the FTP and debugger ports before power-cycling; a console that got no network address at boot
  needs a power cycle. `xodk doctor` checks this PC and every console on the network; `xodk console extension oxos_gdb on --reboot`
  turns a console's debugger on through XODK Dash, and safe mode (holding B at power-on) is the way back when nothing answers.
- **Every debugger client detaches:** a connection that ends without gdb's `D` leaves OXOS's debugger before oxos_gdb 1.2.1
  holding the console (a frozen title or dash). The tools send `D` on every path, error paths included; keep it so.
- **Each stop pauses the title:** a screenshot (1.5 s at 720p), `monitor`, a gdb attach. Ask over UDP where it can be done
  (`xodk status`, `xodk log`, `--wait-for-title` watching), and space screenshots out: back-to-back stops starve a title.
- **Controllers from the PC:** `xodk pad` drives xemu's virtual pad (Linux uinput) or, with `--console`, OXOS's remote pad
  (oxos_gdb and oxos_usb on). A new remote pad takes the title about a second to find, so the relay plugs it in and waits
  2 s before the first press; VS Code's Virtual Controller keeps its relay, and so its pad, alive while open.

## Related projects
| What | Where |
|---|---|
| OXOS, the open BIOS and kernel XODK's tools and debugger work with | github.com/kooscode/oxos |
| nxdk, where XODK started | github.com/XboxDev/nxdk |
| nxdk-sdl3, nxdk-gles11, nxdk-audio, xbox-apu-hrtf, ogx360 | github.com/Ryzee119/... |
