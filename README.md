> [!IMPORTANT]
> This repository contains the SDK's source code - Get the pre-built SDK from [XODK releases](https://github.com/kooscode/xodk/releases).

<p align="center"><img src="docs/images/xodk_lineage.svg" alt="nxdk, nxdk-pdclib, xgu, nxdk-sdl3, nxdk-gles11, nxdk-audio, LLVM 21, picolibc, SDL 3.4, lwIP, Mbed TLS, FreeType, Modern DOS, XODK's own OpenGL, video, audio, shaders, UI and debugging, and OXOS flowing into XODK" width="100%"></p>

<h1 align="center">XODK</h1>
<p align="center"><b>The Xbox Open Development Kit</b> &nbsp;·&nbsp; pronounced <i>“exotic”</i>: /ɪɡˈzɒtɪk/, <b>ig-ZOT-ik</b></p>
<p align="center">
  Fast 3D on the NV2A, hardware audio with DSP effects, every controller, video, the network<br>
  and a modern C17 and C++23 runtime on LLVM 21: one SDK for the original Xbox.
</p>

## Standing on the shoulders of nxdk

XODK owes its start to **[nxdk](https://github.com/XboxDev/nxdk)** and everyone who built it: years of work that made open
development on the original Xbox possible. XODK began as a fork of nxdk, merged with **Ryzee119**'s nxdk-sdl3, nxdk-gles11 and
nxdk-audio and dracc's xgu, and credits their authors throughout. Thank you.

## What's in it

- **One SDK:** C++23, LLVM 21, SDL3, OpenGL, audio, video and networking in one zip.
- **VS Code:** Xbox LAN autodiscovery, and F5 to build, deploy and debug.
- **Remote debugging:** gdb breakpoints, watchpoints and stepping, in titles and the kernel.
- **Debug any title:** attach to running XODK or retail titles.
- **One-click xemu:** a full emulated console with the debugger, no Xbox needed.
- **Virtual Controller:** play any console or xemu over the LAN.
- **Screenshots:** any running title as a PNG over the LAN, in under 2 s.
- **3D:** OpenGL 1.5 with shaders, DXT textures, Z-cull and GPU timers on the NV2A.
- **Audio:** APU voices, 3D HRTF and DSP effects.
- **Video:** MPEG-1/2 up to 720p, full screen or on any texture.
- **Input:** every controller, wheel, stick and memory unit, with hot-plug and rumble.
- **SDL3:** image, ttf, mixer and net.
- **Files:** saves a power cut can't break, INI, JSON and zip.
- **Title helpers:** sound effects, on-screen text and per-pass GPU timing.
- **Network:** sockets, TLS and HTTPS.
- **Disc images:** `make iso` builds a disc image of the title that xemu or an ISO launcher can mount.
- **Performance guide:** real-console timings, plus the GPU traps xemu misses ([`PERFORMANCE.md`](sdk/PERFORMANCE.md), with an
  [effects cookbook](sdk/docs/effects.md)).
- **Built for AI agents:** steering docs ([`CLAUDE.md`](sdk/CLAUDE.md)) to build, run, play and debug performant titles on their own.
- **Free to ship:** MIT licence.

## Debugging

Debugging over the network or serial needs the **[OXOS](https://github.com/kooscode/oxos) BIOS v0.6.0 or later** on the console (or in xemu).

- **VS Code extension:** ships with the SDK; lists consoles and xemu sessions, with Deploy, Screenshot, Virtual Controller,
  Enable Debugger and Power Off on each
- **Attach Debugger:** retail titles built with XDK 4721 onwards over the network (earlier ones over serial)
- **XODK Debug Dash:** the same feel as the XDK's debug dashboard; receives and launches builds
- **gdb:** plain `gdb-multiarch` over the network or serial (`make debug`), so any gdb front end works: CLion, Emacs, scripts
- **Screenshots:** VS Code or `xodk screenshot` (OXOS 0.6.8 or later)
- **Virtual Controller:** VS Code or `xodk pad`, any port, buttons held for chords (a console needs OXOS 0.6.9's remote pad)
- **Logs and status without stopping the title:** `xodk log`, `xodk status` (OXOS 0.6.9)
- **Console set-up from the PC:** `xodk doctor` says what is missing, `xodk console setup` installs the dash, and the
  debugger is turned on through XODK Dash

<table>
<tr>
<th width="50%"><a href="https://github.com/kooscode/oxos">OXOS</a></th>
<th width="50%">XODK Debug Dash</th>
</tr>
<tr>
<td><img src="docs/images/oxos_splash.jpg" alt="OXOS, the open BIOS and kernel with the debugger" width="450"></td>
<td><img src="docs/images/xodk_dash.jpg" alt="XODK Dash: the title folders tree, built on XODK UI" width="450"></td>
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

## Getting started

1. Download `xodk_vX.Y.Z_linux_x86_64.zip` from the [XODK releases](https://github.com/kooscode/xodk/releases) and unzip it. It holds `xodk/` (the SDK), `vscode_extension/` and `hello_world/`.
2. Install the tools (Ubuntu 26.04): `sudo apt install clang-21 lld-21 llvm-21 make python3 binutils gdb-multiarch`
3. Build `hello_world/` with `make`, or write your own `Makefile`:
   ```make
   XODK_TITLE := My Title
   XODK_SOURCES := main.cpp
   include /path/to/xodk/xodk.mk
   ```
4. `make` builds `build/xbox/default.xbe`; `make iso` builds a disc image (`build/My_Title/`).
5. Read [`sdk/README.md`](sdk/README.md) for the API and debugging, [`sdk/PERFORMANCE.md`](sdk/PERFORMANCE.md) for speed.

Each XODK release names the OXOS it was tested with (debugging needs OXOS). They are related, not dependent: titles run on any kernel.

## On a real Xbox

Two titles built on XODK, with full source code to both!

<table>
<tr>
<th width="50%"><a href="https://github.com/kooscode/redbaboon_remastered">RedBaboon Remastered</a></th>
<th width="50%"><a href="https://github.com/kooscode/SecondReality_Remastered">Second Reality Remastered</a></th>
</tr>
<tr>
<td width="50%"><a href="https://github.com/kooscode/redbaboon_remastered"><img src="docs/images/redbaboon_sunset.jpg" alt="RedBaboon Remastered in a sunset dogfight" width="450"></a></td>
<td width="50%"><a href="https://github.com/kooscode/SecondReality_Remastered"><img src="docs/images/second_reality_lens.jpg" alt="Second Reality Remastered: the glass ball over the face, in smoke and embers" width="450"></a></td>
</tr>
<tr>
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
<td align="left" valign="top" width="33%"><b><a href="sdk/samples/system/led/">led</a></b><br><sub>the front panel LED</sub></td>
<td width="33%"><img src="docs/images/spacer.png" alt="" width="300" height="1"></td>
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

Needs Linux x86-64 (or WSL), LLVM 21, GNU make, Python 3, rsync, and a host C/C++ compiler.

```
git clone --recursive <this repository> xodk && cd xodk
make -j16                     # the SDK, in build/sdk/xodk
make samples                  # every sample
make sample_screenshots       # before a release: every sample in xemu on OXOS, photographed (a black screen fails)
make package VERSION=0.1.0    # the SDK zip
```

| Folder | Holds |
|---|---|
| `src/` | the libraries, one folder per area; `src/engines/` has SDL3 and OpenGL |
| `sdk/` | what ships as is: `xodk.mk`, the umbrella headers, the samples, XODK Dash, the SDK's README |
| `package/` | the zip's top level: its README and the `hello_world` title |
| `make/` | the build and the third-party libraries' make fragments |
| `tools/` | host tools: cxbe, shader tools, the `xodk` deploy and debug tool, the VS Code extension |
| `tests/` | host tests and test titles for xemu and consoles |
| `third_party/` | upstream code as pinned submodules |
| `docs/` | the code style and the shader assemblers |

## Licence

MIT; titles may use any licence. Third-party components keep theirs: [`THIRD_PARTY.md`](THIRD_PARTY.md).
