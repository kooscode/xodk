# Building a title that looks great and runs well

What to build with, how to make it look its best, and how to draw that look the cheap way. `../AGENTS.md` has the
order of work (the best picture first, then measure, then trade with the person); the measured rules are in
[`PERFORMANCE.md`](../PERFORMANCE.md), the effects in [`docs/effects.md`](../docs/effects.md), menus in `ui.md`.
Names in backticks are relative to `xodk/`.

## Pick the layer

- 2D title: SDL3's renderer (`SDL_CreateRenderer`), on the NV2A ([`docs/sdl3.md`](../docs/sdl3.md)), for menus and simple
  sprites. A 2D title that should look rich (glow, light, distortion, particles, parallax) draws with OpenGL in an
  orthographic projection instead: sprites as textured quads in buffer objects, and every effect below is open to it.
- 3D title: **OpenGL 1.5 through SDL** (`SDL_GL_CreateContext`) with the NV2A's extensions ([`docs/opengl.md`](../docs/opengl.md)).
- Menus, tools, dashboards and 2D titles made of menus: XODK's widgets (`xodk::ui`: panels, tabs, buttons, lists, trees,
  dialogs, in a theme) on the canvas (`xodk::graphics::canvas`), with gamepad button events (`xodk::input::gamepad`); no
  SDL or OpenGL ([`docs/ui.md`](../docs/ui.md), `samples/ui/ui_gallery`). A 3D title opens the same widgets over its
  OpenGL frame (`ui::OpenOverlay`) for its menus and HUD.
- Ports of OpenGL ES 1.1 code: `GLES/gl.h`. Expert work straight on the push buffer: `xodk::graphics::gpu`.

## Making it look great

The look is part of the work from the first frame, not a polish pass at the end. Build the best picture the idea
allows, with every effect the person asks for, and accept a lower frame rate while you do: the frame is made to fit
afterwards (`optimize.md`), and every cut is the person's choice.

1. **Decide the look** with the person before the code: the mood, the light (time of day, the key light, its colour),
   what shines, what reflects, what moves. Then give every surface and object a look from
   [`docs/effects.md`](../docs/effects.md) (its first table maps looks to features, samples and costs).
2. **Build on the default stack**, copying the samples' code (`gl_per_pixel_lighting`, `gl_shadow`, `gl_water`,
   `gl_glow`, `showcase/neon_alley`), not on fixed-function lighting with plans to upgrade.
3. **Measure each pass** on a console (`gl::BeginPass`) and spend the frame: GPU time left under about 13 ms at 60 fps
   (or 28 ms at 30) goes into more looks. Over it, keep building the look; cutting waits until the look and the
   play are done, when the cookbook's "Quality tiers" list and the measured costs become options for the person.
4. **Look at it** with `bin/xodk screenshot` after each change, and judge it against this list:
   - light with contrast: per-pixel diffuse and specular, a clear key light, shadows that ground things (not blobs);
   - depth: fog or mist, darker and bluer with distance; reflections where surfaces are wet, polished or water;
   - glow and mood: emissive parts and lights bloom; colour grading in the scene's light colours and a vignette by a
     multiplying pass over the screen's edge (an additive bloom cannot darken or tint);
   - life: water, mist, flames, foliage and lights move; particles where things happen;
   - detail: mipmapped, normal-mapped textures, no stretched or blurry surface in view, no banding (the NV2A dithers
     16-bit colour; xemu does not);
   - edges: rim light on characters, Fresnel on water;
   - the title's own font and HUD art, not the debug text.
5. **Show the person** the screenshots, naming the NV2A features behind each look, and ask what to push further.
6. **When it is time to trade**, recommend what to keep from what the title is about: a racing title may need fog
   least, and particles, reflections, bump mapping and specular lighting most. Give each option its measured gain on
   a console and a screenshot of both versions (`optimize.md`, "Putting a trade-off to the person").

## A 3D title's default look

Start here, at 720p in 32-bit colour, and add to it. What each part cost in one title on a console at 60 fps
([`docs/effects.md`](../docs/effects.md), "A default effects stack at 720p"):
- surfaces lit per pixel, bump-mapped, with specular (eight combiner stages): about 5 ms for a screen of them;
- a shadow map from the key light, 256 x 256: about 0.8 ms;
- bloom from small targets, added once: about 2 ms;
- water with a planar reflection rippled by an offset read: about 0.5 ms with a cheaply lit reflection and culled chunks;
- mist (two scrolling noise textures multiplied in the combiners): about 1 ms;
- rim light and specular on characters in the combiners: about 0.3 ms.

With the SDK's untimed 1 to 2 ms that is 11 to 13 ms (about 14 in busy scenes), still 60 fps. When a richer look
runs over, the cookbook lists what to offer the person first. Art without normal maps gets them made from its
pictures (`docs/effects.md`), not left flat.

## Set up the context

SDL GL attributes before the window ([`docs/opengl.md`](../docs/opengl.md), "Context attributes"). Where a line trades
picture for time, it is the person's choice: start from the better picture and measure.

- Colour: start in 32-bit (`SDL_GL_RED_SIZE`/`GREEN`/`BLUE` at 8 in a 32-bit video mode). At most 5/6/5 gives 16-bit
  colour: half the bandwidth and framebuffer memory, dithered by the GPU, without destination alpha. It is the first trade to offer when fill bounds
  the frame (`neon_alley`: 21.3 to 17.0 ms a frame), and at 1080i it is what leaves memory for reflections and
  full-size shadow maps.
- Depth: 24 with 8 of stencil for Z24S8, which keeps Z-cull for equal depths; depth 16 with no stencil gives Z16.
- Triple buffering is the default: a frame that misses 16.7 ms at interval 1 shows a rate that follows the frame time
  (38 to 57 fps in one fight). Double buffering saves a colour buffer but locks such frames to 30. Interval 2 gives a
  steady 30; which suits the title is the person's call (PERFORMANCE.md section 3).
- A scene drawn into a render target for post effects: a target in the title's colour depth (`GL_RGB5` in a 16-bit
  title) with a `GL_DEPTH24_STENCIL8` renderbuffer, no depth buffer on the window (`SDL_GL_DEPTH_SIZE` 0), and the
  effects (bloom, vignette) added in the one pass that copies it to the screen (PERFORMANCE.md sections 2 and 4).
- Anisotropic filtering, often inherited from a PC port's defaults, is the costliest texture setting: 4x on four units
  took one world pass at 720p from 8-9 to 13-16 ms. Turn it on for the surfaces that show it (a floor or road seen at a
  low angle), not on every unit by default.
- Multisampling multiplies framebuffers and fill: 2x at 720p draws 2560 x 720, about three times a pass's cost (a world
  pass went from 3.3 to 9 ms); 4x fits only at 480p. The same time often buys more look as combiner effects: show the
  person both.
- 720p costs 3.5 MB per 32-bit colour buffer, 1080i 7.9 MB: 720p is the default to start from, 1080i an option.

## The NV2A's own features beat extra passes

`PERFORMANCE.md` section 4 has the measurements.

- Register combiners (eight general stages and the final combiner; `NV_register_combiners`, `NV_register_combiners2`):
  per-pixel lighting, bump, specular, fog in **one pass**.
- Texture shaders (`NV_texture_shader`, `NV_texture_shader2`): dependent reads for water, heat haze, reflections.
- Vertex programs (`ARB_vertex_program`): skinning, tangent-space lights, waves; free CPU time. `glClipPlane` clips an
  ARB program's draws (mirrors, water) only when the program applies the projection last (`state.matrix.mvp`, or
  projection times model-view): XODK works the plane out from the program's clip-space position. NV programs and
  `ARB_position_invariant` ones are not clipped (the debug output says so): clip those by alpha test
  ([`docs/effects.md`](../docs/effects.md), "Planar floor reflection").
- Shadow maps (`ARB_shadow`) with `glPolygonOffset`; occlusion queries for flares and culling (read last frame's answer);
  framebuffer objects for post effects, **drawn into small targets** and added once. Without multisampling, draw the
  scene into the window and sample it with `gl::UseBackBufferAsTexture` (`docs/opengl.md`): no scene target of the
  window's size, and 2.24 against 3.82 ms for a bright pass and the pass onto the window at 720p on a 1.6.

## Keeping it fast while it looks great

These change how a look is drawn, not the look (`PERFORMANCE.md` has the numbers).

- The NV2A's features are the cheap way to a look: one eight-stage combiner pass beats several blended passes, a texture
  shader's offset read beats a CPU-made texture, a vertex program beats CPU animation.
- Fill is the usual limit at 720p: Z-cull (24-bit depth, opaque front to back), effects drawn into small targets and
  added once, blended full-screen layers merged. 16-bit colour is the first trade to offer after those.
- Vertices are the next: a pass that draws geometry again (reflections, shadows, see-through walls) pays its vertex program
  again, so cull it to what the pass needs and light it with a short program.
- The CPU feeds it all: buffer objects, few draws sorted by state, 4-byte or float attributes, no read-backs.

## Textures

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
- **One base format across the title's textures where the art allows:** RGB and RGBA textures (opaque DXT1 against
  DXT5) make every combiner set-up twice. Opaque DXT1 uploaded as `GL_COMPRESSED_RGBA_S3TC_DXT1_EXT` took the Quake3 port
  from 38.9 to 41.7 fps (PERFORMANCE.md section 7, with the `GL_REPLACE` caveat).
- **Power-of-two sides** (swizzled, mipmapped, fastest). Other sizes are linear, unmipmapped and clamped.
- Grey pictures as `GL_LUMINANCE`/`GL_LUMINANCE_ALPHA`, not RGBA. Render targets made as `GL_BGRA`.
- Big surfaces (floors, terrain): split into a grid of tiles with small texture coordinates, not one huge quad repeating
  its texture hundreds of times.

## Text on screen

For scores, menus and a debug HUD: `<xodk/graphics/gl/text.hpp>`, `gl::CreateTextFont` once, then
`gl::PrintString(font, x, y, style, "%d", score)`: one draw a string, the title's GL state kept (`.scale = 3` reads well at
720p). It is for debug HUDs and text in the scene (`.outlineColor` adds an outline in the same draw); menus, options and
button hints over the scene are XODK UI's widgets (`ui::OpenOverlay`), and a title with a look of its own draws its own
font.

## Draws

`PERFORMANCE.md` sections 5 to 7 have the measurements. A draw costs about 7 to 30 microseconds of CPU, mostly for what changed
since the last, so the number of draws and state changes matters more than the number of vertices:
- Group draws by kind (set a kind's state up once, send only what differs), few combiner setups, never interleaved batch by batch; draw all dynamic lights'
  passes after the scene, each only over the surfaces it reaches and scissored to its sphere on screen.
- What the GL makes cheap (PERFORMANCE.md section 5): state set again to the value it holds (a matrix, viewport,
  enable, combiner input) sends nothing; a few register combiner wirings and texture environments taken in turn are
  kept and replayed, so set a shader's wiring once and change only its constant colours per draw; a model's
  program-lit stage and its fixed-function stages on the same matrix send the matrices once. Draws' blocks start the
  GPU in batches.
- The Quake3 port went from 34.9 to 40.4 fps on a 1.6 (draws a frame about 230 to 186, the worst frame 248 to 112 ms)
  by putting effect surfaces of one shader from several entities in one batch, folding glows into the bump pass,
  merging 4-stage shaders into one combiner pass, drawing per-batch world lights in the shared light pass, and storing
  its archives' models, skins, shader scripts and maps uncompressed.
- Merge passes into the combiners (a detail texture as a fourth unit, bloom added in the final copy) instead of
  blending more passes; fewer stages cost less fill.
- Check what splits a batch: light maps packed onto one page (about half the Quake3 port's world draws), small 2D
  pictures such as digits in one atlas, and no batch key that does not change the draw.
- A window drawn into directly is faster than a framebuffer object's colour texture of the same size, which is not
  tiled: draw the scene into the window and sample it with `gl::UseBackBufferAsTexture` (a rectangle texture: texel
  coordinates, row 0 at the top, `GL_TEXTURE_RECTANGLE_ARB` enabled on each unit that samples it).
- `glProgramEnvParameter4fARB` constants are shared by every program of a target: give each program its own range.
- In a large title the CPU waits on memory: SSE rewrites of arithmetic and CPU culling of small polygons measured no
  gain in the Quake3 port (PERFORMANCE.md section 8). Cut calls, copies and per-frame string building first.
- Buffer objects or display lists for anything that does not change every frame; 16-bit indices with
  `glDrawRangeElements`; vertex attributes as floats or 4-byte groups (3-byte colours are converted on the CPU every
  draw).
- Models animated each frame: key frames in buffer objects blended in a vertex program; if the CPU writes their
  vertices, write them straight into a `GL_STREAM_DRAW` buffer with `glMapBufferRange` (unsynchronized, appending; the
  buffer invalidated when it wraps) and draw every pass from it: 158 to 107 µs per draw for a 1 089-vertex model on a 1.4
  (PERFORMANCE.md section 5). This pays only when the vertices are built in the mapping itself: a renderer that builds
  them in its own arrays and reads them back gains nothing (the Quake3 port measured it neutral). Per-vertex lighting, specular and texture coordinates belong
  in vertex programs, not on the CPU.
- Merge static geometry; cull in chunks of about 1 000 triangles (tile and voxel worlds: index runs by small regions,
  `docs/effects.md`); bake static lighting. If the CPU waits for the push buffer with many triangles,
  `gpu::SetPushBufferSize(2 * 1024 * 1024)` before the window.

## The hardware's rules

The NV2A's rules (`PERFORMANCE.md` section 9) are obeyed by XODK's OpenGL and SDL renderer; a title that writes push
buffer methods itself must obey them all. The ones an OpenGL title still meets: enable the depth test explicitly, texture
coordinates drift slightly down tall screen-aligned copies, the fixed-function specular power is not `pow`, and vertex
indices stay below 65 536 per draw.

## Memory

- Budget it like a console title: the display mode, then textures, then everything else (PERFORMANCE.md section 11 has a
  720p table and what a whole 3D title at 720p fitted). Print `GetAvailableMemoryBytes()` at start, after loading, and
  in the per-second log.
- Make GPU objects at load: one made when the GPU heap is full adds a 1 MB region. Read big files straight into the
  memory they end in.
- Depth buffer only if something draws with depth; double buffering saves a colour buffer when frames fit easily.
- Each thread costs its stack while it lives; join or reuse workers.
- Free parsed documents (JSON, XML) once read; stream big files instead of loading them whole.
- Title size: `<iostream>` costs 250 KB, `std::format` 430 KB, `SDL_Init` of everything about 950 KB
  ([`docs/porting.md`](../docs/porting.md), "Title size"). `snprintf` costs nothing extra.

## CPU and threads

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

## Sound, input, video, saves, network

| Need | Use | Read |
|---|---|---|
| sound effects, music | SDL_mixer on SDL audio, or APU voices directly (`xodk::audio::apu`: hardware mixing, pitch, envelopes, HRTF 3D); one-shot effects on a voice pool (`<xodk/audio/voice_pool.hpp>`: `CreateVoicePool`, `PlaySound`; voice stealing without a stall; per-voice gain and pan through `PoolSound` handles at 1.8 µs per call; playback rate limited to under 192 kHz, check `SetPitch`'s result and clamp Doppler; PERFORMANCE.md section 10), loops restarted with `RestartVoice`; a ported engine's software mixer is replaced by one pool voice per channel; balance them (gain staging in `docs/audio.md`) and keep the mix's peaks under about 60% of full scale: a console's analogue output distorts above it, heard as crackle on loud effects (leave `SetOutputGain` at 0 dB unless the mix is quiet) | [`docs/audio.md`](../docs/audio.md), `samples/audio/` |
| reverb and effects | the DSP (`xodk::audio::apu`, `<xodk/audio/effects.hpp>`): I3DL2 reverb, chains; costs in PERFORMANCE.md section 10 | [`docs/audio.md`](../docs/audio.md) |
| controllers | SDL3 gamepads (rumble, hot-plug), `xodk::input::gamepad` for button presses and releases without SDL (menus, tools), or `xodk::input::xid` for every Xbox input device | `samples/input/`, [`docs/ui.md`](../docs/ui.md) |
| menus, options, dialogs, text entry, tool screens | `xodk::ui` on the canvas, in a theme the title sets (`ui::SetTheme`); text boxes typed on its on-screen keyboard (SDL's layouts) | [`docs/ui.md`](../docs/ui.md), `samples/ui/ui_gallery` |
| text entry | SDL's text input shows XODK's on-screen keyboard; without SDL, `ui::TextBoxState` typed with `ui::OpenKeyboard` and `ui::PressKeyboard` (the same layouts) | [`docs/sdl3.md`](../docs/sdl3.md), [`docs/ui.md`](../docs/ui.md) |
| video | `xodk::media::video`: full screen with sound, or frame by frame into a texture | [`docs/media.md`](../docs/media.md) |
| a menu that starts tools and gets them back | `title::LaunchTitleAndReturn` in the menu, `title::ReturnToCaller` at the tool's end (the dashboard when nothing called it) | [`docs/system.md`](../docs/system.md) |
| saves | `xodk::console::saves` (dashboard-listed saves) with `xodk::runtime::files::safe_save` (power-cut safe) | [`docs/system.md`](../docs/system.md), [`docs/files.md`](../docs/files.md) |
| memory units | `xodk::console::memory_units`: `ListMemoryUnits` every frame (it never waits), then `ListDirectory` and `ReadFile` on the unit the player picks (they wait for it); files are read, only raw sectors are written | [`docs/system.md`](../docs/system.md), `samples/system/memory_units` |
| settings files | `xodk::runtime::files::ini` and `json` | [`docs/files.md`](../docs/files.md) |
| a transition from one screen to the next, or from the title that started this one | `<xodk/graphics/gl/transitions.hpp>`: `gl::CreateTransition` once, the scenes drawn between `gl::BeginOldScreen`/`BeginNewScreen` and `EndScreen` (or `SetPreviousTitleScreen` after `video::TakePreviousTitleFrame` before the mode is set), `gl::DrawTransition` | [`docs/opengl.md`](../docs/opengl.md), [`docs/system.md`](../docs/system.md) |
| network | POSIX or Winsock sockets, `xodk::network`, TLS and HTTPS | [`docs/networking.md`](../docs/networking.md) |
| Xbox Live sign-in | `xodk::live`: `StartSignIn` with the stored users by controller port (`GetStoredUsers` lists the one that signed in last first), `live::Update` once a frame, the state, users, NAT type and events from it; a user with `needsAccountManagement` is signed in, and the title points the player at the dashboard's account management | [`docs/live.md`](../docs/live.md), `samples/live/live_sign_in` |
| Xbox Live sessions | `<xodk/live/sessions.hpp>`: the host calls `StartCreateSession`, `RegisterSessionKey`, `StartListening` and binds a socket; a joining console calls `StartSearch`, `StartQualityLookup`, `RegisterSessionKey` and `GetSecureAddress`, then uses UDP (1 304 bytes a datagram) or TCP sockets to the `0.x.y.z` address. Each request ends with an event; `CONSOLE_CONNECTED` and `CONSOLE_LOST` follow the other consoles; what the title sends beyond `GetConnectionInfo().upstreamLimitBitsPerSecond` is dropped while the send still succeeds, so pace it; after a new sign-in wait for `HOSTED_SESSION_ADVERTISED` | [`docs/live.md`](../docs/live.md), `samples/live/live_session` |
| Xbox Live friends | `<xodk/live/friends.hpp>`: `WatchFriends(port)` once signed in, `GetFriends` on `FRIENDS_CHANGED`; `RequestFriend` (by ID) or `AnswerFriendRequest`, `RemoveFriend`, `MuteUser`, one change at a time for each user, each ended by `FRIENDS_REQUEST_DONE`; `RequestFriendByGamertag` (needs the list watched) runs beside them, one at a time, and ends within 60 s with `GAMERTAG_REQUEST_DONE` and `GetGamertagRequestResult`; `SetUserState` with the session, then `InviteFriends`; the invited user reads the friend's `session` before `AnswerInvite`, then `StartFindSession`; `TakeAcceptedInvite` once at start-up for an invitation accepted in another title; the lists are files on the hard disk, written by the next `live::Update` | [`docs/live.md`](../docs/live.md), `samples/live/live_friends` |
| Xbox Live leaderboards | `<xodk/live/statistics.hpp>`, with `SignInOptions::statistics`: `StartWriteStatistics` (the rating is the value numbered `STATISTIC_RATING`), `StartReadStatistics` and `StartReadLeaderboard` into a buffer of the title's (`GetStatisticsReplyBytes`, `GetLeaderboardReplyBytes`), read in place with `GetReadStatistic`, `GetLeaderboardRow` and `GetLeaderboardStatistic`; one request at a time, each ended by `STATISTICS_DONE` | [`docs/live.md`](../docs/live.md), `samples/live/live_friends` |

## Porting existing code

- `bin/xodk-cc`, `xodk-c++`, `xodk-link`, `xodk-ar` build a library's own Makefile or configure script with the SDK's flags;
  link it with `XODK_LIBRARIES_EXTRA`.
- `_WIN32` is defined (with `_XBOX` and `XODK`), the MSVC CRT headers (`<io.h>`, `<direct.h>`, ...) and POSIX headers are
  there, `<windows.h>` is not: guard Windows-only code with `&& !defined(XODK)` and use SDL or `xodk.hpp` instead.
- Use the bundled libraries, not the port's own copies. Paths are `D:\...` or relative; `/` works as a separator.
- Engines reading from zip archives: a seek inside a compressed entry inflates it from the start, and SDL_mixer's
  Vorbis decoder seeks to a track's end when opening it (9.3 s at each music loop in one port): make seeks lazy and keep
  a music file's tail in memory ([`docs/porting.md`](../docs/porting.md), "Files inside archives").
- A port's defaults are PC defaults: list them and question each (anisotropy, overbright, fast paths turned off
  upstream), and count which paths the shipped data takes before optimising one ([`docs/porting.md`](../docs/porting.md),
  "Porting an engine's renderer"). Look for the engine's own slow paths (indices narrowed every draw, immediate-mode
  skies) before blaming the SDK.
- Code written for the original XDK maps onto familiar shapes: Direct3D-style work goes to OpenGL with the NV2A's
  extensions, DirectSound-style voices to `xodk::audio::apu`, XInput-style pads to SDL gamepads or `xodk::input::xid`.
  Existing DDS art loads as it is.

## Samples to start from

Each sample in [`samples/`](../samples/README.md) is a complete title with a README; copy the one closest to the idea.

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
| profiler walk-throughs: CPU hot spots, draw call overhead, overdraw, NV2A pipeline cost, worker threads, file I/O hitches, leaks, cache misses with hardware counters | `perf_profiler/cpu_hot_function`, `draw_calls`, `gpu_overdraw`, `nv2a_pipeline`, `audio_thread`, `file_stalls`, `memory`, `cache_misses` |
| video on a mesh | `media/video_on_mesh` |
| 3D sound, effects, music | `audio/audio_spatial`, `audio_effects`, `audio_midi` |
| loading on a thread, saves, files, memory units | `system/threads`, `system/saves`, `system/files`, `system/memory_units` |
| controllers, text input | `input/gamepad`, `input/text_input` |
| every widget on one screen (no SDL or OpenGL) | `ui/ui_gallery` |
| widgets under long labels, extreme values and narrow panels, with the debug overlay | `ui/ui_stress` |
| a start menu, an options screen, a save manager | `ui/ui_menu`, `ui/ui_settings`, `ui/ui_saves` |
| a file browser that launches titles, a text editor | `ui/ui_file_browser`, `ui/ui_text_editor` |
| typing addresses, URLs, numbers and logins; a TrueType font in every widget | `ui/ui_network`, `ui/ui_fonts` |
| menus in the title's own look: its own surfaces, a bitmap font, animated fills | `ui/ui_skin` |
| networking | `network/https_client`, `http_server`, `lan` |
| signing in to Xbox Live | `live/live_sign_in` |
| hosting or joining an Xbox Live session, sockets between consoles | `live/live_session` |
| a friends list with states, requests and invitations; a leaderboard | `live/live_friends` |

## Licences

XODK's code is MIT, so a title may use any licence, closed included. Bundled components keep their own licences
(`THIRD_PARTY.md`); ship their notices (`LICENSES/third_party/`) with a released title. Use only code and
assets the user may use.
