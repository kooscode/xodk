XODK samples
============

Each folder is a complete title. Build one with `make` in its folder (its Makefile includes the SDK's `xodk.mk`), or all of
them with `make samples` at the top of XODK's source tree. The XBE lands in `build/xbox/`; `make iso` makes an ISO.

## Showcase

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="showcase/neon_alley/"><img src="showcase/neon_alley/screenshot.png" alt="neon_alley" width="300" height="225"></a><br><b><a href="showcase/neon_alley/">neon_alley</a></b><br><sub>the tech demo: bump-mapped alley, shadows, reflections, rain</sub></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

## Profiling

Eight titles, each with one performance defect and a run-time switch that fixes it. Each README covers the capture, the diagnosis down to the source line, the fix and the before/after comparison. Guide: [`docs/profiler.md`](../docs/profiler.md).

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="perf_profiler/cpu_hot_function/"><img src="perf_profiler/cpu_hot_function/screenshot.png" alt="cpu_hot_function" width="300" height="225"></a><br><b><a href="perf_profiler/cpu_hot_function/">cpu_hot_function</a></b><br><sub>CPU hot spot: per-vertex libm calls, traced to the source line</sub></td>
<td align="left" valign="top" width="33%"><a href="perf_profiler/draw_calls/"><img src="perf_profiler/draw_calls/screenshot.png" alt="draw_calls" width="300" height="225"></a><br><b><a href="perf_profiler/draw_calls/">draw_calls</a></b><br><sub>draw call overhead: 484 small draws a frame with state sent again for each</sub></td>
<td align="left" valign="top" width="33%"><a href="perf_profiler/gpu_overdraw/"><img src="perf_profiler/gpu_overdraw/screenshot.png" alt="gpu_overdraw" width="300" height="225"></a><br><b><a href="perf_profiler/gpu_overdraw/">gpu_overdraw</a></b><br><sub>fill-rate bound: 38x overdraw from full-screen blended layers</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="perf_profiler/audio_thread/"><img src="perf_profiler/audio_thread/screenshot.png" alt="audio_thread" width="300" height="225"></a><br><b><a href="perf_profiler/audio_thread/">audio_thread</a></b><br><sub>worker-thread load: per-sample libm calls in the audio callback</sub></td>
<td align="left" valign="top" width="33%"><a href="perf_profiler/file_stalls/"><img src="perf_profiler/file_stalls/screenshot.png" alt="file_stalls" width="300" height="225"></a><br><b><a href="perf_profiler/file_stalls/">file_stalls</a></b><br><sub>frame hitches from unbuffered file reads on the main thread</sub></td>
<td align="left" valign="top" width="33%"><a href="perf_profiler/memory/"><img src="perf_profiler/memory/screenshot.png" alt="memory" width="300" height="225"></a><br><b><a href="perf_profiler/memory/">memory</a></b><br><sub>heap leak traced to its call site; uncompressed textures</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="perf_profiler/cache_misses/"><img src="perf_profiler/cache_misses/screenshot.png" alt="cache_misses" width="300" height="225"></a><br><b><a href="perf_profiler/cache_misses/">cache_misses</a></b><br><sub>cache misses: 64-byte padded records against packed arrays, measured with hardware counters</sub></td>
<td align="left" valign="top" width="33%"><a href="perf_profiler/nv2a_pipeline/"><img src="perf_profiler/nv2a_pipeline/screenshot.png" alt="nv2a_pipeline" width="300" height="225"></a><br><b><a href="perf_profiler/nv2a_pipeline/">nv2a_pipeline</a></b><br><sub>dead combiner stages, a long vertex program and anisotropy, isolated by what-if switches</sub></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

## Graphics: OpenGL

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_envmap/"><img src="graphics_opengl/gl_envmap/screenshot.png" alt="gl_envmap" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_envmap/">gl_envmap</a></b><br><sub>cube-map reflections and bloom through FBOs</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_shadow/"><img src="graphics_opengl/gl_shadow/screenshot.png" alt="gl_shadow" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_shadow/">gl_shadow</a></b><br><sub>shadow mapping with depth textures</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_bump/"><img src="graphics_opengl/gl_bump/screenshot.png" alt="gl_bump" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_bump/">gl_bump</a></b><br><sub>dot3 bump mapping with register combiners</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_skinning/"><img src="graphics_opengl/gl_skinning/screenshot.png" alt="gl_skinning" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_skinning/">gl_skinning</a></b><br><sub>matrix-palette skinning in a vertex program</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_particles/"><img src="graphics_opengl/gl_particles/screenshot.png" alt="gl_particles" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_particles/">gl_particles</a></b><br><sub>point-sprite particles</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_lighting/"><img src="graphics_opengl/gl_lighting/screenshot.png" alt="gl_lighting" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_lighting/">gl_lighting</a></b><br><sub>fixed-function lights and fog</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_mesh/"><img src="graphics_opengl/gl_mesh/screenshot.png" alt="gl_mesh" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_mesh/">gl_mesh</a></b><br><sub>the gpu_mesh model in OpenGL: buffer objects, mipmaps</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_triangle/"><img src="graphics_opengl/gl_triangle/screenshot.png" alt="gl_triangle" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_triangle/">gl_triangle</a></b><br><sub>OpenGL 1.5 through SDL</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/video_modes/"><img src="graphics_opengl/video_modes/screenshot.png" alt="video_modes" width="300" height="225"></a><br><b><a href="graphics_opengl/video_modes/">video_modes</a></b><br><sub>480p to 1080i, 32- and 16-bit</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_post_effects/"><img src="graphics_opengl/gl_post_effects/screenshot.png" alt="gl_post_effects" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_post_effects/">gl_post_effects</a></b><br><sub>depth of field and heat haze through FBOs, with each pass's GPU time</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_occlusion_queries/"><img src="graphics_opengl/gl_occlusion_queries/screenshot.png" alt="gl_occlusion_queries" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_occlusion_queries/">gl_occlusion_queries</a></b><br><sub>sun glare and occlusion culling with queries</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_stencil/"><img src="graphics_opengl/gl_stencil/screenshot.png" alt="gl_stencil" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_stencil/">gl_stencil</a></b><br><sub>stencil shadow volumes, a mirror with a clip plane, overdraw</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_frame_pacing/"><img src="graphics_opengl/gl_frame_pacing/screenshot.png" alt="gl_frame_pacing" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_frame_pacing/">gl_frame_pacing</a></b><br><sub>a steady 60 or 30 fps: CPU and GPU times, fences, no stalls</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_fill_rate_lab/"><img src="graphics_opengl/gl_fill_rate_lab/screenshot.png" alt="gl_fill_rate_lab" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_fill_rate_lab/">gl_fill_rate_lab</a></b><br><sub>Z-cull, 16-bit colour, tiles, multisampling: each timed live</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_compressed_textures/"><img src="graphics_opengl/gl_compressed_textures/screenshot.png" alt="gl_compressed_textures" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_compressed_textures/">gl_compressed_textures</a></b><br><sub>DDS textures made at build time, a cube map compressed on the console</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_per_pixel_lighting/"><img src="graphics_opengl/gl_per_pixel_lighting/screenshot.png" alt="gl_per_pixel_lighting" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_per_pixel_lighting/">gl_per_pixel_lighting</a></b><br><sub>per-pixel diffuse and specular: a vertex program and eight combiner stages</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_water/"><img src="graphics_opengl/gl_water/screenshot.png" alt="gl_water" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_water/">gl_water</a></b><br><sub>rippling reflections with a texture shader's offset read</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_glow/"><img src="graphics_opengl/gl_glow/screenshot.png" alt="gl_glow" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_glow/">gl_glow</a></b><br><sub>glow gathered small in BGRA targets, blurred and added once</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="graphics_opengl/gl_transitions/"><img src="graphics_opengl/gl_transitions/screenshot.png" alt="gl_transitions" width="300" height="225"></a><br><b><a href="graphics_opengl/gl_transitions/">gl_transitions</a></b><br><sub>screen transitions: melt, flip, dust to dust, shatter, wipes and more</sub></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

## Graphics: GPU

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="graphics_gpu/gpu_mesh/"><img src="graphics_gpu/gpu_mesh/screenshot.png" alt="gpu_mesh" width="300" height="225"></a><br><b><a href="graphics_gpu/gpu_mesh/">gpu_mesh</a></b><br><sub>a model lit by a vertex program, straight on the push buffer</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_gpu/gpu_bumpenv_ripple/"><img src="graphics_gpu/gpu_bumpenv_ripple/screenshot.png" alt="gpu_bumpenv_ripple" width="300" height="225"></a><br><b><a href="graphics_gpu/gpu_bumpenv_ripple/">gpu_bumpenv_ripple</a></b><br><sub>a ps.1.1 bump-environment ripple</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_gpu/gpu_triangle/"><img src="graphics_gpu/gpu_triangle/screenshot.png" alt="gpu_triangle" width="300" height="225"></a><br><b><a href="graphics_gpu/gpu_triangle/">gpu_triangle</a></b><br><sub>the push buffer API and shader text</sub></td>
</tr>
</table>

## Graphics: SDL

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="graphics_sdl/sdl_game/"><img src="graphics_sdl/sdl_game/screenshot.png" alt="sdl_game" width="300" height="225"></a><br><b><a href="graphics_sdl/sdl_game/">sdl_game</a></b><br><sub>a complete small 2D title on SDL3</sub></td>
<td align="left" valign="top" width="33%"><a href="graphics_sdl/sdl3_shader/"><img src="graphics_sdl/sdl3_shader/screenshot.png" alt="sdl3_shader" width="300" height="225"></a><br><b><a href="graphics_sdl/sdl3_shader/">sdl3_shader</a></b><br><sub>SDL drawing mixed with GPU programs</sub></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

## Media

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="media/video_player/"><img src="media/video_player/screenshot.png" alt="video_player" width="300" height="225"></a><br><b><a href="media/video_player/">video_player</a></b><br><sub>MPEG-1/2 video with sound, seeking</sub></td>
<td align="left" valign="top" width="33%"><a href="media/video_on_mesh/"><img src="media/video_on_mesh/screenshot.png" alt="video_on_mesh" width="300" height="225"></a><br><b><a href="media/video_on_mesh/">video_on_mesh</a></b><br><sub>a looping clip as the texture of 3D objects</sub></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

## Audio

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="audio/audio_effects/"><img src="audio/audio_effects/screenshot.png" alt="audio_effects" width="300" height="225"></a><br><b><a href="audio/audio_effects/">audio_effects</a></b><br><sub>I3DL2 reverb and DSP effects</sub></td>
<td align="left" valign="top" width="33%"><a href="audio/audio_spatial/"><img src="audio/audio_spatial/screenshot.png" alt="audio_spatial" width="300" height="225"></a><br><b><a href="audio/audio_spatial/">audio_spatial</a></b><br><sub>3D sound through the APU's HRTF</sub></td>
<td align="left" valign="top" width="33%"><a href="audio/audio_midi/"><img src="audio/audio_midi/screenshot.png" alt="audio_midi" width="300" height="225"></a><br><b><a href="audio/audio_midi/">audio_midi</a></b><br><sub>MIDI with a SoundFont via SDL_mixer</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="audio/audio_stream/"><img src="audio/audio_stream/screenshot.png" alt="audio_stream" width="300" height="225"></a><br><b><a href="audio/audio_stream/">audio_stream</a></b><br><sub>an ADPCM stream on an APU voice</sub></td>
<td align="left" valign="top" width="33%"><a href="audio/audio_synth/"><img src="audio/audio_synth/screenshot.png" alt="audio_synth" width="300" height="225"></a><br><b><a href="audio/audio_synth/">audio_synth</a></b><br><sub>a polyphonic synth on hardware voices and their envelopes</sub></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

## User interface

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="ui/ui_gallery/"><img src="ui/ui_gallery/screenshot.png" alt="ui_gallery" width="300" height="225"></a><br><b><a href="ui/ui_gallery/">ui_gallery</a></b><br><sub>XODK's widgets: tabs, panels, buttons, tree, dialogs</sub></td>
<td align="left" valign="top" width="33%"><a href="ui/ui_menu/"><img src="ui/ui_menu/screenshot.png" alt="ui_menu" width="300" height="225"></a><br><b><a href="ui/ui_menu/">ui_menu</a></b><br><sub>a title's start screen with menu buttons</sub></td>
<td align="left" valign="top" width="33%"><a href="ui/ui_settings/"><img src="ui/ui_settings/screenshot.png" alt="ui_settings" width="300" height="225"></a><br><b><a href="ui/ui_settings/">ui_settings</a></b><br><sub>an options screen: tabs, choices, volume bars</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="ui/ui_saves/"><img src="ui/ui_saves/screenshot.png" alt="ui_saves" width="300" height="225"></a><br><b><a href="ui/ui_saves/">ui_saves</a></b><br><sub>a save manager: rename, copy, delete</sub></td>
<td align="left" valign="top" width="33%"><a href="ui/ui_text_editor/"><img src="ui/ui_text_editor/screenshot.png" alt="ui_text_editor" width="300" height="225"></a><br><b><a href="ui/ui_text_editor/">ui_text_editor</a></b><br><sub>a text editor on example files</sub></td>
<td align="left" valign="top" width="33%"><a href="ui/ui_file_browser/"><img src="ui/ui_file_browser/screenshot.png" alt="ui_file_browser" width="300" height="225"></a><br><b><a href="ui/ui_file_browser/">ui_file_browser</a></b><br><sub>the drives as a tree; launching a title</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="ui/ui_network/"><img src="ui/ui_network/screenshot.png" alt="ui_network" width="300" height="225"></a><br><b><a href="ui/ui_network/">ui_network</a></b><br><sub>network settings typed on the on-screen keyboard</sub></td>
<td align="left" valign="top" width="33%"><a href="ui/ui_fonts/"><img src="ui/ui_fonts/screenshot.png" alt="ui_fonts" width="300" height="225"></a><br><b><a href="ui/ui_fonts/">ui_fonts</a></b><br><sub>a TrueType font loaded into every widget</sub></td>
<td align="left" valign="top" width="33%"><a href="ui/ui_stress/"><img src="ui/ui_stress/screenshot.png" alt="ui_stress" width="300" height="225"></a><br><b><a href="ui/ui_stress/">ui_stress</a></b><br><sub>long labels, extreme values, narrow panels, many tabs</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="ui/ui_skin/"><img src="ui/ui_skin/screenshot.png" alt="ui_skin" width="300" height="225"></a><br><b><a href="ui/ui_skin/">ui_skin</a></b><br><sub>the widgets in a title's own look: steel plates, embers, its own lettering</sub></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

## Input

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="input/gamepad/"><img src="input/gamepad/screenshot.png" alt="gamepad" width="300" height="225"></a><br><b><a href="input/gamepad/">gamepad</a></b><br><sub>every controller, pressures, rumble</sub></td>
<td align="left" valign="top" width="33%"><a href="input/text_input/"><img src="input/text_input/screenshot.png" alt="text_input" width="300" height="225"></a><br><b><a href="input/text_input/">text_input</a></b><br><sub>the on-screen keyboard</sub></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

## Network

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="network/lan/"><img src="network/lan/screenshot.png" alt="lan" width="300" height="225"></a><br><b><a href="network/lan/">lan</a></b><br><sub>consoles finding each other on the LAN</sub></td>
<td align="left" valign="top" width="33%"><a href="network/https_client/"><img src="network/https_client/screenshot.png" alt="https_client" width="300" height="225"></a><br><b><a href="network/https_client/">https_client</a></b><br><sub>HTTPS with TLS 1.3</sub></td>
<td align="left" valign="top" width="33%"><a href="network/http_server/"><img src="network/http_server/screenshot.png" alt="http_server" width="300" height="225"></a><br><b><a href="network/http_server/">http_server</a></b><br><sub>a web server on the console</sub></td>
</tr>
</table>

## Xbox Live

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="live/live_sign_in/"><img src="live/live_sign_in/screenshot.png" alt="live_sign_in" width="300" height="225"></a><br><b><a href="live/live_sign_in/">live_sign_in</a></b><br><sub>signing a stored user in to Xbox Live</sub></td>
<td align="left" valign="top" width="33%"><a href="live/live_session/"><img src="live/live_session/screenshot.png" alt="live_session" width="300" height="225"></a><br><b><a href="live/live_session/">live_session</a></b><br><sub>hosting a session, and searching, joining and sockets between two consoles</sub></td>
<td align="left" valign="top" width="33%"><a href="live/live_friends/"><img src="live/live_friends/screenshot.png" alt="live_friends" width="300" height="225"></a><br><b><a href="live/live_friends/">live_friends</a></b><br><sub>a friends list with states, requests and invitations, and a leaderboard</sub></td>
</tr>
</table>

## System

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="system/console_info/"><img src="system/console_info/screenshot.png" alt="console_info" width="300" height="225"></a><br><b><a href="system/console_info/">console_info</a></b><br><sub>what the console reports</sub></td>
<td align="left" valign="top" width="33%"><a href="system/saves/"><img src="system/saves/screenshot.png" alt="saves" width="300" height="225"></a><br><b><a href="system/saves/">saves</a></b><br><sub>saves the dashboard lists by name</sub></td>
<td align="left" valign="top" width="33%"><a href="system/threads/"><img src="system/threads/screenshot.png" alt="threads" width="300" height="225"></a><br><b><a href="system/threads/">threads</a></b><br><sub>loading on a worker thread</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="system/files/"><img src="system/files/screenshot.png" alt="files" width="300" height="225"></a><br><b><a href="system/files/">files</a></b><br><sub>drives and files with stdio</sub></td>
<td align="left" valign="top" width="33%"><a href="system/gamma/"><img src="system/gamma/screenshot.png" alt="gamma" width="300" height="225"></a><br><b><a href="system/gamma/">gamma</a></b><br><sub>gamma ramps and fades</sub></td>
<td align="left" valign="top" width="33%"><a href="system/usb/"><img src="system/usb/screenshot.png" alt="usb" width="300" height="225"></a><br><b><a href="system/usb/">usb</a></b><br><sub>USB devices coming and going</sub></td>
</tr>
<tr>
<td align="left" valign="top" width="33%"><a href="system/memory_units/"><img src="system/memory_units/screenshot.png" alt="memory_units" width="300" height="225"></a><br><b><a href="system/memory_units/">memory_units</a></b><br><sub>memory units and their files</sub></td>
<td align="left" valign="top" width="33%"><b><a href="system/led/">led</a></b><br><sub>the front panel LED</sub></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

## Basics

<table>
<tr>
<td align="left" valign="top" width="33%"><a href="basics/hello/"><img src="basics/hello/screenshot.png" alt="hello" width="300" height="225"></a><br><b><a href="basics/hello/">hello</a></b><br><sub>the smallest title</sub></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
<td width="33%"><img src="../docs/images/spacer.png" alt="" width="300" height="1"></td>
</tr>
</table>

`system/led` (the front panel LED) has no screenshot. Each sample's README says what it shows and its controls;
`THIRD_PARTY.md` (beside the SDK's README) lists the licences of the fonts, music and other data they use.
