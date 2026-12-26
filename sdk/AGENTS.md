# Building titles with XODK: a guide for coding agents

This folder is the XODK SDK for the original Xbox. Paths here are relative to `xodk/`. This page is the core guide
for every agent. Read only the pages a task needs from the routing table; the full topic pages are in `docs/`.

## How to work: the best picture first, then whittle

A title's pictures make or break it as much as its play. Build the look first, measure it, and let the person decide
what to trade.

1. **Build the best-looking title the idea allows.** Start a 3D title from "A default effects stack at 720p"
   in `docs/effects.md`: surfaces lit per pixel with bump maps, shadows, reflections, bloom, mist, particles and colour
   grading, at 720p in 32-bit colour. Add every effect the person asks for. Finish the look and the play first, even
   if the frame runs over. Fixed function is a fallback, never a finish.
2. **Keep the rules that cost nothing on screen from the first line** (below). They are how a rich frame fits.
3. **Measure on a console** with the profiler ([below](#profiling-an-agent-can-drive-itself)). It says whether the
   frame is late, whether the CPU or the GPU bounds it, and what each finding costs in milliseconds a frame.
4. **Fix what changes no pixel first:** how draws are sent, repeated state, hot functions, file reads in the frame,
   memory. Prove each fix with a second capture.
5. **Put what is left to the person as trade-offs.** For each one give what changes on screen (a console screenshot
   of each version), the measured gain, and what the frame still misses. Recommend what to keep from what the title
   is about: a racing title may need fog least, and particles, reflections, bump mapping and specular light most.
   They choose. Never cut, shrink or simplify a visual on your own, and never choose a frame rate for them.
6. **Repeat from 3** until the frame fits, or the person accepts the frame rate it has.

## Read first / when the task is X, read Y

| Task | Read |
|---|---|
| Any code change | `docs/cpp_style.md`; the section of `PERFORMANCE.md` for what you build (every number measured on a console) |
| Start a title, pick the layer, make it look great, textures, draws, memory, threads, porting | `agents/build_a_title.md` |
| Choose effects and a look | `docs/effects.md` (each look, its NV2A feature, its sample and its cost) |
| Menus, options, pause screens, HUD widgets | `agents/ui.md`, `docs/ui.md` |
| Build, deploy, screenshot, pad, log, debug | [Loop](#the-loop-build-run-look-debug-measure) below; `docs/debugging.md` |
| Set up a console or xemu, gdb without a person, play-test with nobody there, recover a console | `agents/drive_a_console.md` |
| A title misses its frame budget or stutters | `agents/optimize.md` (playbook), `docs/profiler.md` |
| A finding id in a profiler report | `agents/findings.md` (meaning, how to confirm, fixes in order) |
| A key in the report's JSON | `docs/profiler/reference/report_json.md` |
| A profiler command fails or warns | `docs/profiler/reference/messages.md` |
| Make a title repeatable to profile | `agents/measurable_title.md` |
| A crash, a hang, a black screen, a wrong picture | [When something goes wrong](#when-something-goes-wrong) below |
| OpenGL, draw cost, frame statistics | `docs/opengl.md` |
| Vertex programs and pixel setups from text, on the push buffer or beside SDL's renderer | `docs/shaders.md` |
| Sound, APU voices, DSP effects, mixing cost | `docs/audio.md` |
| Files, saves, INI/JSON, archives | `docs/files.md` |
| Network, sockets, TLS, HTTPS | `docs/networking.md` |
| An Xbox Live title: sign-in, sessions between consoles, sockets over secure addresses, NAT, friends, invitations, leaderboards, test builds, debugging | `agents/live.md` (the rules), `docs/live.md` (the reference) |
| Video playback | `docs/media.md` |
| Porting PC/XDK code or bundled libraries | `docs/porting.md` |
| SDL3 renderer, input, audio backend | `docs/sdl3.md` |
| A working title closest to the idea | `samples/README.md` |

## The machine

- **CPU:** Pentium III at 733 MHz, MMX and SSE, **no SSE2**. Use `float` and `sinf`/`sqrtf`, not `double`.
- **GPU:** NV2A: vertex programs, eight register combiner stages, four texture units, texture shaders, shadow maps,
  Z-cull, DXT textures. Fast at hardware work, slow at anything the CPU must do for it.
- **Memory:** 64 MB shared by kernel, title, heap, framebuffers, textures, buffers and sound; the bus is shared.
- **Audio:** APU hardware voices (up to 256, HRTF 3D) and DSP effects; software mixing costs CPU.
- **Video out:** 480i/480p at 640 x 480 or 720 x 480, 720p, 1080i, in 32-bit or 16-bit colour.
- **Storage:** `D:` is the title's folder or disc, `E:` the hard disk; FATX names at most 42 ASCII characters. Memory units have no
  drive letter: `<xodk/console/memory_units.hpp>` lists them (after `input::usb::Start` and `memory_units::Start`) and reads
  their files and sectors. A title sees no unit while OXOS's `oxos_usb` extension runs (it holds the USB host for the remote
  pad): turn it off to test with one (`bin/xodk console extension oxos_usb off --reboot`).

A title that works with this hardware runs at 60 fps with rich effects: one 3D title lit per pixel, shadowed,
reflected, misted and bloomed took 11 to 13 ms of GPU time a frame at 720p (`docs/effects.md`). One that treats the
console as a small PC runs at 15.

## Rules that cost nothing on screen

Keep these from the first line of code. None of them changes the picture.

1. **`PERFORMANCE.md` holds the measured rules.** Read its section for what you build before you build it.
2. **xemu is neither a speed nor a correctness reference.** Judge speed and pictures on a console; xemu is for
   iteration. A timing finding never comes from xemu.
3. **Find what bounds the frame before optimising:** what the frame spends its time on or waits for.
4. **Use what the SDK provides:** `xodk.hpp`, SDL3, OpenGL, XODK UI, cglm-shaped maths, bundled zlib/libpng/libjpeg/
   FreeType, image and DDS loaders, video, safe-save, INI/JSON/zip. Never write a copy.
5. **Draw opaque things front to back**, sky last, with a 24-bit depth buffer, so Z-cull rejects hidden pixels.
6. **Fewer, bigger draws from buffer objects, grouped by kind.** Set state up once per kind, send only what differs.
7. **One pass in the combiners beats several blended passes** for the same look. Gather glows, blur and haze in
   small targets and add them once.
8. **Mipmap textures and give them power-of-two sides**; compress them at build time with `XODK_TEXTURES`. Where DXT
   blocks show on a picture (a smooth gradient, crisp interface art), show the person both versions and let them
   pick.
9. **Never read GPU memory back on the CPU** in a frame (`glReadPixels`, CPU copies of render targets).
10. **Hardware voices for sound**, not CPU mixing.
11. **Splash first, load behind it**, with a moving meter; allocate up front; touch each texture, program and buffer
    once behind the loading screen.
12. **Every wait has a timeout**, and every result is checked and logged.
13. **Write "title", not "game";** use only art, music and names the user owns or that are openly licensed.

## Choices that change the picture: the person decides

Start each of these at its best setting. Offer a trade only after a console capture shows the frame needs it, with
the measured gain on this title and a screenshot of both versions. The figures are from `PERFORMANCE.md` and
`docs/effects.md`, at 720p on a 1.6 console; measure the title's own before quoting a number to the person.

| Trade | What the picture loses | What it gained where it was measured |
|---|---|---|
| 16-bit colour (dithered) for 32-bit | destination alpha; faint light added in many layers, unless it is gathered in a 32-bit target first | `neon_alley`: 21.3 to 17.0 ms a frame; half the framebuffer memory, which at 1080i is what keeps reflections and full-size shadow maps |
| Shadow map at 256 for 512 | softer shadow edges up close (one title saw no loss) | 2 to 0.8 ms |
| Reflections and glows in smaller targets, lit with fewer lights | blurrier, flatter reflections | a mirrored scene: 4.3 to 2.1 ms |
| Multisampling at 2x or off | jagged edges | 2x took one world pass from 3.3 to 9 ms |
| Anisotropic filtering off | blurrier floors at a low angle | 4x on four units: 8-9 to 13-16 ms |
| Fewer combiner stages, a lower specular power | broader highlights | a world pass: 10-14 to 9-10 ms |
| Fewer or smaller blended layers and particles | thinner smoke, haze and glow | a blended full-screen pass is about 3 ms in 32-bit |
| A lower resolution (1080i, 720p, 480p) | sharpness | fill follows the pixel count: 1080i is 2.25 times 720p |
| A steady 30 fps for 60 | smoothness in fast motion | the budget doubles to 33.3 ms |

`docs/effects.md`, "Quality tiers at 720p", orders the cuts by the least loss first. Write what the person chose
in `build/profiles/target.md` so the next session keeps it.

Before calling a title done, check:

1. **The GPU's frame is spent.** A 3D title at 5 ms of a 16.7 ms (60 fps) frame is not done: list which of
   `docs/effects.md`'s looks it uses and why the others do not fit, and add effects until the GPU's frame is about
   11 to 13 ms on a console, or about 75% of the title's own budget (or the person says the look is complete).
2. **Every trade was the person's:** the colour depth, the resolution, the frame rate and each effect's quality are
   what they chose, written in `build/profiles/target.md`.
3. **The free rules hold:** Z24S8 where fill matters, BGRA render targets as small as the effect allows, static
   meshes in buffer objects or display lists, mipmapped textures, grouped draws, per-vertex work in vertex programs.
4. **It reports on itself:** frame, CPU and GPU time logged once a second with each pass measured, a line for each
   slow frame, regular logging to a file.
5. **It starts well:** a splash within a fraction of a second, loading behind it, heavy work off the main thread.
6. **It sounds right:** music and effects balanced against each other.
7. **It was tried as a player starts it:** `make run`, from XODK Dash, with a screenshot of every screen shown to the
   person, naming the NV2A features behind each look.

## A title's project

```make
XODK_TITLE := My Title                         # the name the dashboard shows
XODK_TITLE_ID := AB-001                        # two letters and a number, or eight hex digits (saves folder)
XODK_TITLE_VERSION := 1                        # the version an online service is told at sign-in (optional)
XODK_SOURCES := src/main.cpp src/world/world.cpp  # every source, relative to the Makefile
XODK_DISC_FILES := assets/sounds assets/music  # files and folders copied into build/xbox/ (the title's D:)
XODK_TEXTURES := assets/textures/wall.png      # pictures compressed into DDS files at build time
include /path/to/xodk/xodk.mk
```

Lay the folder out as style guide section 3.1 shows: `src/` by functional area with headers beside code, `assets/`,
`third_party/` for pinned other people's code, `build/` for output. Settings are at the top of `xodk.mk`:
`XODK_EXCEPTIONS`, `XODK_THREAD_STACK_SIZE`, `XODK_MEMORY_128MB`, `XODK_CA_BUNDLE`, `XODK_CXXFLAGS_EXTRA`,
`XODK_CFLAGS_EXTRA`, `XODK_LIBRARIES_EXTRA`, `XODK_TEXTURE_OPTIONS`, `XODK_DEBUG`. Start a title by copying
`hello_world/` or the closest sample; keep its `CLAUDE.md`/`AGENTS.md` import.

## The loop: build, run, look, debug, measure

Wrap every command in `timeout`: a hung console does not answer. First run `bin/xodk doctor`; it checks LLVM 21,
Python, gdb, xemu, `/dev/uinput` and every console. Ask the person whether to run on their Xbox or xemu; if
`bin/xodk discover` finds a console, offer it. With no console, use xemu: `make xemu` (or `XODK_XEMU_WINDOW=no make
xemu`) and `make run XODK_TARGET=xemu`. On a console, `bin/xodk console setup --ftp HOST --no-boot-video` then
`bin/xodk console reboot` sets XODK Dash, the debugger and boot video off; `bin/xodk console extensions` lists
extensions.

| Do | Command |
|---|---|
| build | `make -j$(nproc)`; `make XODK_DEBUG=yes` for `build/debug/` |
| send and run | `make run` (or `bin/xodk deploy build/xbox --name NAME --no-wait`) |
| send for gdb | `make deploy`: waits at first instruction for gdb |
| find consoles | `bin/xodk discover`; `bin/xodk doctor` |
| disc image | `make iso` |
| drive the pad | `bin/xodk pad press A`, `stick LEFT 1 0 0.5`, `play FILE`, `release`; `--console HOST` on a console |
| what runs | `bin/xodk status [HOST]` (asked without stopping) |
| debug | `make debug`, or F5 with `vscode_extension/` installed |
| see the screen | `bin/xodk screenshot HOST[:PORT] OUT.png`; `--wait-for-title NAME` |
| title output | `bin/xodk log HOST [--until TEXT --seconds N] [--grep TEXT] [--all]` |
| console facts/files | `bin/xodk console info`, `console list PATH`, `console launch NAME`, `console dash` |
| profile | `make profile FOR=cpu LABEL=before`, then see below; `make profile-compare` compares `before` and `after` |

A title that reports on itself logs once a second: frame time, CPU time, GPU time (`GL_TIME_ELAPSED` queries),
draws, push buffer waits, free memory. `<xodk/graphics/gl/frame_statistics.hpp>` (`gl::CreateFrameStatistics`,
`gl::BeginFrame`/`EndFrame`, `gl::BeginPass`/`EndPass`) logs all of it. A title that will be play-tested prints
`NAME: ready`, a line per state change and per input acted on. Self-checking tests print `NAME: PASS`/`FAIL check` and
`NAME: done, N passed, M failed`.

## Profiling an agent can drive itself

The profiler records a running title through the console debugger and returns a report whose first lines are the
verdict, the capture's quality and the findings. A title that swaps its frames through the SDK (SDL or OpenGL) records
them with no code; `XODK_PROFILE_SCOPE("name");` at the top of a block adds a named span (about 0.7 µs each, so
spans can stay in). Give each pass a `gl::BeginPass` name so GPU time has names too. The loop is in
`agents/optimize.md`; the guide for people, with pictures, is `docs/profiler.md`.

**Capture.** In the title's folder `make profile FOR=quick LABEL=before` records and prints the report. Or let the
tool pick the follow-up capture: `bin/xodk profile auto HOST --symbols build/bin/main.exe --json --summary`.

| Preset (`--for`) | Adds to frames, spans, GPU passes, memory and file calls | Take it when |
|---|---|---|
| `quick` | nothing | first look: is the frame late, and where |
| `cpu` | CPU samples | a finding needs the function or the line |
| `draws` | a record for each draw call | the CPU is busy feeding the GPU |
| `gpu` | one frame measured draw by draw | the GPU is the limit |
| `memory` | allocation call sites | memory shrinks or runs out |
| `hitch` | waits for a frame over 25 ms (one and a half budgets with `--budget`), then records it | a stutter that comes and goes |
| `counters` | Pentium III hardware counters | code is slow with no slow call in it |

**Read** `bin/xodk profile report FILE --json --summary` in this order:

1. `captureQuality`: `trust` must be `good`. With `problems`, `omittedFeatures` or `xemu` set, take the capture
   again as the first finding says before ranking anything.
2. `verdict`: `status` (`within_budget`, `over_budget`, or `counts_only` from xemu), `bottleneck` (`cpu`, `gpu`,
   `none` or `unknown`) and `next`, the step the tool suggests. `within_budget` is about frame time only: a leak or
   an audio stream that runs dry still needs its fix, and `next` then names that finding.
3. `findings[]`, the most severe first and then the costliest. Each has `id`, `severity`, `costMsPerFrame`,
   `summary`, `where[]` (call sites as `function (file:line)`, costliest first), `fix[]` (cheapest fix first),
   `confidence` (`measured` or `inferred`) and, when the capture lacks the data to be sure, `captureMore`: the
   capture to take before changing code.
   `agents/findings.md` has every id with how to confirm it.
4. `frames`, `topSpans`, `topFunctions`, `topLines` for the numbers behind them.

Three rules save wrong conclusions:

- **The measured frame is the profiler's.** `--for gpu` measures one frame draw by draw and paces it. The report
  lists it in `frames.measured`, leaves it out of the average and the over-budget count (`frames.counted`), and
  gives each draw its `typicalGpuMilliseconds` where the measured frame ran it slower than usual. Quote the typical
  time, never the measured one, as what a draw costs.
- **An NV2A finding with several call sites has `sites[]`**, costliest first, each with `draws`, `costMs` and
  sometimes a `note`. Combiner, texture and filter findings are paid per pixel, so a site that covers little of the
  screen with a heavy vertex load is marked not counted: fix its vertex work (`nv2a_heavy_vertex_load`) instead.
- **An SDK function in `where` means the title calls it there.** Fix the title's call, not the SDK.

**Test a guess before writing the fix.** `bin/xodk profile whatif HOST --symbols build/bin/main.exe` switches one
part of the draws down at a time (a one-pixel scissor, tiny textures, one combiner stage, anisotropy off, blending
off and more) and measures the frame with and without it; `--site FILE:LINE` limits it to one draw call. It needs
a console and a scene that holds still.

**Propose.** For each finding worth fixing, tell the person: the call site and the cause in one sentence, the fix,
what it should gain (the finding's cost, or the what-if saving), and whether the picture changes. Do the fixes that
change no pixel; ask before any that does.

**Verify.** Capture again with the same preset and scene, then
`bin/xodk profile compare before.xprof after.xprof --expect "frame:average<16.7ms" --fail-on-regression`, with the
title's own budget in place of 16.7 ms. The budget is the title's target, not always 60 fps: set it in the title with
`xodk::profile::SetFrameBudget(33.3f)`, or pass `--budget 30fps` (or `50hz`, `20`) to any profile command. Use
`profile check FILE --max-frame-ms MS --p99-ms MS --max-over-budget N --span NAME=MS --counter NAME=VALUE` in a
script, or keep the limits in `profile_limits.json` (`agents/optimize.md` shows one). `--fail-on-regression` judges
the frame average, the longest frame, the GPU average, each GPU pass and the lowest free memory. Differences under
5% are noise; code layout moves copy-bound timings; compare only same-option captures.

**Console vs xemu.** Take timing captures on a console. xemu reports counts, bytes, pixels and static facts only;
its verdict says `counts_only`.

**The samples.** `samples/perf_profiler/` has eight titles with one planted problem each, a run-time fix switch,
shipped before and after captures and a README that walks the diagnosis. Read the one closest to a finding.

## When something goes wrong

| Symptom | First check | Then |
|---|---|---|
| A command hangs or a console does not answer | `bin/xodk doctor`, `bin/xodk status HOST` | `docs/debugging.md`, "Set up the console once" |
| Black screen after `make deploy` | the title waits for gdb: use `make run`, or attach with `make debug` | `docs/debugging.md`, "From a terminal" |
| Black screen at start for seconds | nothing is swapped before loading: splash first | `PERFORMANCE.md` section 3 |
| A crash or a stop | `make XODK_DEBUG=yes`, `make debug`: gdb stops at the source line; take `bt` | `docs/debugging.md` |
| A hang | `bin/xodk status HOST`, `bin/xodk log HOST --all`; attach gdb and take `bt` of each thread | every wait needs a timeout |
| Right in xemu, wrong or stopped on a console | the NV2A's hardware rules; xemu checks none | `PERFORMANCE.md` section 9 |
| Bands in a 16-bit xemu screenshot | xemu does not dither; judge on a console | `PERFORMANCE.md` section 2 |
| A load fails or memory runs out | the GPU heap's line on the debug output; `--for memory` | `PERFORMANCE.md` section 11 |
| Stutter with a good average | `--for hitch`; the slow-frame lines of the frame statistics | `agents/optimize.md` |
| Sound crackles or drops | the audio findings of a `quick` capture; crackle on loud effects only is the mix's level | `docs/audio.md`, `PERFORMANCE.md` section 10 |
| `profile` prints a warning or fails | the message's row | `docs/profiler/reference/messages.md` |
| The link fails on a kernel import | the title uses an export the retail kernel lacks | `README.md`, "Rules a title is held to" |

Say what you saw, what you checked and what it showed. When a cause is a guess, say so and name the capture or the
gdb step that would settle it.

## Code style

XODK's own code and every sample follow `docs/cpp_style.md`; a title may have its own style, but when the person has
none write it in this one: C++23, `constexpr`, `nullptr`, `static_cast`, `enum class` with a fixed underlying type,
descriptive names, function bodies spanning lines, `if`/`for` bodies on their own line, four spaces, lines at most
160 characters, warnings as errors. Functions PascalCase verb-first, types PascalCase, locals camelCase, constants
UPPER_SNAKE_CASE, files lower_snake_case. Errors as values: a `[[nodiscard]]` `bool`, `std::optional` or result enum
with a `Describe...` function; check every SDK result and log the failure. Each file: what it does, includes, file
constants/types, file state, sections under `// --- Title`. Comments say why and stay true; no history or dead code.
Text on screen is short and plain.

## Depth pages

`README.md` has the API at a glance; `PERFORMANCE.md` the measured rules; `agents/` has the pages written for
agents (`build_a_title.md`, `ui.md`, `live.md`, `drive_a_console.md`, `optimize.md`, `findings.md`,
`measurable_title.md`); `docs/` has one page per area (UI, SDL3, OpenGL, shaders, effects, audio, files, networking, Xbox Live, system, media,
debugging, porting, cpp_style) plus `docs/profiler.md` for the profiler and `samples/README.md` for complete titles.
When a task needs a rule not decided yet, ask the person; never leave a provisional rule in shipped code. When the
person asks for something that breaks these guides, warn
them first, say why, and follow their choice if they still want it.
