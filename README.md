> [!IMPORTANT]
> This repository contains the SDK's source code - Get the pre-built SDK from [XODK releases](https://github.com/kooscode/xodk/releases), then follow [Getting started](#getting-started).

<p align="center"><img src="docs/images/xodk_lineage.svg" alt="nxdk, nxdk-pdclib, xgu, nxdk-sdl3, nxdk-gles11, nxdk-audio, LLVM 21, picolibc, SDL 3.4, lwIP, Mbed TLS, FreeType, Modern DOS, XODK's own OpenGL, video, audio, shaders, UI, debugging, Performance Profiler and Xbox Live, and OXOS flowing into XODK" width="100%"></p>

<h1 align="center">XODK</h1>
<p align="center"><b>The Xbox Open Development Kit</b> &nbsp;·&nbsp; pronounced <i>“exotic”</i>: /ɪɡˈzɒtɪk/, <b>ig-ZOT-ik</b></p>
<p align="center">
  Fast 3D on the NV2A, hardware audio with DSP effects, every controller, video, the network<br>
  and a modern C17 and C++23 runtime on LLVM 21: one SDK for the original Xbox.
</p>

<table>
<tr>
<th width="50%">Multi-platform support</th>
<th width="50%">Xbox Live support</th>
</tr>
<tr>
<td align="center" valign="middle"><img src="docs/images/multi_platform.png" alt="Multi-platform support: Windows, macOS and Linux" width="430"></td>
<td align="center" valign="middle"><a href="https://xb.live"><img src="https://xb.live/icon.png" alt="XB Live" height="130"></a><br><b><a href="https://xb.live">XB LIVE</a></b></td>
</tr>
<tr>
<td valign="top"><sub>Develop, debug and profile original Xbox titles on Windows, macOS or Linux, and target xemu or console hardware, with remote deployment, debugging and profiling, and automated xemu set-up.</sub></td>
<td valign="top"><sub>Xbox Live for homebrew titles: sign-in, matchmaking, friends, invitations and leaderboards (<a href="sdk/docs/live.md">guide</a>). Sign up for the Xbox Live revival service <a href="https://xb.live">XB LIVE</a>.</sub></td>
</tr>
</table>

## Getting started

1. **Get it:** download the zip for your system from the [XODK releases](https://github.com/kooscode/xodk/releases) and unzip it:
   `xodk_vX.Y.Z_linux_x86_64.zip`, and from v0.1.15-BETA also `darwin_arm64` (macOS on Apple Silicon) and `windows_x86_64`.
2. **Set up:** follow the install steps in the zip's [`README.md`](package/README.md).
3. **Build Hello World:** `cd hello_world && make`, then run `build/xbox/default.xbe` on a console, or `make iso` for xemu.
4. **Go further:** [`sdk/README.md`](sdk/README.md) (`xodk/README.md` in the zip) has the API and the details.
5. **With a coding agent:** point it at [`sdk/AGENTS.md`](sdk/AGENTS.md) (`xodk/AGENTS.md` in the zip).

## What's in it

- **One SDK:** C++23, LLVM 21, SDL3, OpenGL, audio, video and networking in one zip.
- **VS Code:** Xbox LAN autodiscovery, and F5 to build, deploy and debug.
- **Remote debugging:** gdb breakpoints, watchpoints and stepping, in titles and the kernel.
- **Debug any title:** attach to running XODK or retail titles.
- **One-click xemu:** a full emulated console with the debugger, no Xbox needed.
- **Virtual Controller:** play any console or xemu over the LAN.
- **Screenshots:** any running title as a PNG over the LAN, in under 2 s.
- **Performance Profiler:** frame time, CPU samples, per-draw GPU time, memory and file I/O, with findings ranked by severity and ms/frame.
- **User interface:** XODK UI's themed menus, settings, dialogs, lists and on-screen keyboard, on their own or over a 3D scene.
- **3D:** OpenGL 1.5 with shaders, DXT textures, Z-cull and GPU timers on the NV2A.
- **Audio:** APU voices, 3D HRTF and DSP effects.
- **Video:** MPEG-1/2 up to 720p, full screen or on any texture.
- **Input:** every controller, wheel, stick and memory unit, with hot-plug and rumble.
- **SDL3:** image, ttf, mixer and net.
- **Files:** saves a power cut can't break, INI, JSON and zip.
- **Title helpers:** sound effects, on-screen text and per-pass GPU timing.
- **Network:** sockets, TLS and HTTPS.
- **Xbox Live:** sign-in, sessions between consoles, friends, invitations and leaderboards ([guide](sdk/docs/live.md)).
- **Disc images:** `make iso` builds a disc image of the title that xemu or an ISO launcher can mount.
- **Performance guide:** real-console timings, plus the GPU traps xemu misses ([`PERFORMANCE.md`](sdk/PERFORMANCE.md), with an
  [effects cookbook](sdk/docs/effects.md)).
- **Built for AI agents:** steering docs ([`AGENTS.md`](sdk/AGENTS.md), [`agents/`](sdk/agents/)) for building, deploying, debugging and profiling a title unattended.
- **Free to ship:** MIT licence.

## Debugging

Debugging over the network or serial needs the **[OXOS](https://github.com/kooscode/oxos) BIOS v0.6.0 or later** on the console (or in xemu).

- **VS Code extension:** ships with the SDK; lists consoles and xemu sessions, with Deploy, Screenshot, Virtual Controller,
  Enable Debugger and Power Off on each
- **Attach Debugger:** retail titles built with XDK 4721 onwards over the network (earlier ones over serial)
- **XODK Debug Dash:** the same feel as the XDK's debug dashboard; receives and launches builds
- **gdb:** plain `gdb-multiarch` over the network or serial (`make debug`), so any gdb front end works: CLion, Emacs, scripts
- **Screenshots:** VS Code or `xodk screenshot` (OXOS 0.6.8 or later)
- **Virtual Controller:** VS Code or `xodk pad`, any port, buttons held for chords (a console needs OXOS 0.6.10's remote pad)
- **Logs and status without stopping the title:** `xodk log`, `xodk status` (OXOS 0.6.9)
- **Performance Profiler:** VS Code or `xodk profile` (OXOS 0.6.11-BETA or later); [below](#xodk-performance-profiler)
- **Console set-up from the PC:** `xodk doctor` says what is missing, `xodk console setup` installs the dash, and the
  debugger is turned on through XODK Dash

<table>
<tr>
<th width="50%"><a href="https://github.com/kooscode/oxos">OXOS</a></th>
<th width="50%">XODK Debug Dash</th>
</tr>
<tr>
<td><img src="docs/images/oxos_splash.jpg" alt="OXOS, the open BIOS and kernel with the debugger" width="450"></td>
<td><img src="docs/images/xodk_dash.jpg" alt="XODK Dash at 480p: the console card with the FTP server's and the debugger's state, and the title folders as a tree" width="450"></td>
</tr>
<tr>
<td><sub>OXOS, the open BIOS and kernel with the debugger.</sub></td>
<td><sub>XODK Dash at 480p: the console card and the title folders as a tree, built on XODK UI.</sub></td>
</tr>
</table>

<table>
<tr>
<th width="50%">VS Code: build and deploy</th>
<th width="50%">VS Code: at a breakpoint, the title's output in the Debug Console</th>
</tr>
<tr>
<td><img src="docs/images/vscode_deploy.png" alt="VS Code with the XODK extension: the XODK Consoles list, Deploy &amp; Launch on the debug kit" width="450"></td>
<td><img src="docs/images/vscode_breakpoint.png" alt="VS Code with the XODK extension: hello_world stopped at a breakpoint on the debug kit, its debug output in the Debug Console, Stop the title in the toolbar" width="450"></td>
</tr>
</table>

<p><b>VS Code: Screenshot on a console</b>, saved as a PNG in the project's <code>build/screenshots/</code> and opened in the editor<br>
<img src="docs/images/vscode_screenshot.jpg" alt="VS Code with the XODK extension: Screenshot on a console running Second Reality Remastered, the console's screen opened beside the code" width="900"></p>

<table>
<tr>
<th width="50%">The Virtual Controller on a console (OXOS's remote pad)</th>
<th width="50%">The console's screen: the gamepad sample sees the same input</th>
</tr>
<tr>
<td><img src="docs/images/virtual_controller_console.png" alt="VS Code: the Virtual Controller on a console over OXOS's remote pad: A and WHITE held, the left stick up and left and the right trigger at 81%, with Screenshot, Reboot and Power Off, beside the XODK Consoles list showing the console's video mode, 720p (16:9)" width="450"></td>
<td><img src="docs/images/virtual_controller_gamepad.png" alt="The console's screen: XODK's gamepad sample shows a Controller S on port 1 with A and WHITE pressed, the left stick up and left and the right trigger at 79%" width="450"></td>
</tr>
</table>

Set-up: [`sdk/docs/debugging.md`](sdk/docs/debugging.md)

### XODK Performance Profiler

Captures a running title through the console's debugger and reports where the frame time goes. Timings need a console; xemu gives counts only.

- **Verdict:** on or over the frame budget, CPU-bound or GPU-bound.
- **Findings:** ranked by severity, then ms/frame, each with its call site and a fix.
- **Records:** frames, spans, CPU samples, Pentium III hardware counters, per-draw CPU and GPU time, overdraw, NV2A pipeline state, memory, allocations, file I/O and audio.
- **Profile view:** timeline, flame graph and NV2A pipeline panel in VS Code, linked to the source line.
- **What-if:** the GPU cost of one part of a draw's state, measured before the fix is written.
- **Compare and check:** before/after captures side by side, and limits that fail a build.
- **For agents:** JSON reports with stable finding ids ([`sdk/agents/optimize.md`](sdk/agents/optimize.md)).

```sh
make profile FOR=cpu    # capture the running title for five seconds and print the report
```

The report opens with the verdict and the findings (the `cpu_hot_function` sample, call site shortened):

```text
Verdict: OVER BUDGET, CPU-bound. 34.4 ms average against 16.7 ms, 175 of 175 frames over.
Findings (ms a frame they cost):
  1. 23.23 ms  MEDIUM  UpdateWaves (main.cpp:99) carries 67% of the thread's samples
```

<p><b>The profile view's timeline</b>, each numbered row explained in the <a href="sdk/docs/profiler.md">guide</a><br>
<img src="sdk/docs/images/profiler_view.png" alt="The profile view of a capture: timeline rows for frames, GPU, spans, CPU threads, interrupts, memory and counters" width="900"></p>

<table>
<tr>
<th width="50%"><a href="sdk/samples/perf_profiler/cpu_hot_function/">Flame graph: a hot function, down to its source line</a></th>
<th width="50%"><a href="sdk/samples/perf_profiler/nv2a_pipeline/">NV2A pipeline panel: one card per call site, findings in red</a></th>
</tr>
<tr>
<td valign="top"><img src="sdk/samples/perf_profiler/cpu_hot_function/view_before.png" alt="The profile view of the cpu_hot_function sample: three late frames on the timeline, and a flame graph whose widest bar, UpdateWaves, holds 78.8% of the CPU samples" width="450"></td>
<td valign="top"><img src="sdk/samples/perf_profiler/nv2a_pipeline/view_before.png" alt="The profile view of the nv2a_pipeline sample: a GPU-bound frame on the timeline, and the NV2A pipeline panel with dead combiner stages, anisotropic filtering and a long vertex program marked red" width="450"></td>
</tr>
</table>

Guide: [`sdk/docs/profiler.md`](sdk/docs/profiler.md) &nbsp;·&nbsp; Worked examples: [eight profiling samples](#profiling)

## On a real Xbox

Three titles built on XODK, with full source code to all three!

<table>
<tr>
<th width="33%"><a href="https://github.com/kooscode/brick_and_mortal">Brick &amp; Mortal</a></th>
<th width="33%"><a href="https://github.com/kooscode/redbaboon_remastered">RedBaboon Remastered</a></th>
<th width="33%"><a href="https://github.com/kooscode/SecondReality_Remastered">Second Reality Remastered</a></th>
</tr>
<tr>
<td width="33%"><a href="https://github.com/kooscode/brick_and_mortal"><img src="docs/images/brick_and_mortal_ember_king.jpg" alt="Brick &amp; Mortal: the Ember King in his citadel, rings of fire across the arena" width="300"></a></td>
<td width="33%"><a href="https://github.com/kooscode/redbaboon_remastered"><img src="docs/images/redbaboon_sunset.jpg" alt="RedBaboon Remastered in a sunset dogfight" width="300"></a></td>
<td width="33%"><a href="https://github.com/kooscode/SecondReality_Remastered"><img src="docs/images/second_reality_lens.jpg" alt="Second Reality Remastered: the glass ball over the face, in smoke and embers" width="300"></a></td>
</tr>
<tr>
<td><sub>An original voxel dungeon crawler: twenty floors, four guardians and the Ember King, at 720p and 60 frames a second.</sub></td>
<td><sub>A complete title built on XODK: 1930s air combat at 720p in 16-bit colour, with DSP reverb and APU sound effects.</sub></td>
<td><sub>Future Crew's 1993 demo remastered at 720p on the 1993 timing: register combiners, Z-cull, tiled buffers and the APU's DSP.</sub></td>
</tr>
</table>

## Examples Included with XODK:

Each is a complete title with its own README, in [`sdk/samples/`](sdk/samples/).

### Showcase

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/showcase/neon_alley/"><img src="sdk/samples/showcase/neon_alley/screenshot.png" alt="neon_alley" width="300" height="225"></a><br><b><a href="sdk/samples/showcase/neon_alley/">neon_alley</a></b><br><sub>the tech demo: bump-mapped alley, shadows, reflections, rain</sub></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

### Profiling

Eight titles, each with one performance defect and a run-time switch that fixes it. Each README covers the capture, the diagnosis down to the source line, the fix and the before/after comparison. Guide: [`docs/profiler.md`](sdk/docs/profiler.md).

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/perf_profiler/cpu_hot_function/"><img src="sdk/samples/perf_profiler/cpu_hot_function/screenshot.png" alt="cpu_hot_function" width="300" height="225"></a><br><b><a href="sdk/samples/perf_profiler/cpu_hot_function/">cpu_hot_function</a></b><br><sub>CPU hot spot: per-vertex libm calls, traced to the source line</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/perf_profiler/draw_calls/"><img src="sdk/samples/perf_profiler/draw_calls/screenshot.png" alt="draw_calls" width="300" height="225"></a><br><b><a href="sdk/samples/perf_profiler/draw_calls/">draw_calls</a></b><br><sub>draw call overhead: 484 small draws a frame with state sent again for each</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/perf_profiler/gpu_overdraw/"><img src="sdk/samples/perf_profiler/gpu_overdraw/screenshot.png" alt="gpu_overdraw" width="300" height="225"></a><br><b><a href="sdk/samples/perf_profiler/gpu_overdraw/">gpu_overdraw</a></b><br><sub>fill-rate bound: 38x overdraw from full-screen blended layers</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/perf_profiler/audio_thread/"><img src="sdk/samples/perf_profiler/audio_thread/screenshot.png" alt="audio_thread" width="300" height="225"></a><br><b><a href="sdk/samples/perf_profiler/audio_thread/">audio_thread</a></b><br><sub>worker-thread load: per-sample libm calls in the audio callback</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/perf_profiler/file_stalls/"><img src="sdk/samples/perf_profiler/file_stalls/screenshot.png" alt="file_stalls" width="300" height="225"></a><br><b><a href="sdk/samples/perf_profiler/file_stalls/">file_stalls</a></b><br><sub>frame hitches from unbuffered file reads on the main thread</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/perf_profiler/memory/"><img src="sdk/samples/perf_profiler/memory/screenshot.png" alt="memory" width="300" height="225"></a><br><b><a href="sdk/samples/perf_profiler/memory/">memory</a></b><br><sub>heap leak traced to its call site; uncompressed textures</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/perf_profiler/cache_misses/"><img src="sdk/samples/perf_profiler/cache_misses/screenshot.png" alt="cache_misses" width="300" height="225"></a><br><b><a href="sdk/samples/perf_profiler/cache_misses/">cache_misses</a></b><br><sub>cache misses: 64-byte padded records against packed arrays, measured with hardware counters</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/perf_profiler/nv2a_pipeline/"><img src="sdk/samples/perf_profiler/nv2a_pipeline/screenshot.png" alt="nv2a_pipeline" width="300" height="225"></a><br><b><a href="sdk/samples/perf_profiler/nv2a_pipeline/">nv2a_pipeline</a></b><br><sub>dead combiner stages, a long vertex program and anisotropy, isolated by what-if switches</sub></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

### Graphics: OpenGL

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_envmap/"><img src="sdk/samples/graphics_opengl/gl_envmap/screenshot.png" alt="gl_envmap" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_envmap/">gl_envmap</a></b><br><sub>cube-map reflections and bloom through FBOs</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_shadow/"><img src="sdk/samples/graphics_opengl/gl_shadow/screenshot.png" alt="gl_shadow" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_shadow/">gl_shadow</a></b><br><sub>shadow mapping with depth textures</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_bump/"><img src="sdk/samples/graphics_opengl/gl_bump/screenshot.png" alt="gl_bump" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_bump/">gl_bump</a></b><br><sub>dot3 bump mapping with register combiners</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_skinning/"><img src="sdk/samples/graphics_opengl/gl_skinning/screenshot.png" alt="gl_skinning" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_skinning/">gl_skinning</a></b><br><sub>matrix-palette skinning in a vertex program</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_particles/"><img src="sdk/samples/graphics_opengl/gl_particles/screenshot.png" alt="gl_particles" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_particles/">gl_particles</a></b><br><sub>point-sprite particles</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_lighting/"><img src="sdk/samples/graphics_opengl/gl_lighting/screenshot.png" alt="gl_lighting" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_lighting/">gl_lighting</a></b><br><sub>fixed-function lights and fog</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_mesh/"><img src="sdk/samples/graphics_opengl/gl_mesh/screenshot.png" alt="gl_mesh" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_mesh/">gl_mesh</a></b><br><sub>the gpu_mesh model in OpenGL: buffer objects, mipmaps</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_triangle/"><img src="sdk/samples/graphics_opengl/gl_triangle/screenshot.png" alt="gl_triangle" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_triangle/">gl_triangle</a></b><br><sub>OpenGL 1.5 through SDL</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/video_modes/"><img src="sdk/samples/graphics_opengl/video_modes/screenshot.png" alt="video_modes" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/video_modes/">video_modes</a></b><br><sub>480p to 1080i, 32- and 16-bit</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_post_effects/"><img src="sdk/samples/graphics_opengl/gl_post_effects/screenshot.png" alt="gl_post_effects" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_post_effects/">gl_post_effects</a></b><br><sub>depth of field and heat haze through FBOs, with each pass's GPU time</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_occlusion_queries/"><img src="sdk/samples/graphics_opengl/gl_occlusion_queries/screenshot.png" alt="gl_occlusion_queries" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_occlusion_queries/">gl_occlusion_queries</a></b><br><sub>sun glare and occlusion culling with queries</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_stencil/"><img src="sdk/samples/graphics_opengl/gl_stencil/screenshot.png" alt="gl_stencil" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_stencil/">gl_stencil</a></b><br><sub>stencil shadow volumes, a mirror with a clip plane, overdraw</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_frame_pacing/"><img src="sdk/samples/graphics_opengl/gl_frame_pacing/screenshot.png" alt="gl_frame_pacing" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_frame_pacing/">gl_frame_pacing</a></b><br><sub>a steady 60 or 30 fps: CPU and GPU times, fences, no stalls</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_fill_rate_lab/"><img src="sdk/samples/graphics_opengl/gl_fill_rate_lab/screenshot.png" alt="gl_fill_rate_lab" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_fill_rate_lab/">gl_fill_rate_lab</a></b><br><sub>Z-cull, 16-bit colour, tiles, multisampling: each timed live</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_compressed_textures/"><img src="sdk/samples/graphics_opengl/gl_compressed_textures/screenshot.png" alt="gl_compressed_textures" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_compressed_textures/">gl_compressed_textures</a></b><br><sub>DDS textures made at build time, a cube map compressed on the console</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_per_pixel_lighting/"><img src="sdk/samples/graphics_opengl/gl_per_pixel_lighting/screenshot.png" alt="gl_per_pixel_lighting" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_per_pixel_lighting/">gl_per_pixel_lighting</a></b><br><sub>per-pixel diffuse and specular: a vertex program and eight combiner stages</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_water/"><img src="sdk/samples/graphics_opengl/gl_water/screenshot.png" alt="gl_water" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_water/">gl_water</a></b><br><sub>rippling reflections with a texture shader's offset read</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_glow/"><img src="sdk/samples/graphics_opengl/gl_glow/screenshot.png" alt="gl_glow" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_glow/">gl_glow</a></b><br><sub>glow gathered small in BGRA targets, blurred and added once</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_opengl/gl_transitions/"><img src="sdk/samples/graphics_opengl/gl_transitions/screenshot.png" alt="gl_transitions" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_opengl/gl_transitions/">gl_transitions</a></b><br><sub>screen transitions: melt, flip, dust to dust, shatter, wipes and more</sub></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

### Graphics: GPU

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_gpu/gpu_mesh/"><img src="sdk/samples/graphics_gpu/gpu_mesh/screenshot.png" alt="gpu_mesh" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_gpu/gpu_mesh/">gpu_mesh</a></b><br><sub>a model lit by a vertex program, straight on the push buffer</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_gpu/gpu_bumpenv_ripple/"><img src="sdk/samples/graphics_gpu/gpu_bumpenv_ripple/screenshot.png" alt="gpu_bumpenv_ripple" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_gpu/gpu_bumpenv_ripple/">gpu_bumpenv_ripple</a></b><br><sub>a ps.1.1 bump-environment ripple</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_gpu/gpu_triangle/"><img src="sdk/samples/graphics_gpu/gpu_triangle/screenshot.png" alt="gpu_triangle" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_gpu/gpu_triangle/">gpu_triangle</a></b><br><sub>the push buffer API and shader text</sub></td>
</tr>
</table>

### Graphics: SDL

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_sdl/sdl_game/"><img src="sdk/samples/graphics_sdl/sdl_game/screenshot.png" alt="sdl_game" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_sdl/sdl_game/">sdl_game</a></b><br><sub>a complete small 2D title on SDL3</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/graphics_sdl/sdl3_shader/"><img src="sdk/samples/graphics_sdl/sdl3_shader/screenshot.png" alt="sdl3_shader" width="300" height="225"></a><br><b><a href="sdk/samples/graphics_sdl/sdl3_shader/">sdl3_shader</a></b><br><sub>SDL drawing mixed with GPU programs</sub></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

### Media

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/media/video_player/"><img src="sdk/samples/media/video_player/screenshot.png" alt="video_player" width="300" height="225"></a><br><b><a href="sdk/samples/media/video_player/">video_player</a></b><br><sub>MPEG-1/2 video with sound, seeking</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/media/video_on_mesh/"><img src="sdk/samples/media/video_on_mesh/screenshot.png" alt="video_on_mesh" width="300" height="225"></a><br><b><a href="sdk/samples/media/video_on_mesh/">video_on_mesh</a></b><br><sub>a looping clip as the texture of 3D objects</sub></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

### Audio

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/audio/audio_effects/"><img src="sdk/samples/audio/audio_effects/screenshot.png" alt="audio_effects" width="300" height="225"></a><br><b><a href="sdk/samples/audio/audio_effects/">audio_effects</a></b><br><sub>I3DL2 reverb and DSP effects</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/audio/audio_spatial/"><img src="sdk/samples/audio/audio_spatial/screenshot.png" alt="audio_spatial" width="300" height="225"></a><br><b><a href="sdk/samples/audio/audio_spatial/">audio_spatial</a></b><br><sub>3D sound through the APU's HRTF</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/audio/audio_midi/"><img src="sdk/samples/audio/audio_midi/screenshot.png" alt="audio_midi" width="300" height="225"></a><br><b><a href="sdk/samples/audio/audio_midi/">audio_midi</a></b><br><sub>MIDI with a SoundFont via SDL_mixer</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/audio/audio_stream/"><img src="sdk/samples/audio/audio_stream/screenshot.png" alt="audio_stream" width="300" height="225"></a><br><b><a href="sdk/samples/audio/audio_stream/">audio_stream</a></b><br><sub>an ADPCM stream on an APU voice</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/audio/audio_synth/"><img src="sdk/samples/audio/audio_synth/screenshot.png" alt="audio_synth" width="300" height="225"></a><br><b><a href="sdk/samples/audio/audio_synth/">audio_synth</a></b><br><sub>a polyphonic synth on hardware voices and their envelopes</sub></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

### User interface

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/ui/ui_gallery/"><img src="sdk/samples/ui/ui_gallery/screenshot.png" alt="ui_gallery" width="300" height="225"></a><br><b><a href="sdk/samples/ui/ui_gallery/">ui_gallery</a></b><br><sub>XODK's widgets: tabs, panels, buttons, tree, dialogs</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/ui/ui_menu/"><img src="sdk/samples/ui/ui_menu/screenshot.png" alt="ui_menu" width="300" height="225"></a><br><b><a href="sdk/samples/ui/ui_menu/">ui_menu</a></b><br><sub>a title's start screen with menu buttons</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/ui/ui_settings/"><img src="sdk/samples/ui/ui_settings/screenshot.png" alt="ui_settings" width="300" height="225"></a><br><b><a href="sdk/samples/ui/ui_settings/">ui_settings</a></b><br><sub>an options screen: tabs, choices, volume bars</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/ui/ui_saves/"><img src="sdk/samples/ui/ui_saves/screenshot.png" alt="ui_saves" width="300" height="225"></a><br><b><a href="sdk/samples/ui/ui_saves/">ui_saves</a></b><br><sub>a save manager: rename, copy, delete</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/ui/ui_text_editor/"><img src="sdk/samples/ui/ui_text_editor/screenshot.png" alt="ui_text_editor" width="300" height="225"></a><br><b><a href="sdk/samples/ui/ui_text_editor/">ui_text_editor</a></b><br><sub>a text editor on example files</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/ui/ui_file_browser/"><img src="sdk/samples/ui/ui_file_browser/screenshot.png" alt="ui_file_browser" width="300" height="225"></a><br><b><a href="sdk/samples/ui/ui_file_browser/">ui_file_browser</a></b><br><sub>the drives as a tree; launching a title</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/ui/ui_network/"><img src="sdk/samples/ui/ui_network/screenshot.png" alt="ui_network" width="300" height="225"></a><br><b><a href="sdk/samples/ui/ui_network/">ui_network</a></b><br><sub>network settings typed on the on-screen keyboard</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/ui/ui_fonts/"><img src="sdk/samples/ui/ui_fonts/screenshot.png" alt="ui_fonts" width="300" height="225"></a><br><b><a href="sdk/samples/ui/ui_fonts/">ui_fonts</a></b><br><sub>a TrueType font loaded into every widget</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/ui/ui_stress/"><img src="sdk/samples/ui/ui_stress/screenshot.png" alt="ui_stress" width="300" height="225"></a><br><b><a href="sdk/samples/ui/ui_stress/">ui_stress</a></b><br><sub>long labels, extreme values, narrow panels, many tabs</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/ui/ui_skin/"><img src="sdk/samples/ui/ui_skin/screenshot.png" alt="ui_skin" width="300" height="225"></a><br><b><a href="sdk/samples/ui/ui_skin/">ui_skin</a></b><br><sub>the widgets in a title's own look: steel plates, embers, its own lettering</sub></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

### Input

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/input/gamepad/"><img src="sdk/samples/input/gamepad/screenshot.png" alt="gamepad" width="300" height="225"></a><br><b><a href="sdk/samples/input/gamepad/">gamepad</a></b><br><sub>every controller, pressures, rumble</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/input/text_input/"><img src="sdk/samples/input/text_input/screenshot.png" alt="text_input" width="300" height="225"></a><br><b><a href="sdk/samples/input/text_input/">text_input</a></b><br><sub>the on-screen keyboard</sub></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

### Network

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/network/lan/"><img src="sdk/samples/network/lan/screenshot.png" alt="lan" width="300" height="225"></a><br><b><a href="sdk/samples/network/lan/">lan</a></b><br><sub>consoles finding each other on the LAN</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/network/https_client/"><img src="sdk/samples/network/https_client/screenshot.png" alt="https_client" width="300" height="225"></a><br><b><a href="sdk/samples/network/https_client/">https_client</a></b><br><sub>HTTPS with TLS 1.3</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/network/http_server/"><img src="sdk/samples/network/http_server/screenshot.png" alt="http_server" width="300" height="225"></a><br><b><a href="sdk/samples/network/http_server/">http_server</a></b><br><sub>a web server on the console</sub></td>
</tr>
</table>

### Xbox Live

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/live/live_sign_in/"><img src="sdk/samples/live/live_sign_in/screenshot.png" alt="live_sign_in" width="300" height="225"></a><br><b><a href="sdk/samples/live/live_sign_in/">live_sign_in</a></b><br><sub>signing a stored user in to Xbox Live</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/live/live_session/"><img src="sdk/samples/live/live_session/screenshot.png" alt="live_session" width="300" height="225"></a><br><b><a href="sdk/samples/live/live_session/">live_session</a></b><br><sub>hosting a session, and searching, joining and sockets between two consoles</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/live/live_friends/"><img src="sdk/samples/live/live_friends/screenshot.png" alt="live_friends" width="300" height="225"></a><br><b><a href="sdk/samples/live/live_friends/">live_friends</a></b><br><sub>a friends list with states, requests and invitations, and a leaderboard</sub></td>
</tr>
</table>

### System

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/system/console_info/"><img src="sdk/samples/system/console_info/screenshot.png" alt="console_info" width="300" height="225"></a><br><b><a href="sdk/samples/system/console_info/">console_info</a></b><br><sub>what the console reports</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/system/saves/"><img src="sdk/samples/system/saves/screenshot.png" alt="saves" width="300" height="225"></a><br><b><a href="sdk/samples/system/saves/">saves</a></b><br><sub>saves the dashboard lists by name</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/system/threads/"><img src="sdk/samples/system/threads/screenshot.png" alt="threads" width="300" height="225"></a><br><b><a href="sdk/samples/system/threads/">threads</a></b><br><sub>loading on a worker thread</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/system/files/"><img src="sdk/samples/system/files/screenshot.png" alt="files" width="300" height="225"></a><br><b><a href="sdk/samples/system/files/">files</a></b><br><sub>drives and files with stdio</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/system/gamma/"><img src="sdk/samples/system/gamma/screenshot.png" alt="gamma" width="300" height="225"></a><br><b><a href="sdk/samples/system/gamma/">gamma</a></b><br><sub>gamma ramps and fades</sub></td>
<td align="left" valign="top" width="33%"><a href="sdk/samples/system/usb/"><img src="sdk/samples/system/usb/screenshot.png" alt="usb" width="300" height="225"></a><br><b><a href="sdk/samples/system/usb/">usb</a></b><br><sub>USB devices coming and going</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/system/memory_units/"><img src="sdk/samples/system/memory_units/screenshot.png" alt="memory_units" width="300" height="225"></a><br><b><a href="sdk/samples/system/memory_units/">memory_units</a></b><br><sub>memory units and their files</sub></td>
<td align="left" valign="top" width="33%"><b><a href="sdk/samples/system/led/">led</a></b><br><sub>the front panel LED</sub></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

### Basics

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="sdk/samples/basics/hello/"><img src="sdk/samples/basics/hello/screenshot.png" alt="hello" width="300" height="225"></a><br><b><a href="sdk/samples/basics/hello/">hello</a></b><br><sub>the smallest title</sub></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

## Building the SDK from source

Builds on Linux x86-64 (or WSL), macOS on Apple Silicon and Windows x64. Needs LLVM 21, GNU make 4, Python 3.10 or later
and a host C/C++ compiler.

- **macOS:** `brew install llvm@21 lld@21 make python binutils i386-elf-gdb`; Homebrew's GNU make is `gmake`.
- **Windows:** native GNU make with a busybox shell and tools on the PATH (w64devkit 2.9.0 has both), LLVM's 21.1.8
  release with `XODK_LLVM` naming its folder, and a MinGW host compiler in `HOST_CXX` and `HOST_CC`.
  [`.github/workflows/build.yml`](.github/workflows/build.yml) has the exact set-up.

```
git clone --recursive <this repository> xodk && cd xodk
make -j16                     # the SDK, in build/sdk/xodk
make samples                  # every sample
make host_tests               # the tests that run on this machine (tests/*_host)
make sample_screenshots       # before a release: every sample in xemu on OXOS, photographed (a black screen fails)
make package VERSION=0.1.0    # the SDK zip
```

| Folder | Holds |
|---|---|
| `src/` | the libraries, one folder per area; `src/engines/` has SDL3 and OpenGL |
| `sdk/` | what ships as is: `xodk.mk`, the umbrella headers, the samples, XODK Dash, the SDK's README |
| `package/` | the zip's top level: its README and the `hello_world` title |
| `make/` | the build and the third-party libraries' make fragments |
| `tools/` | host tools: cxbe, shader tools, the `xodk` deploy, debug and profile tool, the VS Code extension |
| `tests/` | host tests and test titles for xemu and consoles |
| `third_party/` | upstream code as pinned submodules |
| `docs/` | the code style, and this page's pictures |

## Licence

MIT; titles may use any licence. Third-party components keep theirs: [`THIRD_PARTY.md`](THIRD_PARTY.md).
