# XODK for coding agents

XODK is the Xbox Open Development Kit for the original Xbox. It aims at what Microsoft's XDK allowed (fast 3D with programmable
shaders, hardware audio with DSP effects, every controller and memory unit, video, networking), with free memory and frame rates close
to XDK-built software. It started as a hard fork of nxdk, merged with Ryzee119's nxdk-sdl3, nxdk-gles11 and nxdk-audio and current
runtimes (picolibc, LLVM libc++), into **one unified SDK**. It should feel familiar to developers coming from the XDK or Team-Resurgent's
RXDK, so their projects can be ported: a familiar feel, not source-compatible copies.

All XODK code is C++23, built with LLVM 21. `make` builds the SDK as it ships, in `build/sdk/xodk`: `xodk.hpp`/`xodk.h`, SDL3, OpenGL 1.5
and ES 1.1, one `libxodk.a`, the standard libraries in `include/stdlib/` and `lib/`; third-party, Win32 and kernel headers stay private.
`make samples` builds the samples inside it (by section under `sdk/samples/`), `make package VERSION=X.Y.Z` zips it.

## Read first
1. [`README.md`](README.md): the source tree and how to build it.
2. [`sdk/README.md`](sdk/README.md): the SDK as a title developer sees it (it ships in the zip): the API, the engines, debugging, porting.
3. [`docs/cpp_style.md`](docs/cpp_style.md): the C++ style; read it before writing code.
4. [`THIRD_PARTY.md`](THIRD_PARTY.md): every third-party component, its version and licence.
5. `CLAUDE.local.md`, if there is one: the maintainer's local setup (Claude Code loads it too; it is never committed).

## Project rules
- **Clean room.**
  - Never use, read for code, link or copy the leaked XDK, anything derived from it, or decompiled retail libraries. If a copy of leaked
    Xbox source is on the machine, never open or search it, and tell every subagent the same.
  - **Team-Resurgent RXDK-SDK / RXDK-Libs** are recompiled from the leaked XDK source (their own README says so). They may be read **only
    to list features and gaps**, never described in detail (no API names, signatures, structures, constants) and never used as a source.
  - xemu (GPL) may be studied as a description of the hardware; its code is not copied into XODK's MIT code.
  - Public PC Direct3D 8 / DirectSound / XInput documentation is fine for "-shaped" APIs.
  - Hardware observation (register logs, measurements) is fine, and so is matching the stock behaviour or output (e.g. HRTF tables tuned
    to match it, not copied).
- **No third-party BIOS references** in any text; only the stock retail BIOSes may be referenced (kernels 4627, 5838).
- **No game or film names** in committed or public text except Halo 2, Brute Force, DOOM 3 (the OpenGL benchmark title; reference source
  github.com/dhewm/dhewm3), Quake3 (the showcase port) and Steel Battalion (the name of its controller, `XODK_XID_TYPE_STEEL_BATTALION`); ask
  the maintainer before adding another. Write "title", not "game". Apps (Kodi, XBMC) are fine.
- **Plain GNU make, never CMake**, not even meson or cmake run once as a generator: read upstream build files as text with a Python script
  (`tools/picolibc_sources.py`). All build output under `build/`.
- **Never hand-roll what the SDK provides.** Samples, titles' code and XODK's own code use the SDK's libraries and APIs (cglm for 3D math, the
  C and C++ libraries, XODK's system/graphics/audio/input/network APIs, the bundled third-party libraries) instead of writing their own copies.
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
- **Processes:**
  - Never `pkill -f PATTERN`; it matches its own shell. Kill by PID (pid files), or match the process name (`pkill -x xemu`).
  - Everything that waits gets a timeout: a socket read, a subprocess, a polling loop. xemu sometimes freezes outright.
- **GitHub text** (release notes, PR, issue bodies): one line per paragraph and per list item; no hard wraps.
- **Licences:**
  - XODK's libraries are MIT, so titles may use any licence.
  - No GPL code goes into SDK libraries. OXOS (GPLv2) apps link XODK, so the pieces they link must be GPLv2-compatible: MIT, BSD and zlib
    are; plain Apache-2.0 is not.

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
  takes no screenshots: check through FTP, serial output and SITE INFO.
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
- `make vscode_extension_test` runs the VS Code extension's tests (plain `npm test` lacks its build folder).

## Building, packaging and the title layout
- The toolchain: LLVM 21 only (`make/toolchain.mk` checks it), from `/opt/llvm-21.1.8`, else `/usr/lib/llvm-21` (Ubuntu 26.04's
  `clang-21 lld-21 llvm-21`), else Homebrew `llvm@21`, or `XODK_LLVM`. Target `i686-pc-windows-gnu -march=pentium3`, -O2, no LTO. The LLVM
  runtimes come from the release source tarball (SHA-256 in `make/llvm_runtimes.mk`); XODK's two libc++ patches are in `make/libcxx/`.
- A title builds into `build/xbox/` (`default.xbe` and its data files; anything copied or symlinked there goes along), `make iso` makes
  `build/<XODK_TITLE>.iso` of that folder (spaces and `,()/\:*?"'` as underscores), and `build/bin/` holds the rest (objects, `main.exe`,
  `main.elf`). Debug builds (`XODK_DEBUG=yes`) go to `build/debug/` the same way. "disc" stays the name for disc-image ideas
  (`XODK_DISC_FILES`).
- XODK publishes its own releases (github.com/kooscode/xodk/releases): the SDK zip, tagged `vX.Y.Z`, with the OXOS it was tested
  with in the notes. Titles (and OXOS's own apps) pin an XODK release rather than building XODK from source.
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

## Related projects
| What | Where |
|---|---|
| OXOS, the open BIOS and kernel XODK's tools and debugger work with | github.com/kooscode/oxos |
| nxdk, where XODK started | github.com/XboxDev/nxdk |
| nxdk-sdl3, nxdk-gles11, nxdk-audio, xbox-apu-hrtf, ogx360 | github.com/Ryzee119/... |
| **RXDK** (the capability yardstick, and what XODK should feel familiar to; feature list only, see the clean room above) | github.com/Team-Resurgent/RXDK-SDK, github.com/Team-Resurgent/RXDK-Libs |

## People
- **Ryzee119 (Ryan Wendland):** author of nxdk-sdl3, nxdk-gles11, nxdk-audio, xbox-apu-hrtf, ogx360, and nxdk's XID driver. Contribute fixes
  back to him as PRs where they fit, but XODK does not wait for them.
- **thrimbor:** nxdk maintainer.
- **The Kodi port (xbmc4xbox/kodi4xbox) and its issues:** the source of the porting-blocker list that motivated XODK.
