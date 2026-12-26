# Making titles fast on XODK

What XODK's own titles (the samples, the `neon_alley` tech demo, RedBaboon Remastered, Second Reality Remastered, the Quake3
port, the video player) taught about speed and memory on the original Xbox: a 733 MHz Pentium III and an NV2A GPU sharing
64 MB. The APIs are in [`README.md`](README.md); this is what to do with them. Every number here was measured on a console
(a 1.6 unless another is named), at the resolution given.

**The order of work.** Speed serves the picture. Build the title's whole look first, with every effect the person wants
([`docs/effects.md`](docs/effects.md)), and keep from the first line the rules here that cost nothing on screen: draw
order, how draws are sent, texture formats, the hardware's own features. Then measure on a console (section 1), fix what
changes no pixel, and put what is left to the person as measured trade-offs. Where a rule here trades picture for time
(colour depth, target sizes, multisampling, anisotropy, the number of lights), it gives the measured cost so that the
choice is made with numbers. It is not a default, and the choice is the person's.

## 1. Measure on a console

- **xemu is not a speed reference.** It draws on the PC's GPU and is mostly bound by its own vertical blank: a scene locked
  at 60 fps in xemu ran at 41 fps on a 1.6 (91K triangles, 325 draws, 24 ms of CPU a frame).
- **xemu ignores tiles and Z-cull:** draw order, tiling and CPU access to tiled memory change nothing there, so their
  gains and their pitfalls (a scrambled read-back) show only on a console.
- **Nor a GPU correctness reference:** the NV2A refuses things xemu accepts (section 9), and xemu does not dither, so its
  16-bit screenshots show bands the console does not.
- **Find what bounds the frame first.** Time the CPU's part (building and submitting draws) and the wait for the GPU apart:
  - `gpu::GetPushBufferStatistics()` (`xodk_gpu_get_push_buffer_statistics`): words written and `waitCycles`, the CPU's
    wait for push buffer room. That wait is GPU time, though a title's "submit" timer counts it as CPU.
  - Time in the swap (`SDL_GL_SwapWindow`) waiting for the vertical blank is spare, not cost.
  - The GPU's own time: a `GL_TIME_ELAPSED` query around the frame (or around one pass) gives it in nanoseconds, from
    time stamps the GPU writes as it finishes the draws, read a frame later. A fence polled by a thread is only as exact
    as its polling (about 1 ms). xemu's time stamps are fixed: its timer queries give 0
    ([`docs/opengl.md`](docs/opengl.md), "Measuring GPU time"). In an OpenGL title the frame statistics do it for the
    frame and for each pass (`gl::BeginPass`, `gl::EndPass`), with the untimed rest, on one line a second.
  - A CPU-bound frame gains nothing from GPU savings (16-bit colour, fewer passes), and the other way round.
- **Log a line once a second** (frame time, CPU time, GPU time, triangles, draws, push buffer bytes, free memory) and read
  it from the serial or debugger output.
- **Averages hide the cause: log slow frames on their own.** The frame statistics do it with `slowFrameMilliseconds`
  ([`docs/opengl.md`](docs/opengl.md)); add where the camera is and what is in view. A line for any frame over 21 ms,
  with its split, the camera and what was in view (lights, models, surfaces), found three things in the Quake3 port
  that five-second averages had not: one dynamic light costing 4.7 ms of CPU, sound mixed in 5 ms bursts every third
  frame (mix a little every frame instead), and a 9.3-second freeze each time the music looped (section 8).
- **Split the CPU by kind of work.** Spans of the profiler (`XODK_PROFILE_SCOPE`, [`docs/profiler.md`](docs/profiler.md))
  around each kind of work (world, models, 2D, sound) and `bin/xodk profile capture` show each one's time a frame and
  the frames where it spiked; the frame statistics' passes do the same for the GPU (`gl::BeginPass`). The Quake3 port
  made every decision from such numbers (summed by hand with the time stamp counter before the profiler existed).
  Inside one draw, section 5 shows where the time goes.
- **Sample call stacks when spans do not explain the cost.** The profiler's CPU sampling (`bin/xodk profile capture
  --samples`, 1000 Hz, oxos_gdb 1.2.3 or later) gives inclusive and self time per function and per source line, in a
  call tree and a flame graph ([`docs/profiler.md`](docs/profiler.md#cpu-sampling)). It found `neon_alley`'s software
  mixer at 5.5 ms/frame and its immediate-mode sprites and mist at 28% of main-thread time. With an older debugger, sample
  manually: attach gdb, take `bt`, detach, about once per second, 30 to 80 times; this found a 544-byte scratch array
  cleared on each of thousands of calls per frame in the Quake3 port (4 samples in 30).
- **The profiler's frame end is free when nothing records.** Every swap ends a profiler frame (OpenGL, the canvas, SDL's
  renderer, the video player, and `gpu::FinishFrame` for a title on the `gpu::` API alone): 25 cycles (0.035 µs) a frame
  while nothing records and 2.7 µs a frame while a recording runs, on a 1.6. `gpu_mesh` and `gpu_triangle` hold 16.6 ms
  a frame with it.
- **Hardware counters** (`bin/xodk profile capture --counters cache`, a console with counters and `oxos_gdb` 1.2.3 or
  later): the Pentium III's counters per frame (`FRAME_COUNTERS`), per function from CPU samples, and per
  `XODK_PROFILE_COUNTER_SCOPE` span (`SCOPE_COUNTERS`). A counter scope reads both counters at its start and end:
  260 cycles (0.35 µs) more a span than `XODK_PROFILE_SCOPE` on a 1.4 (476 cycles recorded), so it is opt-in per
  span; `EndFrame` reads them for the frame's record. Attribution to a function is statistical (a sample's delta is
  the 1 ms interval ending at it) and the counters are global: a preempted span includes other threads' counts.
  `samples/perf_profiler/cache_misses` shows padded records against packed arrays: 33 365 to 8 477 L1 data line
  fills a frame in its `layout` span (33 961 to 2 637 L2 line fills). On a kernel with the switch hook (`switch=1`, `oxos_gdb` 1.2.3 or later), a
  capture also records each thread switch (80 to 82 cycles a switch plain, 209 to 246 with counter snapshots, measured
  by OXOS on a console); the host subtracts other threads' counts from preempted counter scopes from those snapshots.
- **GPU times need the frame statistics running.** The Quake3 port started them from a setting it saves on the
  console: with it off in a debug kit's saved settings and on in a 1.6's, the kit's log and captures had no GPU frame or
  pass times, which read as a console without GPU timing. Start them in every build that is measured, and have a run's
  configuration set what it depends on.
- **Record a run and replay it** for A/B figures: the Quake3 port's recorded demo, replayed as fast as it renders,
  repeats within 0.3 to 0.4 fps on a 1.6, where two matches against AI players never do. A frozen frame of the replay
  gives steady GPU pass times; passes compared across live play were noise. Take a screenshot after a capture too: a
  freeze that ended during it had the capture measure the menu.
- **Measure a controlled scene, not a match.** Freeze what moves on its own (bots, physics), put the thing measured in
  view, change one thing at a time, and take a screenshot through the debugger (`bin/xodk screenshot`) to prove what was
  on screen: a measurement of a model that was not in view led to a wrong conclusion once.
- **Code and memory layout alone move copy-bound timings by up to 20%:** a change in one part of a build shifts where
  everything else lands. In `tests/gl_draw_cost` on a 1.4, the draws that copy 43 KB of vertices took between 84 and
  101 microseconds across builds whose changes never ran in those draws, while each build repeated its own figure within
  0.4. Judge an A/B by what the change runs, from interleaved runs of both builds (A, B, A, B: the console's own drift
  stays under 0.3%), several of each, and treat a shift in an untouched path as layout, not as the change.
- **A wait inside a draw call is not always the push buffer's:** a staging ring too small for a frame's client arrays
  (section 11) makes the CPU wait for the GPU inside `glDrawRangeElements`. The frame statistics' line shows it as
  "staging waits" (`gl::GetStagingStatistics`), beside the push buffer's.
- **When memory runs out**, the GPU heap says so on the debug output: what was asked, what the heap holds (regions, used,
  waiting for the GPU, its largest free block) and the system's free memory (`gpu::GetMemoryStatistics` gives the same
  figures at any time).

## 2. Memory bandwidth: what colour depth costs

Colour, depth, textures, vertices and the CPU share one 64 MB bus. Blending and overdraw (particles, fog layers, glows,
reflections, multisampling) wait on it more than on anything else.

- **Start in 32-bit colour and measure.** When blending and fill bound the frame, 16-bit colour is the first trade to
  offer the person: it gives the most time for the least change on screen.
- **R5G6B5 with Z16** moves half the bytes per pixel written, blended or tested, and halves framebuffer memory. `neon_alley`,
  1.6, 720p, full effects: 21.3 ms a frame in 32-bit (Z24S8), 17.0 ms in 16-bit (Z16). Blended passes gained most (haze
  1.1 to 0.6 ms, additive neon 1.6 to 0.8 ms, puddle reflections 4.2 to 3.3 ms), texture-bound walls only 9.8 to 9.2 ms.
  Ask for it with the SDL GL attributes before the window is made ([`docs/opengl.md`](docs/opengl.md)).
- **Dithering makes 16-bit look like 32.** `GL_DITHER` is on by default; the NV2A dithers R5G6B5 writes with an ordered
  pattern, so dark gradients and fog stay smooth on a TV. Turn it off only where exact values matter (read-backs, colour
  keys).
- **What 16-bit gives up:** destination alpha (`GL_DST_ALPHA` has nothing to read); depth precision with Z16 (push the near
  plane out); stencil (asking for it gives Z24S8, which 16-bit colour can be paired with).
- **The memory it frees buys effects:** at 1080i, 16-bit framebuffers take 12.7 MB and the demo keeps reflections and
  full-size shadow maps at a steady 30 fps; 32-bit (25 MB) must drop them.
- **Multisampling multiplies framebuffers:** 4x at 720p is 36.5 MiB in 32-bit, 18.9 in 16-bit. At 720p use 2x or 16-bit; at
  480p 4x is affordable. [`docs/opengl.md`](docs/opengl.md) has every mode's sizes.
- **And fill:** 2x at 720p draws 2560 x 720. One title's world pass went from 3.3 to 9 ms with it; the same time spent on
  combiner effects changed its picture far more.
- **Fewer buffers:** double buffering instead of the default triple (`SDL_HINT_VIDEO_DOUBLE_BUFFER`; section 3 says what
  it costs in pacing); no depth buffer for 2D titles (`XODK_DEPTH_BUFFER "0"` with SDL's renderer).
- **A scene drawn into a render target** (for post effects in the pass that copies it to the screen): make the target
  16-bit (`GL_RGB5`, dithered) with a `GL_DEPTH24_STENCIL8` renderbuffer for Z-cull, and give the window no depth
  buffer (`SDL_GL_DEPTH_SIZE` 0): the target's is the only one. In the Quake3 port at 720p, a 32-bit 1280 x 720 target
  left under 2 MB and the map did not load; the 16-bit one loaded with 2.4 MB free.
- **Light kept at half range and doubled on the way out** (overbright: a gamma ramp, or a x2 in the final pass) leaves
  a 16-bit target 4 bits a channel. Turn it off for a 16-bit target and scale the light maps at load instead. With a
  32-bit target, double in the combiner of the pass that copies it to the screen (`GL_SCALE_BY_TWO_NV`), not in the
  gamma ramp, so a 16-bit window gets full-range, dithered output.
- **What a full-screen pass costs** (1.6, 720p, 32-bit, measured in a demo title): a blended full-screen pass about 3 ms,
  each extra texture unit on it about 1 ms more. Glows, bloom, smoke and light shafts drawn into half- or quarter-size
  targets and added back once cost a fraction of that; a demo that looked 60 fps in xemu ran parts at 13 to 30 fps on a
  1.6 until its full-screen layers were merged into single passes and its effects drawn small.
- **16-bit colour in a demo title:** Second Reality Remastered at 720p, the same code in R5G6B5 against A8R8G8B8 on a
  1.6: its moonlit water scene 50 to 60 fps, its glowing balls 25 to 31, a CPU-bound terrain flight only 30 to 34, and
  5 to 6 MB more free memory; with the GPU's dithering the 16-bit picture looked the same on a TV. Faint light added in
  many layers (glows, haze) rounds away in 5-6-bit colour: gather it in a 32-bit render target and add it to the screen
  once.
- **Tiled colour buffers:** the window's colour buffers and colour renderbuffers sit in the GPU's tiles
  (`gpu::AllocateColorBuffer`), so the GPU writes them in its own blocks. 1.6, 1280 x 720, eight full-screen passes:
  32-bit blended 29.4 to 20.6 ms, textured layers 30.5-33.7 to 22.2-25.6 ms; 16-bit blended 17.8 to 17.1 ms, layered
  17.1 to 16.1 ms (`tests/gl_color_tiles`). Second Reality Remastered at 720p R5G6B5: RAYSCRL 42.5 to 46.3 fps on
  average, 3DSINFLD 51.4 to 57.8, the U2E city 53.2 to 54.8 (its densest stretch 32-37 to 34-39), against the same
  SDK untiled and without Z-cull work. Multisampled colour stays untiled: the resolve samples it as a texture, and the
  texture units read tiled memory poorly.
- **The CPU sees a tiled buffer scrambled** at its usual address. `gpu::GetBackBuffer` and its kin, and
  `gpu::LinearViewOf`, give the alias at 0xF0000000 + physical address, where the GPU's memory controller undoes the
  tile layout; it is write-combined and slow to read, so read back as little as possible.

## 3. Frame pacing

- **Show a splash at once.** From the launch until the title's first swap the screen is black, and the player sees a
  console that seems to have hung. Make the window and context, draw a splash (a logo, the title's name) and swap it
  first, before loading anything; then load behind it with a meter or some motion, so the screen never freezes or goes
  black for more than a moment. Load on a thread (files, decoding, compression) and do the GPU uploads in short steps
  between the splash's frames: one long step freezes the splash. `showcase/neon_alley` shows its splash within a quarter
  of a second and makes seconds of textures behind it. A small XBE also starts sooner (section 8, "Size and start-up").
  - **Order:** `SDL_Init(SDL_INIT_VIDEO)`, the window and context (about 20 ms at 720p on a 1.6), the splash, then
    `SDL_InitSubSystem(SDL_INIT_GAMEPAD)` and audio. The gamepad start-up waits for USB to settle so the pads plugged in
    are there when it returns: 0.7 s with nothing plugged in, about 1.6 s with a pad (on a 1.6 the ports report it 0.5 s
    after USB starts, setting up the console's hub takes 485 ms and the pad 344 ms). Called first, that is black screen.
  - **`ui::Open` waits for the pads too** (on a 1.6 with a pad: the first frame after 1.8 s). `ui::Open(theme,
    false)` draws its first frame after 0.1 s instead, and the pads are set up in the frames after it (here frames 38
    and 45 stalled 0.5 and 0.36 s): a launcher that must show something at once opens that way behind a splash.
  - **A pad found after start-up stalls the frames** while it is set up (the hub's 485 ms, the pad's 344 ms, in the
    frame that polls SDL's events or the gamepad events): a pad plugged in mid-play costs those frames. Start-up waits
    for the pads already plugged in, so a title's first frames, and a transition played from the previous title, do not
    pay it.
  - **One swap is enough:** the frame swapped stays on screen while the CPU works without swapping again (a 1.6 kept a
    single swapped frame up through 8 s of busy CPU).
- **Swap interval 1:** a frame that misses the blank waits for the next. Fit under 16.7 ms: 16-bit colour did it for the
  demo, which then felt far more responsive.
  - **With three colour buffers** (the default) a frame of 17 to 25 ms shows a rate between 30 and 60 that follows the
    frame time (38 to 57 fps in a Quake3 fight at 720p); its frames alternate 33 and 17 ms, which feels uneven in
    steady motion.
  - **With two** every such frame shows at 30 fps ("locked at 30"). The third buffer costs 1.76 MB at 720p in 16-bit,
    3.5 MB in 32-bit.
  - **Interval 2** gives a steady 30 with either. Which suits a title is the person's call: a steady 30 for slow,
    smooth motion, a varying rate for a fast action title that is near 60 most of the time.
- **Swap interval 0** queues the frame for the next blank without waiting or tearing; with every back buffer queued the swap
  still waits.
- **The swap's wait for the vertical blank keeps the CPU busy:** it polls the clock rather than sleeping, so a
  lower-priority thread gets no time from it (7 of 80 stack samples in one title sat there). Give background threads
  the main thread's priority, or sleep the main thread before the swap (section 8).
- **One colour buffer** draws into the buffer on screen: it tears.
- **First uses cost:** the first frame touching a new texture, program or buffer pays its upload and conversion. Touch each
  once behind the loading screen (one title's first big scene took 55 ms until it did).

## 4. The pixel pipeline: use the NV2A's own features

What each effect costs at 720p on a 1.6 (per-pixel lighting, water, glow, reflections) is in
[`docs/effects.md`](docs/effects.md), with the sample that measures it, and so is a whole frame's default effects stack:
one 3D title lit per pixel, shadowed, reflected, misted and bloomed at 720p in 11 to 13 ms, at 60 fps.

- **Register combiners:** eight general stages and the final combiner (`NV_register_combiners`, `NV_register_combiners2`
  with per-stage constants). Per-pixel lighting with bump maps, specular, fog and shadow terms fits one pass: `neon_alley`
  lights walls and street with all eight, fed by an `ARB_vertex_program` that puts light and half vectors into tangent
  space. One eight-stage pass costs far less than several blended passes.
- **Merge passes into the combiners:** a second blended pass over every wall (a detail texture, `GL_DST_COLOR`,
  `GL_SRC_COLOR`) folded into the lighting pass as a fourth texture unit and one more stage halved the Quake3 port's
  draws (155 to 67-93) and took its world pass from 14-20 to 10-14 ms of GPU at 720p. A blend of "twice the product"
  (`GL_DST_COLOR`, `GL_SRC_COLOR`) folds as a multiply with `GL_SCALE_BY_TWO_NV` on a free unit; a 4 x 4 mid-grey
  texture stands in on surfaces without that stage, so one setup serves them all.
  More folds the same port uses: a stage blended by its texture's alpha; an alpha-tested first stage, with the pass's
  alpha taken from that texture; stages that repeat a texture sharing its unit (five stages in one pass); a model's lit
  stage with its detail, glow and highlight stages on units 1 to 3, their texture coordinates from the vertex program
  (entity draws 56 to 47 and 9 060 to 6 380 vertices a frame with two stages merged). In a 16-bit window destination
  alpha reads as 1, so a blend factor of `GL_ONE_MINUS_DST_ALPHA` is 0 and such a stage folds as a plain filter.
- **Fewer combiner stages cost less fill:** the same port's world pass went from 7 to 5 general stages and its dynamic
  light pass from 8 to 5 (a specular power of 8 instead of 16; the gloss multiply and the highlight's add moved into the
  final combiner's E x F): about 10-14 to 9-10 ms.
- **Dynamic lights drawn only where they reach:** draw a light's pass over only the triangles of the surfaces inside its
  sphere, scissored to the sphere's rectangle on screen (its centre and radius projected; the whole screen when the
  sphere holds the eye), and draw all lights' passes together after the scene rather than between its batches (each
  switch of combiner setup costs CPU, section 5). Fights in the Quake3 port went from 33 to 43-55 fps; one light in view
  had taken the world's draws from 2.5 to 7.2 ms of CPU while its passes were mixed in.
- **Light vectors per pixel:** a normalization cube map turns an unnormalized vector into a unit one exactly across
  large faces, and the same vector in the primary colour gives the falloff (`1 - dot(v, v)` in one stage).
- **Bump maps without art:** make normal maps at load from each texture's brightness (smoothed 1-2-1, then Sobel), gloss
  in alpha, compressed as DXT5. A static light direction per vertex, in tangent space in a 4-byte colour (its alpha
  `1 - L.z`, so a flat texel keeps its light map's brightness), gives relief from baked light with no extra pass.
- **Texture shaders** on four units (`NV_texture_shader`, `NV_texture_shader2`): dependent reads (offset lookups for ripples
  and heat haze, as in `gpu_bumpenv_ripple` and the demo's puddles), dot-product lookups, cube map reflections, depth replace. A
  stage runs only while enabled; stages used only for coordinates or clip planes still need a small texture bound.
- **Vertex programs** (`ARB_vertex_program`, `NV_vertex_program`): up to 128 instructions, 96 constants, 136 program slots
  that stay loaded. Work moved off the CPU is free for it; a short program can also beat fixed-function lighting on the GPU.
- **Fixed-function specular power is a rational curve, not `pow`:** highlights differ slightly from desktop GL. Use a vertex
  program or the combiners where the shape matters.
- **Shadow maps** (depth textures, `ARB_shadow`): draw depths with `glPolygonOffset` (factor 1 to 2, a few units) against
  self-shadowing; see `sdk/samples/graphics_opengl/gl_shadow`. Keep them small: a power-of-two depth target is never
  Z-culled, and one title's map of its whole world took about 2 ms at 512 x 512, 0.8 ms at 256 x 256, with no loss on
  its blocky art.
- **Draw opaque geometry front to back:** the NV2A rejects hidden pixels before texturing them (Z-cull), on by default.
  Sixteen full-screen layers of four textures (1.6, 640 x 480, `tests/gl_depth_culling`): 6.3 ms front to back, 75 ms
  back to front, 68 ms with the culling off; one layer alone is 5 ms. Sort by distance as well as by state where pixels
  cost (several textures, long combiner setups), and draw the sky or backdrop last. A world that already draws little
  hidden (a BSP with visibility sets) gains little: the Quake3 port's world pass did not change measurably.
  `gl::SetDepthCullingEnabled(false)` turns the culling off, for measuring what it saves (`gl_fill_rate_lab`); leave
  it on.
- **Z-cull needs a tiled depth buffer:** the window's depth buffer is tiled, and so are depth renderbuffers and
  multisampled depth buffers (`gpu::AllocateDepthBuffer`), up to five at a time, each with its own share of the 76,800
  depth compression tags the window's buffer leaves (19,200 at 1280 x 720 with 32-bit depth). A framebuffer object's
  Z24S8 renderbuffer drawn front to back took 72 ms untiled, 8.7 ms tiled, 6.5 ms tiled with compression tags (as the
  window's). Not culled: 16-bit depth (the hardware
  rejects pixels of equal depth, so XODK's OpenGL turns depth culling off for it: prefer Z24S8 where fill costs most),
  the sixth and later depth renderbuffers, power-of-two (swizzled) depth targets, depth textures, the window's 24-bit
  depth at 1920 x 1080 (no tile pitch fits), and drawing with the stencil test on and a stencil-fail operation other
  than `GL_KEEP`.
- **Clear depth and stencil together:** the GPU stores a buffer compressed again only after a clear of both; a
  depth-only clear leaves packets drawn uncompressed as they were. XODK's `glClear(GL_DEPTH_BUFFER_BIT)` clears the
  stencil too while no draw has written it; a title that draws stencil should clear it with the depth each frame.
  (The culling itself survived a depth-only clear after a frame of jagged depth: 6.3 ms either way on a 1.6.)
- **Avoid `GL_ALWAYS` with depth writes** for big surfaces: the packets it writes cannot be stored compressed.
- **Occlusion queries** for halos, lens flares and culling objects behind walls: `GL_QUERY_RESULT_AVAILABLE` never waits, so
  read last frame's answer (`sdk/samples/graphics_opengl/gl_occlusion_queries`).
- **Bloom and screen effects** through a framebuffer object into a smaller texture (`gl_envmap`); keep render targets small
  and 16-bit where the effect allows.
- **Add them in the pass that copies the scene to the screen:** a quarter-size bright pass (four bilinear taps) and
  four-tap combiner blurs at an eighth cost 1.5 ms at 720p; the scene, a wide and a tight bloom on three units and a
  vignette in the vertex colours of an 8 x 8 grid, all in the copy to the window, cost 4.8 ms against 6.0 ms for the
  copy and two more blended full-screen passes (the copy alone: 2.0 ms on one unit, 3.3 ms with the two bloom units).
- **Or skip the scene target:** draw the scene into the window and sample the window's back buffer itself
  (`gl::UseBackBufferAsTexture`, `docs/opengl.md`) in the bright pass, then blend the small target over the window. On a
  1.6 at 1280 x 720, a 320 x 180 bright pass and the pass onto the window took 2.24 ms that way against 3.82 ms through a
  scene target copied to the window (32-bit; 1.49 against 2.10 ms in 16-bit), and the scene target's memory (3.5 MB in
  32-bit, 1.8 MB in 16-bit) is not allocated. The bright pass read the back buffer faster than the scene target: 0.44
  against 1.04 ms in 32-bit, 0.26 against 0.40 ms in 16-bit.
  The Quake3 port, drawing its world into the window where it drew into a 16-bit scene target, went from 20.5 to 15.5 ms
  of GPU time on a frozen frame at 720p on a 1.6 (the world pass 14.9 to 9.3 ms, the pass onto the window 3.3 to 1.4
  ms), from 49 to 54 fps in its timedemo, and its GPU heap peak from 12.5 to 7.9 MB.
  Its world pass gained more than the copy it lost: the window's colour buffer is tiled and a framebuffer object's
  colour texture is not (section 2), so every draw into the texture pays for it.

## 5. Submitting draws: the CPU side of the GPU

XODK's OpenGL sends only changed state, so a draw costs mostly what changed since the last. `tests/gl_draw_cost` in XODK's
source tree times each kind of change: 7 to 31 microseconds a draw of a small mesh on a 1.4 (8.7 to 26 on a 1.6). A
title at 720p and 60 fps has about 16 ms of CPU a frame for everything, so 100 draws at 30 microseconds is a fifth of it.

**What one draw costs** (a cube from a buffer object after a matrix change, 1.4, about 7 000 cycles, 9.5 microseconds):

| Part | Cycles |
|---|---|
| the changed state groups written (here the matrices) | 1 100 |
| the vertex formats, offsets and current values that changed | 1 000 |
| finding the arrays and checking the draw can reach the framebuffer | 1 000 |
| sending the block to the GPU (a write-combining flush and a register write, the same for any draw) | 1 350 |
| the GL calls themselves, the indices, the rest | 2 500 |

| Change | Words sent |
|---|---|
| nothing (plus its indices) | 8 |
| a matrix (the transform group) | 57 |
| `glBindTexture`, or a texture unit turned on or off (that unit's stage) | about 18 |
| combiner constants only | 21 |
| any other combiner call, or `glTexEnv` (whole setup rebuilt) | about 110 |
| switching `GL_REGISTER_COMBINERS_NV` or a vertex program on or off (the setup built for that mode is sent again) | about 110 |

- **Never bracket each batch with its own set-up and tear-down.** Group the batches of one kind (one pass, one
  combiner setup, one program), set their state up once, leave it on across them, send textures, program parameters
  and constants only when they differ from the last batch, and tear it down once before a draw of another kind. The
  Quake3 port's world batches took turns between a vertex program with register combiners and fixed-function draws,
  turning the program, the combiners, three texture units and two arrays on and off around every batch: about 60
  microseconds a draw on a 1.6. Done this way, its world and 2D draws went from 3.7-4.3 to 2.9-3.3 ms a frame and its
  frame's CPU from 15-19 to 13.3-14.2 ms at 720p; the same for its animated models (one combiner setup serving both of
  a model's shader stages, so only the program changes) took them from 3.54 to 3.00 ms.
- **Keep few combiner setups, and do not interleave them:** three setups taking turns batch by batch (world, a dynamic
  light, models) re-send about 110 words at each change; draw each setup's batches together (section 4, dynamic
  lights).
- **The cost is per draw more than per vertex** in a world of many small batches: moving the Quake3 port's world (5 300
  vertices in 60 to 70 batches) from client arrays to a static buffer object changed nothing (5.45-5.87 ms of draws a
  frame either way); fewer draws did.
- **Look for slow paths in the engine's own code** before blaming the GL: the port's "fast paths" were off by an old
  default, so every batch went through a generic path copying colours and texture coordinates per stage; and 32-bit
  indices narrowed to 16 bits at every draw, and a sky drawn in immediate mode (up to 864 vertices), each cost CPU a
  frame until they were stored once as 16-bit indices from arrays.
- **What XODK reuses for you:** the combiner setup built for each mode (register combiners or fixed function, a vertex
  program or not, fog and colour sum) and each set of stage textures is kept and sent again on a switch back, until a
  combiner or texture environment call changes one. A draw taking turns between a program with combiners and a
  fixed-function draw (`program_fixed_alternate`, four textures) went from 43 to 32 microseconds on a 1.4. It still
  sends about 110 words at each switch, so grouping by mode is still worth doing.
  Framebuffer and texture completeness are also kept between draws (worked out again only when an attachment, image or
  storage changes): checking them on every draw took 1 ms a frame of the Quake3 port's CPU samples, and keeping them took
  its frame from 29.6 to 27.1 ms on a 1.6 (205 draws a frame, 61.5 to 51.8 microseconds of CPU a draw).
- **`glBindTexture`** sends only that unit's stage (about 670 cycles a stage on a 1.4), and rebuilds the combiners
  only when the texture differs in target, base format, depth compare or (linear textures) size. Turning a unit on or
  off does the same. Each texture keeps its worked-out stage settings until one of its inputs changes, so a bind only
  sends them: a draw after a bind went from 13.7 to 12.3 microseconds on a 1.4 (`texture_bind` in `tests/gl_draw_cost`).
- **`glTexEnv` between draws** picks a kept combiner set-up when the units' environments, textures and mode match one
  built before (32 kept), instead of building it again: a draw after an environment change went from 19.9 to 16.8
  microseconds, a mix of state changes from 27.9 to 24, on a 1.4 (`texture_environment`, `title_mix`).
- **OpenGL starts the GPU on draws in batches** (`gpu::EndPushBatched`): a draw's block waits until 1024 words have
  gathered or the next swap, fence or wait, instead of a write-combining flush and a register write after every draw.
  That took 1.2 to 1.4 microseconds off each small draw on a 1.4 (a repeated draw from 7.4 to 6.1, `tests/gl_draw_cost`).
  A title writing its own push buffer blocks can do the same between `gpu::Reserve` and `gpu::EndPushBatched`.
- **Switching between a vertex program and the fixed function** sends only the mode's own words (transform mode,
  viewport, lighting switches): the fixed function's matrices and lights stay on the GPU while a program runs, since
  program constants load from c0 on, above them (`tests/gl_vertex_program`, "mode switches", on a 1.4). Draw a model's
  program-lit stage and its fixed-function stages with the same matrix, and the matrices go once.
- **A draw's own set-up** (finding the enabled arrays, planning their copies, the scissor and viewport clip box) is paid
  whatever changed. Walking only the enabled arrays and working the clip box out in 32-bit sums took 1.1 to 2.8
  microseconds off each small draw on a 1.6 (`tests/gl_draw_cost`: a repeated buffer draw from 7.4 to 6.3, client arrays
  from 13.6 to 10.9, a draw after blend and depth changes from 12.9 to 10.5); draws of a thousand vertices did not change.
- **Register combiner wirings** are kept the same way: up to 32 distinct wirings (inputs, outputs, final combiner, stage
  count), each with its set-ups, so switching between them and fixed-function draws costs a lookup. A title that takes
  more than 32 in turn has the set-up of each one that lost its slot built again (the profiler's `combiner set-ups built
  a frame` counter shows it): keep the wirings a frame uses under that. With 8 kept, the Quake3 port built up to 15
  set-ups a frame on a 1.6; with 32, none, and its combiner CPU went from 6.6 to 4.6-5.7 microseconds a draw. Sending a whole
  wiring again before each pass is cheap: a call that sets the value already there does nothing. Three wirings and a
  fixed-function draw in turn went from 29.4 to 19.0 microseconds a draw on a 1.4 (`combiner_wirings`); a set-up the GPU
  already holds is not sent again, and one kept earlier is sent as the words it was encoded to then. Change only the
  constant colours between draws of one wiring.
- **Vertex program constants:** only changed registers are sent; switching between a few resident programs reloads nothing.
- **Buffer objects** are read in place; client arrays are copied into the staging ring every draw (about twice the cost for
  a small mesh). Display lists keep vertices in GPU memory too. Use buffer objects for anything not changing every frame.
- **Client arrays are copied at every draw**, into the staging ring, with streaming stores: GL lets a title overwrite
  its arrays as soon as the draw returns, the title's heap is in the CPU's cache while the GPU reads memory, and the
  heap's pages are not contiguous in physical memory. The copy is bound by the memory bus, about 725 MB/s on a 1.4: 1 089
  vertices of padded position, normal and texture coordinates (43 KB) cost 95 microseconds a draw with their 6 144
  indices. Arrays whose stride is a multiple of 4 and at most 252 bytes are copied whole, padding and all; several
  arrays interleaved in one stride share one copy. Leave padding out where the layout can.
- **Vertices the CPU writes every frame (animated models, particles, sprites, deformed surfaces): stream them.** The
  NV2A reads the same RAM the CPU writes, so there is no reason to write vertices twice. Write them straight into a
  `GL_STREAM_DRAW` buffer object through `glMapBufferRange` (ARB_map_buffer_range), each batch after the last, and draw
  every pass of the batch from the same offset:
  ```cpp
  // Once: a stream buffer of 1 to 2 MB.
  glBindBuffer(GL_ARRAY_BUFFER, stream);
  glBufferData(GL_ARRAY_BUFFER, STREAM_BYTES, nullptr, GL_STREAM_DRAW);
  // Each batch: append without waiting for the GPU; when the batch does not fit, start again at 0 and invalidate the
  // buffer, which renames it to memory no queued draw reads.
  GLbitfield access = GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT;
  if (offset + bytes > STREAM_BYTES) {
      offset = 0;
      access = GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT;
  }
  auto *vertices = static_cast<uint8_t *>(glMapBufferRange(GL_ARRAY_BUFFER, offset, bytes, access));
  BuildVertices(vertices);                         // write in order; never read it back (write-combined memory)
  glUnmapBuffer(GL_ARRAY_BUFFER);
  glVertexPointer(3, GL_FLOAT, 16, reinterpret_cast<const void *>(offset));
  DrawEveryPass();
  offset += (bytes + 127) & ~GLintptr{127};
  ```
  Measured on a 1.4 (`tests/gl_draw_cost`):

  | Measure | Client arrays | Stream buffer |
  |---|---|---|
  | CPU, a 1 089-vertex model written each draw (`model_arrays_written`, `model_stream_buffer`) | 154 to 158 µs a draw | 96 to 107 µs a draw |
  | GPU, 6 144 vertices fetched and transformed (`gpu_*`) | 220.1 µs from a static buffer | 221.3 µs mapped, 221.3 µs orphaned |

  The GPU reads a stream buffer as fast as a static one, and further passes over the same vertices cost a buffer draw,
  with no copy.

  **It pays only when the vertices are written once, in place.** Mapped memory is write-combined: writing it in order
  is fast, reading it back is not. A renderer that builds its vertices in its own arrays and reads them back (deforms,
  lighting, fog, effects that modify arrays in place) still has to build them in cached memory and then copy them into
  the mapping, and the stream only moves XODK's staging copy into the title. The Quake3 port's tessellator works that way:
  with its arrays copied into a stream buffer at each of its 200 draws a frame, GL staging fell from 311 KB a frame to
  none and CPU a draw from 43.7 to 40-41 µs, but its own copies took 0.9 to 1.0 ms a frame and its timed fight
  replay went from 34.9 to 34.2 fps (1.6, 720p). It ships with client arrays. Stream the vertices a title generates
  straight into the mapping (particles, sprites, skinned or morphed models written vertex by vertex).
- **Orphaning works without waiting too:** `glBufferData` with no data, then `glMapBuffer(GL_WRITE_ONLY)`. The buffer
  keeps up to three earlier blocks and takes one the GPU is done with, so orphaning every frame does not allocate (two
  blocks served twelve orphanings a frame in `tests/gl_buffers`).
- **`glLockArraysEXT` shares nothing between draws:** draws inside a lock stage their arrays as without it. Reusing a
  locked draw's copies was tried and measured slower in the Quake3 port on a 1.6 (0.8 ms a frame with the lock on):
  most of its batches had one pass, its per-stage arrays were enabled after the lock and so could not be reused (9% of
  the bytes copied were saved), and the GPU's world pass grew by 0.65 ms. Stream the vertices instead.
- **Better still for animated models:** keep the key frames in buffer objects and blend them in a vertex program
  (section 7), so the CPU writes nothing a frame.
- **`glBegin`/`glEnd` costs about 3 microseconds a vertex** on a 1.6: draw anything over a few dozen vertices from arrays.
- **Vertex attributes the NV2A reads in place:** floats, and bytes or shorts in groups of 4 (colours as 4 bytes).
  A 3-byte attribute (a `GL_UNSIGNED_BYTE` colour of size 3, say) is converted on the CPU at every draw: about 20 ms
  a frame for one city's secondary colours on a 1.6 (Second Reality Remastered), gone once stored as 4 bytes or floats.
- **Indices always go into the push buffer** (no index fetch on the NV2A), two bytes each. Use 16-bit indices (copied as
  they are) with `glDrawRangeElements` or an element array buffer, so the range is not scanned.
- **Fewer, larger draws:** merge static geometry by material. RedBaboon went from 41 to a locked 60 fps on a 1.6 by baking
  static meshes' lighting, an unlit fast path, cheaper vertex programs, culling in chunks of about 1 000 triangles and
  terrain LOD. The Quake3 port's fight went from 34.9 to 40.4 fps (about 230 to 186 draws a frame, the worst frame 248
  to 112 ms) by batching effect surfaces of one shader from several entities, folding glows into the bump pass, merging
  4-stage shaders into one combiner pass and drawing per-batch world lights in the shared light pass; storing its
  archives' models, skins, shader scripts and maps uncompressed removed inflation during play.
- **Check what splits a batch.** One light map per face group split every material's faces by light map: packing the
  light maps onto one 2048 x 1024 DXT1 page about halved the Quake3 port's world draws in live views, in the memory the
  separate pages took. Its head-up display drew each digit as a texture of its own; one 512 x 128 atlas made a number
  one draw. A batch key that no longer changes the draw (a "lit by a dynamic light" flag once the lights are drawn in
  their own pass) splits batches for nothing.
- **State set again to the value it holds costs nothing:** a matrix call, `glPopMatrix`, `glViewport`, `glDepthRange`,
  an enable or a combiner input that leaves the state as it was marks nothing to send (the Quake3 port's draws that sent
  the transform went from 61% to 37% once such calls stopped counting).
- **Profile counters for the combiners:** `combiner set-ups on the GPU`, `replayed` and `built a frame` say how each
  frame's set-ups came. Many built a frame are keys that differ (texture base formats, section 7), not too small a cache.
- **Client arrays on the stack:** a draw whose range runs a stack array past the stack's top is skipped with
  `GL_INVALID_OPERATION` and named on the debug output ("past the stack's top"): the range is larger than the array, or
  the array pointer is on a frame that returned.

## 6. The push buffer

- **Default 512 KB.** 100 000 indexed triangles carry about 600 KB of indices, so the CPU waits mid-frame for the GPU. Give
  it a frame or two: `gpu::SetPushBufferSize(2 * 1024 * 1024)` (a power of two, at least 64 KB) before the window is made.
- **Mostly push buffer wait means GPU-bound:** a bigger buffer moves the wait, it does not remove it.

## 7. Geometry and textures

- **Cull before drawing:** frustum culling in chunks (about 1 000 triangles), fog culling (nothing past the fog's end), LOD
  meshes and impostors (trees, crowds). Every triangle not sent saves CPU, push buffer and GPU time.
- **Bake what does not move:** static lighting in vertex colours or light maps.
- **Compress textures:** DXT1 is a quarter of 16-bit, an eighth of 32-bit (256 x 256 DXT1 is 32 KB). DXT5 for alpha.
  - Best: compress on the PC. List the pictures in `XODK_TEXTURES` and load the DDS files the build makes
    (`image::LoadDDS`, `gl::UploadCompressedImage`). The console only copies the blocks, and the PC's compressor uses its
    best mode.
  - `glTexImage2D` with an S3TC internal format compresses on upload, on the thread that calls it. `image::Compress` does
    the same work on any thread.
- **Keep one base format across a title's textures where the art allows.** A texture's base format (RGB, RGBA,
  LUMINANCE, ALPHA, ...) is part of the key of every combiner set-up: the same shader or texture environment over an RGB
  and an RGBA texture is two set-ups, built and kept apart. Opaque DXT1 is RGB, DXT3 and DXT5 are RGBA, so a title mixing
  them multiplies its set-ups. The Quake3 port (2 347 DXT1 and 832 DXT5 textures, DXT1 light maps) rebuilt up to 18
  set-ups a frame; with its opaque DXT1 textures uploaded as `GL_COMPRESSED_RGBA_S3TC_DXT1_EXT` instead, combiners went
  from 7.4 to 6.0 microseconds a draw and the fight timedemo from 38.9 to 41.7 fps on a 1.6 (a larger set-up cache
  alone changed nothing: the misses were the keys).
  - Opaque DXT1 goes up as RGBA DXT1 at no cost in memory or texels when no block uses the three-colour mode's
    transparent index (3); a compressor fed opaque pictures can avoid that mode, and a tool can check existing files.
  - RGBA reads alpha 1 from such a texture, where RGB leaves the fragment's own: the same under `GL_MODULATE`, not under
    `GL_REPLACE` or `GL_DECAL`. Check those stages before switching.
  - The same holds for uncompressed textures: RGB against RGBA, and LUMINANCE against LUMINANCE_ALPHA.
- **Power-of-two textures** are swizzled with mipmaps and sample fastest; other sizes are linear, without mipmaps, clamped.
  Mipmap anything minified: faster as well as cleaner.
- **Anisotropic filtering** costs texture reads; leave it off unless a surface needs it. 4x on the four units of the
  Quake3 port's world pass took it from 8-9 to 13-16 ms at 720p, its largest single GPU cost.
- **Animated models:** vertices animated on the CPU each frame must be copied at every draw (section 5). Blend between
  two key frames kept in buffer objects in a vertex program where memory allows; per-vertex lighting, specular and
  environment-map coordinates belong there too: in the same port one 2 300-vertex model drawn in 10 surfaces of two
  stages cost 4.5 ms of CPU a frame with them worked out on the CPU, 2.1 ms as ARB vertex programs with the same
  formulas. Dynamic lights on models go in as program parameters, with no extra draw.
- **Texture memory** is freed once the GPU has drawn the frames using it; replacing textures every frame churns the GPU heap.
- **Render-target textures as BGRA:** `glTexImage2D(..., GL_RGBA8, ..., GL_BGRA, GL_UNSIGNED_BYTE, nullptr)`. Given as
  `GL_RGBA`, the texture is converted to the GPU's BGRA order the first time it is drawn into, reading back
  write-combined memory: about 90 ms for a 640 x 360 target on a 1.6.
- **Never read the screen back on the CPU** (`glReadPixels`, the CPU path of `glCopyTexSubImage2D`): handing a frame to the
  next effect by reading it back cost 1.1 s once; draw it into a render target instead.
- **Allocate render targets ahead:** making GPU memory costs about 50 to 100 ms per MB on a 1.6 (under OXOS), so a bloom
  target made at a scene's first frame stalls it. Make targets during a loading screen or a dark moment and reuse them.
- **1080i** is 1920 x 1080 of fill: plan its effects apart (16-bit, fewer layers), or offer 720p and 480p.

## 8. The CPU

- **Pentium III: MMX and SSE, no SSE2.** XODK builds for `-march=pentium3`; SSE2 faults. Run-time-detecting code (SDL's,
  stb's) takes its SSE or plain paths.
- **MMX for integer work:** XODK's decoder does a 720p MPEG-1 picture in about 15 ms with MMX and SSE (pl_mpeg's plain C:
  28 ms) and 720p MPEG-2 in about 17 ms, so 720p video plays at 30 fps.
- **GPU memory is write-combined:** write in order, never read back (uncached, very slow). Decode or build straight into
  GPU textures with non-temporal stores (`movntq`) rather than copying a buffer after.
- **A large title's CPU time is memory latency, not arithmetic.** The Quake3 port ran at about 2.6 cycles an
  instruction with about 117 000 L2 misses a frame (1.6, `--counters cache`). An SSE version of its model vertex
  interpolation gained nothing, and culling small polygons against the frustum on the CPU was slower than sending them.
  Touch less memory and make fewer calls instead. Float math is already SSE: `-mfpmath=sse` changes nothing.
- **Strings rebuilt every frame** show in stack samples: the port's AI players rebuilt the server's settings string on
  every think; keeping it until a setting changes took their time from 2.9 to 1.2 ms a frame.
- **Clearing scratch memory in hot code adds up:** a 544-byte array cleared on each call of a clipping routine, thousands
  of calls a frame, was 4 of 30 stack samples in the Quake3 port; clear only what is used.
- **Audio mixed on the CPU in bursts** (a port's own mixer) stalls the frames it lands in: mixing 5 ms every third frame
  showed as slow frames; mix a share every frame, or hand the voices to the APU (section 10).
- **Seeks inside compressed archives:** SDL_mixer's Vorbis decoder seeks to the end of a file and back when it opens a
  track, and a seek inside a zip entry inflates it from the start: 9.3 seconds each time a title's music looped. Make
  seeks only note the position, and keep the last 128 KB of a music file in memory ([`docs/porting.md`](docs/porting.md)).
- **Watch libm in inner loops:** one title made 14 million libm calls at load; inline approximations cut that to 0.16
  million, and most of the load time with it. Use `float` and the `f` functions (`sinf`, `sqrtf`), not `double`.
- **Rounding is a libm call too:** picolibc's `lroundf` is a function call, not an instruction. XODK's OpenGL rounded
  several values each time a texture stage or colour changed, 0.16 ms a frame of the Quake3 port's CPU samples on a
  1.6; it now rounds inline (`static_cast<int32_t>` and one compare). For values known to be non-negative,
  `static_cast<int>(value + 0.5f)` is the cheap equivalent in a title's hot loop.
- **Load on a thread:** build or read content on a worker while the main thread draws a 60 fps loading screen and turns
  finished data into textures (`sdk/samples/system/threads`). The demo's loading screen appears at once.
- **Size and start-up:** exceptions cost nothing until thrown, but `<iostream>`, `std::format` and SDL's full start-up cost
  XBE size and start-up time ([`docs/porting.md`](docs/porting.md), "Title size"). A title calling `SDL_Init` links all SDL subsystems (about
  950 KB); at run time start only those it uses.
- **Worker threads need the main thread to sleep:** a lower-priority loader thread got no processor time at all while the
  main thread drew frame after frame. Sleep until shortly before the vertical blank (a few ms) while background work is
  queued, or give the worker the same priority.
- **XODK UI's cost** (over a 720p OpenGL frame on a 1.6, `ui::OpenOverlay`; `canvas::GetFrameStatistics` counts the
  draws). The widgets cost CPU first: shapes and text are built on the CPU every frame. The canvas joins consecutive
  draws in one state into one draw, a string's glyphs into one pass, and the shapes come from tables, which halved the
  cost:

  | Screen | CPU | GPU | Draws |
  |---|---|---|---|
  | a menu: a panel, a 17-row list, a slider, hints (`gl_transitions`) | 2.5 → 1.3 ms | 1.9 → 0.9 ms | 330 → 24 |
  | 20 lines of text in a panel (about 1 400 glyphs) | 5.6 → 1.6 ms | 5.0 → 2.5 ms | 1 222 → 4 |
  | tabs with 20 buttons, switches, sliders, selectors, bars | 5.1 → 2.6 ms | 4.6 → 2.6 ms | 298 → 43 |
  | a full-screen gradient, scanlines and dark sides | 0.7 ms | 2.4 ms | 2 |

  A large panel costs about 1.5 ms of GPU fill (glass over 1 200 x 630 pixels); text about 1 µs of CPU a glyph.
  Drawing over an OpenGL frame (`ui::OpenOverlay`) has a fixed CPU cost of its own in every frame that draws a widget:
  a frame with one panel took 0.77 ms of CPU at 720p and 0.30 ms at 480p, against 0.05 ms for the same panel on the
  canvas's own screen (`ui::Open`), and a frame without a widget 0.1 ms (a 1.6 and a debug kit alike, 2026-12-26). It
  does not grow with the scene drawn before the widgets (0.76 and 0.77 ms after 4 and 12 full-screen blended quads),
  and the table's CPU figures include it. The
  built-in fonts magnified up to 2 times (scale-1 text at 720p is 1.5) come from atlases drawn at that scale, one texel
  a pixel through one texture stage rather than the two-stage pixel-art filter: 1 400 glyphs alone went from 2.5 to
  2.1 ms of GPU, as sharp. Three are kept (32-bit, about 0.3 MB at 1.5, growing with the scale's square, so larger
  text keeps the filter), and one that drew in a frame is never replaced in it: a screen with a fourth scale made and
  dropped one every frame, a GPU allocation a frame. On a 1.6 at 720p, text at four scales (1.5 to 4.5 pixels a unit)
  costs 1.7 ms of GPU and 0.9 ms of CPU with no atlas made after the first frame; six lines of scale-3 text (4.5 pixels
  a unit) cost 1.34 ms of GPU through the filter and 0.46 ms from an atlas, which would take 2.1 MB for the 8x16 font
  (0.97 MB at 3 pixels, 0.46 MB at 2). Large built-in text is a GPU cost of about 0.15 ms a line; a title with screens
  of it can draw headings in a loaded font instead. A steady
  frame of widgets makes no heap allocation: a screen of tabs, a form, a keyboard and a dialog made 221, `ui_stress`'s
  long text tab 106 (a wrap measured a new string for each character) and XODK Dash's main screen 616 (its title tree
  and console card made again every frame); text passed as views, fits kept, and lists made when they change brought
  the samples to 0 and the Dash to about 96 a second (its console card, remade four times a second), and writing
  that card and every tab's text into kept strings and stack buffers brought the Dash's frames to 0 on every tab. What
  the Dash still allocates is off the frame: a thread of its own reads the console's status again every 5 s (the
  extension list, the debugger's settings, the drives), 48 `operator new` calls a refresh on a 1.6 and 52 on a debug
  kit, and none between two refreshes while the tab stays. Keep
  a 3D title's in-game widgets small (hints, a short menu), and open full-screen panels where the scene can afford it.
- **Stack:** the main thread has 256 KB, every other thread 128 KB (`XODK_THREAD_STACK_SIZE`); ports with large stack
  buffers need more ([`docs/porting.md`](docs/porting.md)). A stack has its whole size from the thread's start, does
  not grow, and one that overflows stops the console without a bug check: `runtime::threads::GetStackUses` gives each
  thread's deepest use and size, and `debug::output::StartStateLines(seconds)` prints them with the free memory and
  the heap's use at a steady period ([debugging](docs/debugging.md)).

## 9. The NV2A's hardware rules

XODK's OpenGL, SDL renderer and GPU layer obey these; a title writing push buffer methods itself (`xodk::graphics::gpu`)
must too. Each was found on a console; xemu checks none.

1. Texture and palette offsets are 128-byte aligned (`gpu::AllocateMemory` hands out such blocks).
2. A linear texture's or render target's pitch is a multiple of 64 bytes, however narrow; give swizzled textures one too.
3. Nothing may wait in the GPU interrupt's DPC (a wait there is bug check 0xB8).
4. The driver's software methods overwrite the clear values: set them in the same block as the clear.
5. Enable the depth test explicitly; nothing turns it on.
6. YUY2/UYVY textures are converted to RGB only while CONTROL0 asks, and then every texture of the draw is, RGB ones too;
   every CONTROL0 write sets the field again.
7. Fixed function runs only in the privileged transform range (execution mode 0x4).
8. The vertex cache survives between draws: clear it before a draw whose indices repeat the last draw's with other vertices.
9. A draw must write something (colour, depth or stencil), or the GPU stops with buffer-limit errors.
10. A texture stage runs only while TEXTURE_CONTROL0 enables it, whatever its shader mode.
11. The specular power is a rational curve of SET_SPECULAR_PARAMS, not `pow`.
12. Vertex indices and draw start indices stay below 0x10000.
13. The combiners' half-bias mapping subtracts 128/255, not 1/2.
14. Texture coordinates drift down the screen by about 1/32 of a pixel every 256 lines: one-texel-per-pixel copies of tall
    images need half a texel of care.
15. Early depth rejection (Z-cull) and depth compression work only on a depth buffer inside one of the eight tile
    regions, compression only with tags (76,800, in groups of 256, never shared between tiles), and culling only while
    the ROP's "always read Z" bits (PGRAPH 0x400B80 bits 20, 27, 28) are off. 16-bit depth with depth culling on
    rejects pixels of equal depth. The hardware keeps culling right through clears, depth function and mask changes,
    polygon offset and target switches without help.
16. A tile's memory is laid out in the GPU's blocks: the CPU must reach it through the frame-buffer window at
    0xF0000000 + physical address (`gpu::LinearViewOf`), and a tile's address word needs bit 0 to be valid (bit 1 makes
    it a depth tile); change a tile only while the GPU is idle.
17. The flip stall does not keep the GPU off the buffer on screen when every other buffer holds a frame waiting for a
    vertical blank: with three buffers and two frames waiting, the next frame drew into the picture on screen (a test
    drawing faster than the display blinked). XODK lets one frame wait with three buffers (`gpu::FinishFrame`).
18. In cull mode (SET_ZMIN_MAX_CONTROL), fragments whose window depth lies outside [CLIP_MIN, CLIP_MAX] are discarded,
    and window depth is z / w in single precision: equal bounds (glDepthRange(n, n), a far-plane sky) discard nearly
    every fragment (0 of 307,200 pixels on a 1.4 for n = 1, 0.99999 and 0.5). XODK widens a depth range narrower than
    1/32768 of the buffer's range to a margin either side (`WindowDepthRange` in the OpenGL engine; `tests/gl_depth_culling`).
19. The tiles outlive a quick reboot, and the GPU reads and writes every address inside a valid tile in the tile's
    layout, whatever the memory holds now. A title that left without its exit steps handed its colour tile over valid
    (0x034AC000 to 0x03BB3FFF, pitch 0x1400); the next title's push buffer was allocated inside it and the pusher read
    other words of the tile: it stopped at its first block with a protection error (DMA state 0xC0000000, get
    0x26ED8E44), or ran the methods out of order with no object bound, and the title showed 51 frames in 306 vertical
    blanks (debug kit, 2026-12-24, `tests/inherited_hardware`). `gpu::Initialize` makes every tile invalid before it
    allocates; a driver of a title's own must do the same before the GPU reads any new memory.
20. The RAMDAC's palette (the gamma ramp) works on the pixel clock, which the TV encoder supplies: a palette write
    with the encoder in reset never completes, and the console stops with no interrupt delivered and no bug check. A
    mode change starts with that reset, and the kernel records its mode word only when the change ends, across quick
    reboots too. A title that quick-rebooted inside a change from 1280 x 720 to 640 x 480 left a Conexant encoder in
    reset (raster position still, CRTC pixel depth 0) under a kernel still holding the 720p word; the next title asked
    for 720p, got the kernel's short path for an unchanged word (pitch, format and framebuffer only) and stopped at
    its second palette entry (debug kit, 2026-12-24, `tests/inherited_hardware`: 1 of 16 and 1 of 7 passes).
    `video::SetMode` zeroes the kernel's word (encoder option 12) before the mode set unless the word is the mode asked
    for, the CRTC's pixel depth is set and the raster position moves, and `video::SetGammaRamp` writes only once it
    has seen the raster move. A title driving the display itself: check the same three before relying on the short
    path, and never write the palette (0x6813C8, 0x6813C9) while NV_PCRTC_RASTER (0x600808) stands still.

### An emulator rule: vertex pages the GPU was started on

This one is xemu's, not the NV2A's: a console reads a draw's vertices from memory when it draws, and nothing below was
measured on one. xemu (0.8.136; its vertex tracking is unchanged in 0.8.141's source) keeps a copy of guest memory for
vertex arrays. Its GPU thread copies a draw's 4 KB pages when it reaches the draw, and copies a page again only when the
page's dirty bit is set, a bit it clears as it copies. A CPU write to a page at the moment the GPU thread clears that
page's bit can go unrecorded, and it does so far more often right after the title changed its page tables (an
allocation, a freed block, a file read), which makes xemu fill its address translations again. The draws that read the
page afterwards then use the vertices it held before: triangles flung across the screen, text cut where a page ends,
for single frames, during loading most of all. Memory holds the right vertices throughout.

A title that writes vertices into the page a draw it already sent reads from meets this; so did XODK's canvas, SDL
renderer and OpenGL's staging ring, which start the GPU while they go on filling one arena. They now keep to these rules,
and a driver of a title's own should too:

- Vertex memory starts on a page boundary and shares no page with anything else.
- After the GPU is started (`gpu::EndPush`) on draws, the next vertices begin on the next page. When the last vertex
  record sent ends within one record of its page's end, skip that next page as well: xemu takes each attribute's memory
  as whole records from the attribute's own offset, so it copies up to a record past the last vertex.
- A page is written again only after a fence behind the last draw that read it has passed (`gpu::InsertFence`,
  `gpu::HasPassed`), as on a console.

The cost on a console is address space in the arena, not time: no write, wait or GPU start is added. The canvas starts
the GPU where its arena's page ends (once its block holds 80 words, or at 320 words wherever the arena is), so the part
of a page it skips is small. In xemu, `tests/canvas_vertex_pages` (520 draws a frame with a 512 KB allocation every 16
draws, every second frame read back) showed 21 wrong frames among the 2 500 read of 5 000 before the rule and none
after; a probe without the allocations, 3 in 10 000 and none.

## 10. Audio and video: free on the CPU when the hardware does them

- **APU voices** mix, pitch, envelope and position sounds (HRTF 3D) in hardware: use voices (`xodk::audio::apu`, or
  SDL_mixer on SDL's audio), not CPU mixing. The Quake3 port's software mixer took 1.8 to 2.2 ms/frame (9 to 10% of
  CPU samples) in a fight on a 1.6; with one pool voice per channel (10 to 33 busy), the same fight timedemo went from
  41.4 to 44.0 fps with the profiler recording.
- **The APU's playback rate limit:** a voice's rate (sample rate x pitch) must stay below 4 x 48 kHz (192 kHz). At
  exactly 192 kHz the APU's front end traps on SET_VOICE_PITCH and the console stops (a 1.4 probe; a Doppler scale of
  about 19 on a 22 050 Hz sound did it on a 1.6). `CreateVoice`, `SetFormat`, `SetPitch` and `PlaySound` return
  `INVALID_PARAMETER` outside `MIN_PLAYBACK_RATE` (187.5 Hz) to `MAX_PLAYBACK_RATE` and write nothing: check their
  results, and clamp computed pitches such as Doppler.
- **The APU's DSPs go into reset last.** A stop turns voice processing off, clears the global interrupt enable, halts the
  front end and turns the setup engine off before it resets the GP DSP, as the stock audio library does. With the front
  end left free-running, a stop while delay-line effects ran locked the console up at the next start in the same title:
  a read of the GP DSP's memory never returned, which stops the processor with no bug check (46 of 168 runs of a test
  that restarts the APU five times, on a 1.6, a 1.4 and a debug kit; 0 of 108 with this order).
- **A start releases the front-end traps the title before left.** A title that left by a quick reboot with a voice
  playing (no stop of its APU) hands the voice processor's front end over waiting at an idle-voice trap, with no
  interrupt routine left to release it. Halted and set running by the next start, it trapped again (three more times),
  took no PIO method, and the start's wait for room in the FIFO never ended. `apu::Initialize` now releases those
  traps before its first method (3 released, then the voice plays), every wait for PIO room ends after 50 ms, and a
  start that cannot finish returns `TIMED_OUT` with the front end's state in the debug output: check its result. A
  synchronise method sent through a front end released while its frames stand still never completes and holds every
  method behind it, so a stop turns voice processing off only through a front end found running (debug kit,
  2026-12-24, `tests/inherited_hardware`).
- **The DSP writes the output buffer ahead of both outputs.** The PCM and the S/PDIF output read one 8 KB buffer, the
  S/PDIF one 16 frames behind the PCM one. The GP DSP's write position starts 384 frames ahead of them, the lead the
  stock audio library gives its writer. Started level with them, the DSP wrote the frame the S/PDIF output was reading:
  a 1 kHz tone recorded from a 1.6's HDMI adapter (which takes S/PDIF) had noise 1.7 dB below the tone, and 53 dB
  below it with the lead, the same after 20 stops and starts; the analogue output was clean either way. By the
  read and write positions, a frame now reaches the PCM output 8 ms after the DSP writes it, where it took a whole
  buffer (43 ms).
- **Keep peaks under about 60% of full scale: the analogue output distorts above it.** A 400 Hz tone on one voice,
  recorded from a debug kit's HDMI adapter (which takes the analogue output), was clean up to an amplitude of 20 000 of
  32 767 (distortion 56 dB below the tone) and clipped from 22 000 (30 dB below; 15 dB at 32 000), while the samples the
  DSP wrote were exact and unclipped. The mix's output gain is 0 dB by default, so one full-scale voice plays at half
  scale (16 384) and passes clean; at +6 dB (`audio::apu::SetOutputGain`) the same voice clipped, and the Quake3 port's
  gunshots crackled on the kit; at 0 dB its loudest sample in a demo was 14 902. Raise the gain only for a quiet mix.
- **Per-voice update cost** (1.4, `tests/apu_voice_updates`): `SetPoolSoundGainAndPan` 1.8 µs per call, 0.17 to 0.22
  ms/frame for 96 voices (separate `SetChannelGains` and `SetMasterGain` calls: 0.34 ms/frame); `SetPitch` 1.3 to 1.8
  µs; `PlaySound` on a free voice 22 µs.
- **Voice stealing without a stall:** a `STOP_OLDEST` pool issues the stop for its oldest voice asynchronously and starts
  the new sound on one of four spare voices: 15 to 19 µs per `PlaySound` at four starts a frame, against 730 µs when it
  waited for the stop. More than four steals within one stop's latency (about 0.5 ms) block again (about 680 µs each):
  size the pool for the peak number of starts per frame.
- **DSP effects** run on the GP DSP, budget about 88 800 cycles a 32-sample frame. Measured on a 1.6: I3DL2 reverb 26 100,
  chorus or flanger 7 200, distortion 4 400, echo 2 500, equaliser 2 200, compressor and gargle 1 100 each, each running
  submix chain 520, the program itself 1 600. `GetEffectStatistics` reports the load; in xemu effects are heard only with
  "Use DSP" on.
- **Video** through `xodk::media::video`, colour conversion in the combiners: 720p MPEG-1 or MPEG-2 at 30 fps on a 1.6 with
  CPU to spare.

## 11. Memory: where it goes

A retail console has 64 MB for everything: the kernel, the title's image, its heap, and every buffer the GPU and APU
read. `xodk::runtime::memory::GetAvailableMemoryBytes()` gives what is left; `tests/memory_use` prints each step's cost.
A 128 MB console (a debug kit, an upgraded console) keeps a title to 64 MB unless it is built with
`XODK_MEMORY_128MB := yes`; then its heap can use the rest (on a debug kit: 96 MB taken, against 61 MB with the limit),
while GPU memory stays in the first 64 MB.
Read a large file straight into the memory it stays in: with a temporary copy, the Quake3 port's 3.4 MB model needed 6.8 MB free to load.
The profiler's CPU sampler needs 256 KB free for its ring; a title that leaves less gets a capture without CPU samples.
Measured with XODK's own start-up on OXOS (xemu; the kernel and the image differ on other kernels and titles):

| What | Costs |
|---|---|
| free at the start of `main` (a title linking SDL and OpenGL, 1.8 MB of image) | 62.6 of 64 MB free |
| a thread made without a size (`std::thread`, SDL's audio, timer and I/O threads) | 116 KB: its 128 KB stack (`XODK_THREAD_STACK_SIZE`; the PE default of 1 MB cost 1 MB a thread) |
| SDL's renderer at 640 x 480, 32-bit | 5.3 MB: three colour buffers (3.5 MB), the push buffer, the first GPU heap region |
| OpenGL at 640 x 480 with a depth buffer | 5.9 MB, 2 MB of it the staging ring for client arrays (`XODK_GL_STAGING_BYTES`) |
| SDL audio, one 48 kHz stream | 330 KB, its thread included |

- **The display mode is the largest choice.** 32-bit colour buffers cost 1.2 MB each at 640 x 480, 3.5 MB at 720p and
  7.9 MB at 1080i. A UI that picks the largest mode the console allows (as Kodi did) spends 16 MB at 1080i on two colour
  buffers alone, 32 MB on three and a depth buffer: offer 1080i as a setting rather than the default.
- **No depth buffer you do not draw with:** SDL's renderer has none by default (it draws no depth); set
  `XODK_DEPTH_BUFFER` to `"1"` only when drawing with depth beside it. A GPU or OpenGL title without depth can turn it off
  (`gpu::SetDepthBufferEnabled(false)`, `SDL_GL_DEPTH_SIZE` 0).
- **Textures in the format they need:** a grey picture as `GL_LUMINANCE` or `GL_LUMINANCE_ALPHA` (one or two bytes a
  texel, stored as such), not RGBA: a quarter or half of the memory. A UI's glyph caches, masks and many skin pictures
  are grey.
- **The staging ring** for client arrays is 2 MB; a title drawing from buffer objects or display lists needs little of it
  (Kodi runs with 512 KB): `SDL_SetHint("XODK_GL_STAGING_BYTES", "524288")` before creating the context. Size it for a
  frame's client arrays: with animated models (up to 16 000 vertices a frame) the Quake3 port spent 7.7-10.4 ms a frame
  inside its draws with 512 KB, waiting for room, and 5.7-6.7 ms with 1 MB; it went back to 512 KB to fit a third
  colour buffer, a trade of memory against that wait.
- **GPU memory grows in regions:** a 248 KB buffer object took 1 MB of free memory when the GPU heap was full and had to
  add a region. Make GPU objects at load, while there is room to spare.
- **Read big files straight into their final memory:** a 3.4 MB model read into a temporary copy first needed 6.8 MB
  free.
- **A load fails at its peak, not in the steady state:** a decoded image's 1 MB temporary failed with 1 MB "free". Budget
  each load's largest temporary on top of what is held, and log free memory at the load's worst point, not after it.
- **About a megabyte each** in a 720p title: a third 16-bit colour buffer (1.76 MB), a 1 MB staging ring against 512 KB,
  one map's DXT5 normal maps, a small GPU allocation when the GPU heap is full (a whole new region), four AI players'
  data loaded during the map load (spawn them after it).
- **Xbox Live** takes 180 KB at the first `live::StartSignIn` and keeps it until `live::Shutdown`: 18 KB for the
  sign-in, 45 KB for the presence client, 36 KB for 30 console connections and their waiting packets, 64 KB for the
  quality listeners and lookups, 8 KB for the statistics client and its request buffer, the rest for the matchmaking
  clients and their request buffers. A user's friends list takes 22 KB more from the user's first friends call on. A
  search's, a read's and a leaderboard page's reply live in the title's own buffer. It starts no thread, and
  `live::Update` and the packets between consoles allocate nothing, with a watched friends list as well (counted on
  the build machine; the sizes are the console build's). The friends list and the mute list are files on the hard
  disk: a sign-in reads them (136 KB), and a list that changed is written by the `live::Update` after
  `StopWatchingFriends`, a mute or a sign-in that fetched a new list, which costs that one frame the write and up to
  110 KB of heap for its length.
  Live calls hold the network's lock, which the network's thread needs for every packet: in a sign-in of one user
  the longest hold was 0.32 ms on a 1.6 and 0.31 ms on a 1.4, 0.24 ms with cached tickets, and the network's thread
  waited at most 2 µs for the lock (`GetDiagnostics`: `longestLockHoldMicroseconds`,
  `longestNetworkWaitMicroseconds`); the sign-in took 0.13 to 0.22 s against a service on the local network.
- **Threads:** each costs its stack for as long as it lives. Join or reuse workers instead of keeping idle ones, and give
  a thread that needs a big stack its own size (`SDL_CreateThreadWithStackSize`) instead of raising every thread's.
- **Unwind tables** are kept for code built with exceptions: Kodi's C++ carries 2.1 MB of `.eh_frame`. Code that throws
  nothing builds without `XODK_EXCEPTIONS`.
- **Parsed data stays parsed:** loading a 5 MB XML or JSON document into a DOM costs several times its size while it lives;
  read what is needed and free the document.

### 720p in 64 MB

What the GPU holds at 1280 x 720, and what each choice saves (OpenGL; SDL's renderer has no depth buffer by default):

| Choice | Costs | Saves |
|---|---|---|
| three 32-bit colour buffers (the default) | 10.5 MB | |
| double buffering (`SDL_HINT_VIDEO_DOUBLE_BUFFER` `"1"`) | 7 MB | 3.5 MB |
| 24-bit depth and stencil | 3.5 MB | |
| 16-bit depth, no stencil (`SDL_GL_DEPTH_SIZE` 16, `SDL_GL_STENCIL_SIZE` 0) | 1.75 MB | 1.75 MB |
| DXT textures (`GL_COMPRESSED_RGBA_S3TC_DXT1_EXT`/`DXT5`, or pixels given with that format) | 4 or 8 bits a texel | 4 to 8 times on every texture |

- Textures are usually the most: compress them first (power-of-two sides).
- 16-bit colour halves every colour buffer and the bandwidth (section 2), if the picture allows it.
- `XODK_MEMORY_128MB` does not give the GPU more: it frees the first 64 MB only as far as the heap moves above it.

**A full 3D title at 720p in 64 MB** (the Quake3 port, 1.6 MB left): a 9.8 MB XBE, 25 MB of the engine's own heaps, three
16-bit colour buffers, a 16-bit scene target with Z24S8 depth (the window has none), DXT1 and DXT5 textures at half size,
DXT5 normal maps made at load (about 1 MB a map) and a 512 KB staging ring. The third colour buffer fitted only after
the engine's heap gave up 1 MB.
