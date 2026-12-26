# XODK, the Xbox Open Development Kit

The SDK as it ships: headers, prebuilt libraries, the host tools that make an XBE, one make fragment and the samples.
Unzip it anywhere, include `xodk.mk` from your title's Makefile, and build. Nothing in it needs building.

## What you need

- **Linux x86-64, macOS on Apple Silicon, or Windows x64.** The host tools in `bin/` are built for one system, which the
  zip's name says (`linux_x86_64`, `darwin_arm64`, `windows_x86_64`).
- **LLVM 21** (21.1.8 recommended): `clang`, `clang++`, `lld-link` and the `llvm-*` tools.
  - Ubuntu 26.04: `sudo apt install clang-21 lld-21 llvm-21 make python3 binutils gdb-multiarch` (LLVM is found in
    `/usr/lib/llvm-21`; binutils and gdb-multiarch are for debugging).
  - macOS: `brew install llvm@21 lld@21 python binutils i386-elf-gdb` (LLVM, lld and binutils are found where Homebrew
    installs them; binutils and i386-elf-gdb are for debugging).
  - Windows: unpack LLVM's `clang+llvm-21.1.8-x86_64-pc-windows-msvc.tar.xz` to a folder without spaces and set
    `XODK_LLVM` to it with forward slashes (`C:/llvm-21.1.8`); [w64devkit](https://github.com/skeeto/w64devkit) 2.9.0's
    `bin` folder on the `PATH` gives make, the shell the build runs, and objcopy and gdb for debugging. Python is
    `python` there, and the tool runs as `python bin/xodk`.
  - Elsewhere: unpack `LLVM-21.1.8-Linux-X64.tar.xz` (github.com/llvm/llvm-project/releases/tag/llvmorg-21.1.8) to
    `/opt/llvm-21.1.8`, or set `XODK_LLVM` to the folder that holds `bin/clang`.
- **GNU make** and **Python 3.10 or later** (the link step's kernel import check, the `xodk` tool).

## Your first title

```
my_title/
  Makefile
  main.cpp
```

```make
XODK_TITLE := My Title
XODK_TITLE_ID := AB-001
XODK_SOURCES := main.cpp
include /path/to/xodk/xodk.mk
```

```cpp
#include <chrono>
#include <xodk.hpp>
#include <thread>

int main()
{
    if (!xodk::graphics::video::SetMode(640, 480, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ))
        return 1;
    for (;;) {
        xodk::debug::screen::Print("Hello XODK!\n");
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }
}
```

| Command | Writes |
|---|---|
| `make` | `build/xbox/default.xbe` beside the title's data files: copy `build/xbox/` to the console, or run it in xemu |
| | `build/bin/`: the objects and `main.exe` (the same image with DWARF debug information) |
| `make iso` | a disc image of `build/xbox/` that xemu or an ISO launcher can mount: `build/My_Title/` holds `My_Title.iso` and XODK's ISO launcher as `default.xbe` (`tools/isonator/README.md`) |
| `make XODK_DEBUG=yes` | the debug build in `build/debug/` ([debugging](docs/debugging.md)) |
| `make profile` | a capture of the running title in `build/profiles/` and its report; `FOR=` sets the preset, `LABEL=` the file name; `make profile-compare` compares `before` and `after` ([profiler](docs/profiler.md)) |

- Assets: copy or symlink them into `build/xbox/`, or list them in `XODK_DISC_FILES`.
- Textures: list pictures in `XODK_TEXTURES` and the build compresses them into DDS files ([OpenGL](docs/opengl.md#dds-files)).
- `XODK_TITLE_ID` is the title's own ID, used for its saves ([system](docs/system.md)).
- `XODK_TITLE_VERSION` is the title's version in its XBE, which an online service is told at sign-in with the ID
  ([Xbox Live](docs/live.md)); two consoles meet in a session when both run the same ID and version.
- Every setting (data files, C++ exceptions, extra flags and libraries) is listed at the top of `xodk.mk`.
- Reproducible builds: with [`SOURCE_DATE_EPOCH`](https://reproducible-builds.org/specs/source-date-epoch/) set, the XBE and the disc image
  carry that time, not the build's, so two builds of the same sources are byte-identical.

## What is in it

```
xodk/
  xodk.mk         the one file a title's Makefile includes
  include/
    xodk.hpp      the whole C++23 API: xodk::runtime, console, title, debug, graphics, audio, input, network, live, math, media
    xodk.h        the same features for C: xodk_<area>_<verb>
    xodk/         one folder per area (include a single area's header if you prefer)
    SDL3/  GL/  GLES/  KHR/    SDL3 (with SDL_image, SDL_ttf, SDL_mixer, SDL_net), OpenGL 1.5, OpenGL ES 1.1
    zlib.h  png.h  jpeglib.h   the bundled libraries, with their own headers (FreeType: ft2build.h and freetype/)
    stdlib/       the C and C++ standard libraries' headers (picolibc, LLVM's libc++); xodk.mk points the compiler at them
  lib/
    libxodk.a     everything above in one library; only what a title uses ends up in its XBE
    libc.a  libc++.a  libc++abi.a  libunwind.a  libclang_rt.builtins.a   the standard libraries
    sdl_opengl.o  links SDL's OpenGL support into titles that use OpenGL with SDL (xodk.mk decides)
  bin/            cxbe (EXE to XBE), extract-xiso (disc images), vertex_program_assembler, texture_compressor (DDS files),
                  check_kernel_imports.py, compact_unwind_tables.py, xodk-cc / xodk-c++ / xodk-link / xodk-ar, xodk
  make/           toolchain.mk and rules.mk (xodk.mk includes them), print_flags.mk (for bin/xodk-cc)
  share/          certificates/mozilla_ca_bundle.pem: the certificate authorities for HTTPS (XODK_CA_BUNDLE = yes puts it on the disc)
                  fonts/vegur_regular.otf, vegur_bold.otf, vegur_light.otf: Vegur (CC0-1.0), a font family for menus and
                  tools (docs/ui.md, "Fonts")
  vscode/         the VS Code files `make vscode` puts in a title's .vscode/ (manual/: `make vscode_manual`, without the extension)
  samples/        one complete title per folder; make in its folder builds it
  tools/          XODK Dash, the debug dashboard (source and its prebuilt xodk_dash.xbe), and isonator/, the launcher `make iso` and
                  `xodk isonator` put beside disc images (source and its prebuilt isonator_launcher.xbe)
  docs/           the topic pages ("More" below)
  source/         cxbe's source (GPL-2.0-or-later), shipped beside its binary
  LICENSE         XODK's licence (MIT) and its copyright holders
  LICENSES/       the licence texts; third_party/ holds each bundled component's own licence and notice
  agents/         the pages for coding agents: build_a_title.md, ui.md, live.md, drive_a_console.md, optimize.md,
                  findings.md, measurable_title.md
  README.md  PERFORMANCE.md  AGENTS.md (the guide for coding agents; CLAUDE.md imports it)  THIRD_PARTY.md
```

## The API at a glance

A title uses `xodk.hpp` (or `xodk.h`), SDL3, OpenGL, OpenGL ES, the bundled libraries and the standard libraries. The other
open-source libraries inside XODK (`THIRD_PARTY.md`) are private: titles never include them.

Every area follows one pattern:

- a namespace `xodk::<area>::<part>`;
- functions named verb first (`SetMode`, `CreateVoice`, `Listen`);
- results as `[[nodiscard]]` enums with a `Describe...` function;
- the same features in C through `<xodk.h>`.

| Area | Headers (all in `<xodk.hpp>`) | What it does |
|---|---|---|
| system | `xodk/console/`: `storage`, `memory_units`, `saves`, `system`, `front_panel`, `settings`; `xodk/title/title.hpp`; `xodk/runtime/`: `memory`, `threads`; `xodk/debug/`: `screen`, `output`; `xodk/profile/profile.hpp`; `xodk/version.h` | the profiler's recorder: spans with values, counter scopes, marks, counters, thread names, snapshots and allocation sites ([profiling](docs/profiler.md)); the SDK's version the title was built with (`xodk::GetVersion()`, `XODK_SDK_VERSION`), drives and free space, memory units (listing them, their FATX folders and files, raw sectors; [memory units](docs/system.md#memory-units)), dashboard saves, kernel version, CPU and board temperatures, CPU use, the running title and launching others (with a way back to the caller, or with a launch type and title ID the launcher names), the disc in the drive, rebooting and switching off, contiguous memory, thread priorities, each thread's deepest stack use (`runtime::threads::GetStackUses`), LED, language, region, TV standard, locale, time zone, text on screen, debug output, state lines of free memory and every thread's stack use at a steady period (`debug::output::StartStateLines`) |
| graphics | `xodk/graphics/`: `video`, `gpu`, `gpu/push_buffer`, `shader`, `canvas`, `image`, `swizzle` | video modes, the NV2A (push buffer, framebuffers, vertical blank, GPU memory, its timer and report time stamps), vertex programs and pixel setups assembled from text ([shaders](docs/shaders.md)), 2D drawing on the GPU in a video mode the title prefers and inside overscan insets, with the Modern DOS fonts, TrueType and bitmap fonts and compressed textures (the canvas, [ui](docs/ui.md)), PNG/JPEG/BMP/TGA into textures, DXT compression and DDS files ([OpenGL](docs/opengl.md#dds-files)) |
| math | `xodk/math/math.hpp` | vectors, matrices, quaternions in the GPU's layout; perspective, look-at, viewport |
| audio | `xodk/audio/`: `apu`, `effects`, `voice_pool` | hardware voices (static, streamed, envelopes, 3D HRTF); voice pools with voice stealing and per-voice gain, pan and pitch updates; DSP effects ([audio](docs/audio.md)) |
| input | `xodk/input/`: `usb`, `xid`, `gamepad` | the USB host, controllers and other Xbox input devices, button presses and releases as events |
| ui | `xodk/ui/ui.hpp` | widgets for menus, tools and dashboards on the canvas, or over an OpenGL or SDL frame: panels, tabs, buttons and hints, lists, trees, forms, switches, sliders, selectors, lamps, radio buttons, choices, progress bars, dialogs, text boxes with an on-screen keyboard, scroll views, toasts, in a theme whose surfaces a title may draw itself; layout from areas, text fitted and in UTF-8, focus by direction, transitions, the words in the title's language ([ui](docs/ui.md)) |
| crypto | `xodk/crypto/hash.hpp` | SHA-256 of bytes, files and streams, digests as hex; SHA-1 and MD5 of bytes; HMAC over the three |
| crypto | `xodk/crypto/cipher.hpp`, `xodk/crypto/bignum.hpp` | DES and triple DES (ECB, CBC), RC4, and modular exponentiation, for older protocols and key exchanges |
| crypto | `xodk/crypto/rsa.hpp` | RSA with a public key (DER, PEM or modulus and exponent): OAEP and PKCS #1 v1.5 encryption, PKCS #1 v1.5 and PSS signature verification |
| files | `xodk/runtime/files/`: `safe_save`, `ini`, `json`, `zip` | files saved so a power cut never leaves half of one; INI settings files edited without disturbing hand edits; JSON documents; zip archives ([files](docs/files.md)) |
| network | `xodk/network/`: `network`, `sockets`, `tls`, `settings`, `nic`; `<sys/socket.h>`, `<netdb.h>`, `<winsock2.h>`, ... | DHCP or the console's settings, TCP/UDP, DNS, POSIX and Winsock sockets, TLS 1.2/1.3, HTTPS, downloads ([networking](docs/networking.md)) |
| Xbox Live | `xodk/live/live.hpp` | signing the console's stored users in to the online service the console's network settings lead to, guests and pass codes included; the stored users with the one that signed in last first; each user's rights and the service's flag on an account; a user's state as friends see it; the NAT type and the console's public address; events; a log on the debug output (`SetLogLevel`) and counters with the last key exchange's outcome, the network lock's longest hold and the network thread's stack use (`GetDiagnostics`) ([Xbox Live](docs/live.md)) |
| Xbox Live sessions | `xodk/live/sessions.hpp` | hosting a session with the matchmaking service (create, update, delete, slots and attributes); searching by a query or a session's ID; a session's key; a secure address `0.x.y.z` for each console of a session, which UDP and TCP sockets take like any other; connect status and events; the service's limit on what the title sends to other consoles; quality of service: a host's listener and lookups of hosts ([Xbox Live](docs/live.md)) |
| Xbox Live friends | `xodk/live/friends.hpp` | a user's friends list with each friend's state, title and session, kept current while watched; requests sent by ID or by gamertag, answered and taken back; invitations to a session sent, taken back and answered, and the invitation accepted in another title; notifications; the mute list ([Xbox Live](docs/live.md)) |
| Xbox Live leaderboards | `xodk/live/statistics.hpp` | users' ratings and numbered values written and read; a board's pages by rank or from a user's entry; an entry reset ([Xbox Live](docs/live.md)) |
| media | `xodk/media/video.hpp` | MPEG-1/2 `.mpg` files played full screen with sound, or decoded frame by frame with their sound, into OpenGL textures too ([media](docs/media.md)) |
| OpenGL 1.5 | `GL/gl.h`, `GL/glext.h`, `xodk/graphics/gl.hpp`, `xodk/graphics/gl/`: `text`, `frame_statistics`, `transitions` | fixed function, vertex programs, register combiners, texture shaders, FBOs, shadow maps, multisampling, occlusion and timer queries; text on screen; frame statistics; screen transitions ([OpenGL](docs/opengl.md)) |
| OpenGL ES 1.1 | `GLES/gl.h` | on the same core as OpenGL 1.5, started with `glContextInit` |
| SDL3 | `SDL3/SDL.h`, `SDL_image.h`, `SDL_ttf.h`, `SDL_mixer.h`, `SDL_net.h` | XODK's video, NV2A renderer, audio, gamepad, thread and file backends ([SDL3](docs/sdl3.md)) |

The C and C++ standard libraries are complete: threads, `std::chrono`, `<cstdio>`, `<fstream>`, `<filesystem>`, `std::format`,
and exceptions when the Makefile sets `XODK_EXCEPTIONS := yes` ([porting](docs/porting.md)).

## Rules a title is held to

- **Retail kernel only:** the link fails if the title imports a kernel export the stock retail kernel lacks.
- **The kernel directly:** a dashboard, launcher or system tool that needs the kernel includes `<xodk/console/kernel.h>` (C and C++), which declares the retail kernel's functions, data exports and types. Titles should use the SDK's own calls where there is one.
  `XODK_DEBUG_KERNEL := yes` allows the debug kernel's, for a debug kit.
- **C++23 and C17 for the Pentium III:** `xodk.mk` sets every target and ABI flag; add yours with `XODK_CXXFLAGS_EXTRA`.
- **D: is the title's own folder or disc**, whatever started it ([system](docs/system.md)).
- **Its own title ID:** titles without `XODK_TITLE_ID` share FFFF0002 and the build warns.
- **One copy of each bundled library:** a second zlib, libpng, libjpeg or FreeType is a duplicate symbol at link time
  ([porting](docs/porting.md)).

## More

| Page | Covers |
|---|---|
| [`docs/ui.md`](docs/ui.md) | XODK's widgets for menus, tools and dashboards: the canvas, gamepad events, over an OpenGL or SDL frame, the theme, layout, every widget with its code, forms, scroll views, focus, transitions, text boxes and the on-screen keyboard, other languages, measuring a screen |
| [`docs/sdl3.md`](docs/sdl3.md) | SDL3 on the console: modes, hints, message boxes, the on-screen keyboard, toasts, the renderer's GPU properties, SDL_image, SDL_mixer, SDL_net |
| [`docs/opengl.md`](docs/opengl.md) | OpenGL 1.5 and ES 1.1: what is there, context attributes, memory per mode, 16-bit colour, draw costs, measuring GPU time, frame statistics, text on screen, S3TC |
| [`docs/shaders.md`](docs/shaders.md) | `xodk::graphics::shader` for titles on the push buffer: vertex programs (vs.1.1, `!!ARBvp1.0`, `!!VP1.1`) and pixel setups (ps.1.0 to ps.1.3, or built in code) assembled at run time, their limits and diagnostics |
| [`docs/effects.md`](docs/effects.md) | the effects cookbook: each look, the NV2A feature that makes it, the sample to copy, its cost; quality tiers at 720p |
| [`docs/audio.md`](docs/audio.md) | sound effects on a voice pool, stopping and restarting voices, gain staging; the DSP effects: I3DL2 reverb, effect chains, speaker mode, measured costs |
| [`docs/files.md`](docs/files.md) | safe saves, INI and JSON settings files, zip archives |
| [`docs/networking.md`](docs/networking.md) | POSIX and Winsock sockets, `xodk::network`, limits, TLS and HTTPS |
| [`docs/live.md`](docs/live.md) | Xbox Live: what works today, which service a console signs in to, signing in, states and results, a user's state, the NAT type, sessions (hosting, searching, joining, what sockets do with a secure address, a lost console), friends, invitations, notifications, leaderboards, what Live costs, diagnostics, testing against a service |
| [`docs/system.md`](docs/system.md) | drives, D:, saves the dashboard lists, memory units |
| [`docs/media.md`](docs/media.md) | video files: formats, playback, seeking |
| [`docs/profiler.md`](docs/profiler.md) | the profiler guide: the workflow, each feature with its sample, the findings table and the reference pages (capture options, report JSON, capture format, messages, overhead, internals) |
| [`docs/profiler/reference/capture_format.md`](docs/profiler/reference/capture_format.md) | the `.xprof` capture file: every top-level key, the event tuple and every event type, stacks, CPU samples, pictures, allocations, memory snapshots, threads, logs and switches |
| [`docs/debugging.md`](docs/debugging.md) | gdb and VS Code on a console and in xemu, deploying, debug builds, logs and screenshots, driving a controller from the PC (`xodk pad`, VS Code's Virtual Controller) |
| [`docs/porting.md`](docs/porting.md) | building libraries, what ported code sees, bundled libraries, the main thread's stack, title size |
| [`PERFORMANCE.md`](PERFORMANCE.md) | costs measured on consoles: colour depth and memory bandwidth, the combiners, draw cost, audio, memory, and the NV2A's hardware rules |
| `docs/cpp_style.md` | the C++ style XODK's code and the samples are written in, recommended for titles |
| [`AGENTS.md`](AGENTS.md) | the guide for AI coding agents (`CLAUDE.md` imports it): the hardware, the rules, and building, deploying, screenshotting, debugging and profiling from a terminal |
| [`agents/build_a_title.md`](agents/build_a_title.md), [`agents/ui.md`](agents/ui.md), [`agents/drive_a_console.md`](agents/drive_a_console.md) | for agents: rendering and effects, menus and HUDs, console set-up, unattended play-testing, debugging and recovery |
| [`agents/live.md`](agents/live.md) | for agents: writing an Xbox Live title: set-up, sign-in, sessions, sockets over secure addresses, NAT, friends, leaderboards, test builds, debugging |
| [`agents/optimize.md`](agents/optimize.md), [`agents/findings.md`](agents/findings.md), [`agents/measurable_title.md`](agents/measurable_title.md) | for agents: the optimisation loop, every profiler finding with its fixes, and repeatable captures |
| [`samples/README.md`](samples/README.md) | every sample with its screenshot; each sample's own README says what it shows |
| `tools/xodk_dash/README.md` | XODK Dash, the debug dashboard |
| `tools/isonator/README.md` | disc images and their launcher: `make iso`, `xodk isonator` |

## Licence

XODK's own code is MIT (`LICENSES/MIT.txt`), so titles may use any licence. Third-party components keep theirs:
`THIRD_PARTY.md` lists each one with its licence.
