# OpenGL on the console

OpenGL 1.5 (compatibility profile), through `SDL_GL_CreateContext` or `xodk::graphics::gl::CreateContext`. OpenGL ES 1.1 runs
on the same core. `src/engines/opengl/README.md` in XODK's source has the full list of what is there.
[`PERFORMANCE.md`](../PERFORMANCE.md) says how to make it fast.

## What is there

- **Core:** draws clipped to the viewport (split screen needs no scissor), clears inside the scissor box and through the
  masks, matrix stacks, immediate mode, client arrays, buffer objects (with ARB_map_buffer_range), display lists, every primitive mode and array type,
  depth and two-sided stencil tests, culling, blending, the alpha test, logic operations, `glReadPixels`, `glGet*`,
  `glGetError`.
- **Fixed function:** lighting, fog, texture coordinate generation, clip planes, points, lines, polygon modes. Clip
  planes clip ARB vertex programs' draws too: XODK adds the distances to the planes to the program, from its clip-space
  position, so the program must put the projection last (`state.matrix.mvp`); NV programs and `ARB_position_invariant`
  ones are not clipped (said once on the debug output).
- **Point sprites** (ARB_point_sprite, ARB_point_parameters): `GL_COORD_REPLACE` works on texture units 0 and 3 only;
  points are at most 63 pixels.
- **Textures:** 1D, 2D, 3D, cube maps and rectangles in every NV2A format (DXT1/3/5, palettes, non-power-of-two sides),
  mipmaps and their generation, sub-images, copies from the colour buffer, four units with GL_COMBINE.
- **The NV2A's pipeline:** ARB_vertex_program, NV_vertex_program, NV_register_combiners(2) (eight general combiners with
  per-stage constants, and the final combiner), NV_texture_shader(2).
- **Render to texture and more:** framebuffer objects, the window's back buffer as a texture, depth textures and shadow
  maps (ARB_shadow), multisampling, occlusion queries, timer queries (EXT_timer_query, ARB_timer_query), NV_fence, `GL_OUT_OF_MEMORY`.
- A capability XODK does not apply is recorded by `glEnable` and named once on the debug output.
- **Errors say where:** a command that fails does nothing and records its error for `glGetError`, and the first error
  from each place goes on the debug output: `OpenGL: GL_INVALID_VALUE in glSecondaryColorPointer (line 203); the
  command did nothing`. Read `xodk log` when something is not drawn.

## Context attributes

Set with `SDL_GL_SetAttribute` before `SDL_CreateWindow` (`gl::ContextAttributes` without SDL).

| Attribute | Gives |
|---|---|
| `SDL_GL_RED_SIZE`, `GREEN`, `BLUE` at most 5, 6, 5 | R5G6B5 colour (no alpha); a 32-bit video mode becomes the 16-bit one of its size (the GPU scans its colour buffers out) |
| otherwise | colour follows the video mode: A8R8G8B8 at 32 bits, R5G6B5 at 16. A mode an earlier context made 16-bit becomes 32-bit again, for a window of any size and after SDL's video subsystem was restarted (`tests/gl_window_depth`); one the title set stays, with a line on the debug output |
| `SDL_GL_DEPTH_SIZE` at most 16, `SDL_GL_STENCIL_SIZE` 0 (SDL's defaults) | Z16 |
| more depth, or any stencil | Z24S8 |
| depth 0 and stencil 0 | no depth buffer |
| `SDL_GL_DOUBLEBUFFER` 1 (default) | triple buffering; double with the hint `SDL_HINT_VIDEO_DOUBLE_BUFFER` "1" |
| `SDL_GL_DOUBLEBUFFER` 0 | draws into the frame on screen |
| `SDL_GL_MULTISAMPLEBUFFERS` 1, `SDL_GL_MULTISAMPLESAMPLES` 2 or 4 | multisampling (ARB_multisample) in the formats above |

- No memory for the multisampled buffers: `SDL_GL_CreateContext` fails ("not enough memory"); the debug output says how
  much they need.
- Fails: a later version, a core or ES profile, more than 4 samples, sRGB, stereo, an accumulation buffer.
- The window is full screen at the video mode. One context at a time. A GPU that already runs (SDL's renderer) keeps its formats.

## Swap interval and entry points

- `SDL_GL_SetSwapInterval`: 1 (default) shows each frame for one vertical blank, N for N.
- 0 queues the frame for the next vertical blank without waiting (no tearing); with every back buffer queued it still waits.
- -1 counts as 1.
- `<GL/gl.h>` declares every entry point (no `GL_GLEXT_PROTOTYPES` needed). `<SDL3/SDL_opengl.h>` is the same header.
- `SDL_GL_GetProcAddress` finds every one XODK has and returns null for the others.
- `xodk::graphics::gl::SetDepthCullingEnabled(false)` (`xodk_gl_set_depth_culling_enabled`) turns Z-cull off in the
  current context, for measuring what it saves; leave it on.
- `xodk::graphics::gl::SetWhatIf(mask, site)` (`xodk_gl_set_what_if`) and `GetWhatIf` (`xodk_gl_get_what_if`) apply the
  profiler's what-if switches (`WHAT_IF_*` in `gl.hpp`) from the title's own code: they change how draws are sent, on
  purpose and wrongly, to measure what each part costs. Applied at the next `EndFrame`; `site` (0: every draw) limits
  them to the draws called from one call site. `xodk profile whatif` drives them from the PC
  ([`docs/profiler.md`](profiler.md#what-if)).
- `xodk::graphics::gl::SetVertexCacheSize(entries)` (`xodk_gl_set_vertex_cache_size`) and `GetVertexCacheSize` set the
  entries (1 to 1024; default 16) of the profiler's captured-frame FIFO vertex cache model; it changes no drawing.
- OpenGL ES 1.1 titles keep `glContextInit` and `glFlipNV2A`. While no OpenGL context is current, the shared entry
  points (`glClear`, `glDrawArrays`, ...) run OpenGL ES.

## What a context costs

Its framebuffers, the staging ring, the push buffer and about 300 KB of state in the C heap. The video mode's own
framebuffer (1.2 MB at 640 x 480, 3.5 MB at 720p, 7.9 MB at 1080i, 32-bit) goes back to the system while the context's
frames show; the debug screen gets a new one if it draws.

| Part | Memory | Set with |
|---|---|---|
| colour buffers | 2 (double) or 3 (default) | `SDL_GL_DOUBLEBUFFER`, `SDL_HINT_VIDEO_DOUBLE_BUFFER` |
| depth-stencil buffer | one colour buffer's size at its bytes a pixel; none when multisampled | `SDL_GL_DEPTH_SIZE`, `SDL_GL_STENCIL_SIZE` (0 and 0 for none) |
| multisampled buffers (GPU heap) | 2 or 4 times a colour and a depth buffer | `SDL_GL_MULTISAMPLEBUFFERS`, `SDL_GL_MULTISAMPLESAMPLES` |
| staging ring for client arrays (GPU heap) | 2 MB; a ring of 1 MB or less gets a 1 MB region whose rest holds textures | hint `XODK_GL_STAGING_BYTES` (64 KB to 16 MB, before `SDL_GL_CreateContext`), or `ContextAttributes::stagingBytes` |
| push buffer | 520 KB | `gpu::SetPushBufferSize` (`xodk_gpu_set_push_buffer_size`) before the window is made |

Framebuffers by mode, in MiB. The GPU lays lines out at its tile pitches: 720-wide buffers take 3072 bytes a line at 32 bits.

| Mode | colour buffer 32 / 16-bit | 3 buffers + Z24S8 | 2 buffers + Z24S8 | 2 buffers + Z16, 16-bit | 2x samples 32 / 16-bit | 4x samples 32 / 16-bit |
|---|---|---|---|---|---|---|
| 640 x 480 | 1.17 / 0.59 | 4.69 | 3.52 | 1.77 | 4.69 / 2.34 | 9.38 / 4.69 |
| 720 x 480 | 1.41 / 0.70 | 5.62 | 4.22 | 2.11 | 5.27 / 2.64 | 10.55 / 5.27 |
| 1280 x 720 | 3.52 / 1.76 | 14.06 | 10.55 | 5.28 | 14.06 / 7.03 | 28.12 / 14.06 |
| 1920 x 1080 | 7.91 / 4.22 | 31.66 | 23.75 | 12.66 | 31.64 / 15.82 | 63.28 / 31.64 |

Whole contexts, with a 512 KB staging ring, the push buffer and the state (multisampled, the GPU's own buffers are the
colour buffers alone):

| Setup | 640 x 480 | 720p |
|---|---|---|
| double-buffered, 32-bit, Z24S8 | 4.8 MiB | 11.9 MiB (15.4 while the video mode's framebuffer stays) |
| double-buffered, 16-bit, Z16 | 3.1 MiB | 6.6 MiB |
| 4x multisampled, 32-bit / 16-bit | 13.0 / 7.2 MiB | 36.5 / 18.9 MiB |
| 2x multisampled, 32-bit / 16-bit | | 22.4 / 11.9 MiB |

- At 720p, 4x leaves little beside a title: 2 samples or 16-bit colour and depth are what 720p affords.
- A smaller staging ring splits big client-array draws into more parts, and the CPU waits for the GPU once it has written
  a ring's worth of vertices not yet drawn.
- XODK's `tests/gl_context` measures each setup in xemu (its "cost at" lines).

## 16-bit colour: the cheap speed-up

- The NV2A shares the console's one 64 MB memory with the CPU. Blending and overdraw (particles, fog layers, glows,
  reflections, multisampling) wait on that memory more than on anything else.
- R5G6B5 colour with Z16 depth moves half the bytes for every pixel written, blended or depth-tested, and takes half the
  framebuffer memory. Ask before the window is made:

```cpp
SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 5);
SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 6);
SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 5);
SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
```

Measured on an Xcalibur 1.6, `neon_alley` at 720p, full effects, the same build in both depths:

| | 32-bit, Z24S8 | 16-bit, Z16 |
|---|---|---|
| frame | 21.3 ms (about 47 fps) | 17.0 ms (59-60 fps) |
| framebuffers | 14.1 MB | 7.0 MB |
| puddle reflections (blended) | 4.2 ms | 3.3 ms |
| haze (blended, full screen) | 1.1 ms | 0.6 ms |
| neon signs (additive) | 1.6 ms | 0.8 ms |
| walls and floor (texture-bound) | 9.8 ms | 9.2 ms |

- Blended passes gain most; texture- or vertex-program-bound passes gain little; a CPU-bound title gains nothing.
- The halved memory buys effects: at 1080i the sample keeps reflections and full-size shadow maps in 16-bit (framebuffers
  12.7 MB, a steady 30 fps); 32-bit (25 MB) has to drop them.
- A frame that fits a vertical blank again feels more responsive: with swap interval 1 a 21 ms frame waits for the second
  blank, so it shows at 30 and 60 fps by turns.
- Changing depth at run time means making the window and context again (the sample's "Colour depth" option).

**Dithering** hides 16-bit's banding:

- GL_DITHER is on by default, as GL says; the NV2A dithers what it writes into R5G6B5 with an ordered pattern, so dark
  gradients and fog stay smooth. `tests/gl_context` checks it on a console.
- xemu does not dither: its 16-bit screenshots show bands the console does not.
- Turn GL_DITHER off where exact values matter (data drawn to be read back, colour keys).

What 16-bit gives up:

- no destination alpha (blending that reads `GL_DST_ALPHA` keeps nothing there);
- Z16 has less depth precision: keep the near plane as far out as the scene allows;
- no stencil with Z16; asking for stencil gives Z24S8, which a 16-bit colour buffer can be paired with.

## What a draw costs the processor

Measured by XODK's `tests/gl_draw_cost` (time stamp counter and push buffer bytes). A draw that changes nothing sends 8
words besides its indices; unchanged state costs nothing, so sorting draws by state pays.

| Change | Adds |
|---|---|
| a matrix (`glLoadMatrix`), fixed function | the transform group, 57 words |
| a matrix read by a vertex program (`state.matrix.mvp`) | the four rows that changed |
| `glBindTexture`, or `glEnable`/`glDisable` of a unit's texture target | that unit's stage, about 18 words; combiners picked again only when target, base format, depth compare or (linear) size differ |
| combiner constants (`glCombinerStageParameterfvNV`, `glCombinerParameterfvNV`) | the constants alone, 21 words |
| any other combiner call, or `glTexEnv` | the whole combiner setup, about 110 words |
| switching `GL_REGISTER_COMBINERS_NV` or `GL_VERTEX_PROGRAM_ARB` | that mode's setup, kept from before: sent again (about 110 words), not rebuilt |
| `glProgramEnvParameter` | only the registers whose values changed |

- Programs stay loaded in the GPU's 136 program slots: switching between a few does not load them again.
- Buffer objects are read where they are. Client arrays are copied into the staging ring at each draw (about twice the
  cost of a buffer draw for a small mesh); `glLockArraysEXT` records its range and shares no copies between draws.
- Vertices the CPU writes every frame (animated models, particles, sprites) go straight into GPU memory through a
  `GL_STREAM_DRAW` buffer and `glMapBufferRange` (ARB_map_buffer_range): `GL_MAP_UNSYNCHRONIZED_BIT` maps without
  waiting for the GPU (write only after what queued draws read), `GL_MAP_INVALIDATE_BUFFER_BIT` renames the buffer to
  memory the GPU is not reading, and `glFlushMappedBufferRange` has nothing to do. A 1 089-vertex model written each draw
  costs 107 µs a draw this way against 158 µs through client arrays on a 1.4, provided the title builds the vertices
  in the mapping: copying arrays it built elsewhere into it only moves the copy (PERFORMANCE.md section 5). Orphaning
  with `glBufferData(..., NULL)` and `glMapBuffer` reuses up to three earlier blocks instead of allocating.
- Indices always go into the push buffer (the NV2A has no index fetch), 2 bytes each. 16-bit indices are copied as they
  are; `glDrawRangeElements` (or an element array buffer) saves scanning them for their range.

## The push buffer

- 100,000 indexed triangles a frame carry 600 KB of indices, more than the default 512 KB push buffer: the CPU then waits
  inside the frame for the GPU, and that wait counts as CPU time in a title's "submit" timer.
- `gpu::GetPushBufferStatistics()` (`xodk_gpu_get_push_buffer_statistics`): words written and the wait for room
  (`waitCycles`, at 733 MHz).
- Titles with frames that large: `gpu::SetPushBufferSize(2 * 1024 * 1024)` before the window is made, so the CPU builds the
  next frame while the GPU draws this one.

## Measuring GPU time

- `glBeginQuery(GL_TIME_ELAPSED, query)` ... `glEndQuery(GL_TIME_ELAPSED)`: the GPU's time for the draws between them, in
  nanoseconds (`glGetQueryObjectui64v`, or the EXT names). The GPU writes a time stamp before and after, each once the
  draws before it are done. One timer query and one occlusion query may run at once.
- `glQueryCounter(query, GL_TIMESTAMP)`: the GPU's time when the draws before it are done; `glGetInteger64v(GL_TIMESTAMP)`:
  its time now (`gpu::GetGpuTime`, the GPU's timer in nanoseconds).
- Read results a frame or two later: `GL_QUERY_RESULT_AVAILABLE` never waits, `GL_QUERY_RESULT` waits for the GPU.
- Not kept in display lists.
- **xemu writes a fixed time stamp:** its timer queries give 0 (the debug output says so once); its GPU timer runs, but
  measure GPU time on a console.
- Without GL: `gpu::ReadReportTime(slot)` is a report's raw time stamp, `gpu::GetGpuTime()` the timer
  (`xodk_gpu_read_report_time`, `xodk_gpu_get_gpu_time`).

## Frame statistics

`xodk/graphics/gl/frame_statistics.hpp` (C: `xodk/graphics/gl/frame_statistics.h`) logs a title's frames every few seconds:

```cpp
gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 5.0f, .file = log, .name = "mytitle"});
for (;;) {
    gl::BeginFrame(statistics);
    gl::BeginPass(statistics, "floor");
    // ... the floor ...
    gl::BeginPass(statistics, "glow");  // ends "floor"
    // ... the glow ...
    gl::EndPass(statistics);
    // ... the rest of the frame ...
    gl::EndFrame(statistics);
    SDL_GL_SwapWindow(window);
}
```

```
mytitle: 60.0 fps, frame 16.67 ms (longest 17.20), cpu 5.12 ms (longest 7.80), gpu 9.40 ms (longest 11.02; floor 3.50,
glow 1.20, untimed 4.70), 212 draws, push buffer waits 0.0 (0.00 ms), staging waits 0.0 (0.00 ms), free memory 38.4 MB,
GPU heap 9.1 of 11.0 MB
```

- One line per report (wrapped here), to the debug output and to the `FILE *` given (a log on E: for runs without gdb).
- **frame:** from one `BeginFrame` to the next; **cpu:** from `BeginFrame` to `EndFrame` (call it before the swap).
- **gpu:** `GL_TIMESTAMP` queries at `BeginFrame` and `EndFrame`, read two or three frames later, never waited for (a
  frame whose stamps are still on their way four frames on goes unmeasured); `gpu -` in xemu. The title's own timer
  queries may run at the same time.
- **Passes:** `BeginPass(statistics, "name")` to `EndPass`, the next `BeginPass` or `EndFrame` is one pass, timed by two
  more time stamps (a few push buffer words). Each pass's average is over the frames it ran in; **untimed** is the
  frame's GPU time outside every pass (clears, state changes, the HUD). Up to `MAX_FRAME_PASSES` (8) a frame and 8 names
  in all; more are untimed. A name that comes twice in a frame adds up. Names are string literals.
- **draws:** a frame's draws (`gl::GetDrawCount`); **push buffer waits:** the CPU waiting for room (section above);
  **staging waits:** draws waiting inside the draw call for room in the staging ring their client arrays are copied
  into (`gl::GetStagingStatistics`): waits every frame mean the ring is small for the frame's client arrays
  (`XODK_GL_STAGING_BYTES`) or the GPU is far behind.
- **Slow frames:** `settings.slowFrameMilliseconds` (0, off, by default) gives any frame longer than it a line of its
  own at the next `BeginFrame` (its time, CPU time, draws and waits), then one with its GPU time and passes once the GPU
  has written them: a spike every few frames or a stall of seconds, which the averages hide, is named by the frame.

  ```
  mytitle: slow frame 41.20 ms (cpu 30.10 ms), 140 draws, push buffer waits 0.00 ms, staging waits 4.10 ms
  mytitle: the slow frame of 41.20 ms: gpu 12.30 ms (floor 3.60, glow 1.20)
  ```
- **free memory:** the console's; **GPU heap:** used of reserved (`gpu::GetMemoryStatistics`).
- `GetLastFrameReport` gives the numbers (`passes[]`, `averageUntimedGpuMilliseconds`), for drawing them on screen.
  `FormatFrameReport` writes the line.
- `debug::output::Print` has no floating point (the kernel's formatter): format floats with `snprintf` first, as these
  reports do.

## Text on screen

`xodk/graphics/gl/text.hpp` (C: `xodk/graphics/gl/text.h`) draws a frame rate, a score or a menu without a font library.
It is for debug HUDs and text in the scene; menus, options and button hints over the scene are XODK UI's widgets
([`ui.md`](ui.md), "Over an OpenGL or SDL frame"), and a title with a look of its own draws its own font (FreeType,
SDL_ttf or a texture of its glyphs).

```cpp
gl::TextFont *font = gl::CreateTextFont();  // once, with the context current
gl::PrintString(font, 32, 24, {.scale = 3.0f}, "Score %d", score);
gl::DrawString(font, 32, 400, "PRESS START", {.color = 0xFFFFD040, .shadowColor = 0xC0000000});
gl::DrawString(font, 32, 440, "PAUSED", {.color = 0xFFFFFFFF, .outlineColor = 0xFF000000});
```

- A built-in 8 x 8 pixel font, printable ASCII, in a 128 x 64 alpha texture (8 KB).
- `shadowColor`: a copy one font pixel right and down; `outlineColor`: four copies one font pixel left, right, up and
  down, readable over any background. Both go in the same draw as the text.
- Positions in pixels from the top left of the window (or the bound framebuffer object), whatever the viewport. `scale`
  is screen pixels a font pixel; whole numbers stay sharp. Colours are 0xAARRGGBB.
- `\n` starts a line 10 font pixels lower, `\t` moves to the next column of four. `MeasureString` gives the size, for
  centring.
- One draw a call (shadow and outline included), blended over the frame without depth, lighting or fog. Every GL state the title
  set is as it was after it; the title's next draw sends its state again (a few hundred push buffer words), so draw a HUD
  in a few calls with `\n` between lines, not a call a word.
- Draws at once even while a display list is compiled, and is not recorded in it.

## Screen transitions

`xodk/graphics/gl/transitions.hpp` (C: `xodk/graphics/gl/transitions.h`) goes from one screen to the next with an
effect: between a title's own scenes (menu to level), or from the title or dashboard that started it.

```cpp
gl::Transition *transition = gl::CreateTransition();  // once, at start-up
// when the scene changes, its last frame once more:
gl::BeginOldScreen(transition);
DrawOldScene();
gl::EndScreen(transition);
// each frame while progress goes from 0 to 1:
gl::BeginNewScreen(transition);
DrawNewScene();
gl::EndScreen(transition);
gl::DrawTransition(transition, gl::TransitionEffect::SHATTER_AND_REASSEMBLE, progress);
SDL_GL_SwapWindow(window);
```

- Effects: fade through black, crossfade, wipes in four directions, melt, slide, flip, iris, pixelate, smear, ripple, swirl,
  dust to dust, shatter and reassemble, explode to pixels and reassemble (`DescribeTransitionEffect` names each).
- The two screens are render targets the title draws into (the new one each frame, so it keeps moving under the
  effect); nothing is copied or read back. They cost 7.2 MB at 720p (2.4 MB at 640 x 480) with their depth buffer:
  make the transition once and keep it.
- The title steps the progress, so it picks the length: step it by the frame's time clamped to 0.1 s, so a pause does
  not skip the effect.
- From the previous title: `video::TakePreviousTitleFrame` before the window, then `SetPreviousTitleScreen` and
  `video::ReleasePreviousTitleFrame` ([system](system.md)).
- Every GL state the title set is as it was after it. `samples/graphics_opengl/gl_transitions` plays each one.

## The window's back buffer as a texture

`gl::UseBackBufferAsTexture()` (C: `xodk_gl_use_back_buffer_as_texture`) makes the bound `GL_TEXTURE_RECTANGLE_ARB` texture
the window's back buffer itself: sampling it reads what the frame has drawn so far, with no copy. A title with screen
effects then needs no render target of the window's size: it draws the scene into the window, samples it in a pass into a
small target (a bloom's bright pass), and blends the result over the window.

```cpp
glBindTexture(GL_TEXTURE_RECTANGLE_ARB, sceneTexture);
glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
if (!xodk::graphics::gl::UseBackBufferAsTexture())
    UseASceneTarget();  // a multisampled window: its frame is in the sample buffers until the swap
```

- Call it once: the texture stays the buffer being drawn from swap to swap.
- Row 0 is the top line of the screen, the other way up from a texture a framebuffer object drew into.
- It has the window's size and colour format and reads as RGB; texel coordinates, one level, no repeat.
- Sample it only while drawing into another target. A draw into the window that samples the window reads pixels the GPU
  may not have written yet.
- `glTexImage2D` on the texture gives it storage of its own again; `glTexSubImage2D` and `glCopyTexSubImage2D` record
  `GL_INVALID_OPERATION`.

`PERFORMANCE.md` section 4 has what it saved on a console.

## Texture memory

- Textures, buffer objects and the staging ring live in the GPU heap (`gpu::GetMemoryStatistics`).
- A deleted texture's memory is free once the GPU has drawn the frames that used it: at the next swap, `glFinish` or any
  fence wait.
- The heap takes system memory in 1 MB regions (one region for a larger texture) and gives a region back as soon as
  nothing in it is used.

## S3TC

- `glCompressedTexImage2D` keeps DXT1, DXT3 and DXT5 blocks as they are; the NV2A samples them. A 256 x 256 DXT1 texture
  takes 32 KB.
- `glTexImage2D` with an S3TC internal format (`GL_COMPRESSED_RGB_S3TC_DXT1_EXT`, `..._RGBA_S3TC_DXT1_EXT`, `..._DXT3_EXT`,
  `..._DXT5_EXT`) compresses on upload (stb_dxt), for 2D and cube map images with power-of-two sides.
- RGBA DXT1 keeps one bit of alpha: alpha below 128 is transparent.
- `glTexSubImage2D` into such a level compresses too, in whole 4 x 4 blocks.
- `GL_GENERATE_MIPMAP` compresses every level when the whole base level is given; `glGenerateMipmapEXT` leaves compressed
  levels as they are.
- Other sizes and targets, and the generic `GL_COMPRESSED_RGB` and `GL_COMPRESSED_RGBA`, are stored uncompressed, as GL
  allows (`GL_TEXTURE_COMPRESSED` says which).
- `glGetTexImage` reads a compressed level as zeros; `glGetCompressedTexImage` gives its blocks.

### DDS files

The fastest way to compressed textures: compress on the PC, ship DDS files, upload their blocks as they are.

- **At build time:** list the pictures (PNG, JPEG, BMP, TGA; power-of-two sides) in `XODK_TEXTURES`. The build writes a
  DDS file of each into `build/xbox/` at its own path (`art/wall.png` becomes `art/wall.dds`), with every mipmap level.
  - Each picture gets the format its alpha needs: DXT1 when opaque, DXT1 with one-bit alpha when every pixel is opaque or
    fully transparent, else DXT5.
  - `bin/texture_compressor` does the work and runs on its own too:
    `texture_compressor [--format dxt1|dxt1a|dxt3|dxt5] [--no-mipmaps] [--fast] PICTURE OUT.dds`. For a cube map, pass
    `--cube-map` and the six faces in the order +X -X +Y -Y +Z -Z. `XODK_TEXTURE_OPTIONS` passes options to every picture.
- **At run time:** `image::LoadDDS` reads the file, then `gl::UploadCompressedImage` makes it the bound `GL_TEXTURE_2D`
  (`GL_TEXTURE_CUBE_MAP` for a cube map), every level, and sets `GL_TEXTURE_MAX_LEVEL` to its last one. In C:
  `xodk_image_load_dds` and `xodk_gl_upload_compressed_image`.
  ```cpp
  xodk::graphics::image::CompressedImage wall;
  if (xodk::graphics::image::LoadDDS("D:\\art\\wall.dds", &wall) == xodk::graphics::image::LoadResult::SUCCESS) {
      glBindTexture(GL_TEXTURE_2D, texture);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
      xodk::graphics::gl::UploadCompressedImage(wall);
  }
  ```
- **Other tools' DDS files load too**, ported titles' art included:
  - DXT1 to DXT5, and DX10 headers with BC1 to BC3. DXT2 and DXT4 load as DXT3 and DXT5 with `premultipliedAlpha` set:
    blend them with `GL_ONE`.
  - 2D textures and whole cube maps.
  - Uncompressed, volume and array files are refused (`LoadResult::UNSUPPORTED`).
- **Compressing on the console:** `image::Compress` and `image::CompressCubeMap` turn pixels made at run time into the same
  blocks, with their mipmaps, on any thread. `image::SaveDDS` writes them to a file, to cache the work for the next start.
