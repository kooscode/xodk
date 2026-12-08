# Making titles fast on XODK

What XODK's own titles (the samples, the `neon_alley` tech demo, RedBaboon Remastered, the video player) taught about speed
and memory on the original Xbox: a 733 MHz Pentium III and an NV2A GPU sharing 64 MB. The APIs are in
[`README.md`](README.md); this is what to do with them.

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
- Log a line per frame (frame time, CPU time, GPU wait, triangles, draws, push buffer bytes) and a slow-frame report naming
  the part that took the time; read them from the serial or debugger output.

## 2. Memory bandwidth: 16-bit colour first

Colour, depth, textures, vertices and the CPU share one 64 MB bus. Blending and overdraw (particles, fog layers, glows,
reflections, multisampling) wait on it more than on anything else.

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
- **Fewer buffers:** double buffering instead of the default triple (`SDL_HINT_VIDEO_DOUBLE_BUFFER`); no depth buffer for
  2D titles (`XODK_DEPTH_BUFFER "0"` with SDL's renderer).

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
    are there when it returns: 0.2 s with nothing plugged in, up to 1.5 s with pads behind hubs. Called first, that is
    black screen.
  - **One swap is enough:** the frame swapped stays on screen while the CPU works without swapping again (a 1.6 kept a
    single swapped frame up through 8 s of busy CPU).
- **Swap interval 1:** a frame that misses the blank waits for the next. A 21 ms frame alternates 30 and 60 fps, which feels
  worse than a steady 30. Fit under 16.7 ms (16-bit did it for the demo, which felt far more responsive), or use interval 2
  for a steady 30.
- **Swap interval 0** queues the frame for the next blank without waiting or tearing; with every back buffer queued the swap
  still waits.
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
  cost (several textures, long combiner setups), and draw the sky or backdrop last.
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

## 5. Submitting draws: the CPU side of the GPU

XODK's OpenGL sends only changed state, so a draw costs mostly what changed since the last. `tests/gl_draw_cost` in XODK's
source tree: 8.7 to 26 microseconds a draw on a 1.6.

| Change | Words sent |
|---|---|
| nothing (plus its indices) | 8 |
| a matrix (the transform group) | 57 |
| `glBindTexture` (that unit's stage) | about 18 |
| combiner constants only | 21 |
| any other combiner call, or `glTexEnv` (whole setup rebuilt) | about 110 |

- **Sort by state.** `glBindTexture` rebuilds the combiners only when the texture differs in target, base format, depth
  compare or (linear textures) size.
- **Vertex program constants:** only changed registers are sent; switching between a few resident programs reloads nothing.
- **Buffer objects** are read in place; client arrays are copied into the staging ring every draw (about twice the cost for
  a small mesh). Display lists keep vertices in GPU memory too. Use buffer objects for anything not changing every frame.
- **`glBegin`/`glEnd` costs about 3 microseconds a vertex** on a 1.6: draw anything over a few dozen vertices from arrays.
- **Vertex attributes the NV2A reads in place:** floats, and bytes or shorts in groups of 4 (colours as 4 bytes).
  A 3-byte attribute (a `GL_UNSIGNED_BYTE` colour of size 3, say) is converted on the CPU at every draw: about 20 ms
  a frame for one city's secondary colours on a 1.6 (Second Reality Remastered), gone once stored as 4 bytes or floats.
- **Indices always go into the push buffer** (no index fetch on the NV2A), two bytes each. Use 16-bit indices (copied as
  they are) with `glDrawRangeElements` or an element array buffer, so the range is not scanned.
- **Fewer, larger draws:** merge static geometry by material. RedBaboon went from 41 to a locked 60 fps on a 1.6 by baking
  static meshes' lighting, an unlit fast path, cheaper vertex programs, culling in chunks of about 1 000 triangles and
  terrain LOD.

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
- **Power-of-two textures** are swizzled with mipmaps and sample fastest; other sizes are linear, without mipmaps, clamped.
  Mipmap anything minified: faster as well as cleaner.
- **Anisotropic filtering** costs texture reads; leave it off unless a surface needs it.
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
- **Watch libm in inner loops:** one title made 14 million libm calls at load; inline approximations cut that to 0.16
  million, and most of the load time with it. Use `float` and the `f` functions (`sinf`, `sqrtf`), not `double`.
- **Load on a thread:** build or read content on a worker while the main thread draws a 60 fps loading screen and turns
  finished data into textures (`sdk/samples/system/threads`). The demo's loading screen appears at once.
- **Size and start-up:** exceptions cost nothing until thrown, but `<iostream>`, `std::format` and SDL's full start-up cost
  XBE size and start-up time ([`docs/porting.md`](docs/porting.md), "Title size"). A title calling `SDL_Init` links all SDL subsystems (about
  950 KB); at run time start only those it uses.
- **Worker threads need the main thread to sleep:** a lower-priority loader thread got no processor time at all while the
  main thread drew frame after frame. Sleep until shortly before the vertical blank (a few ms) while background work is
  queued, or give the worker the same priority.
- **Stack:** the main thread has 256 KB, every other thread 128 KB (`XODK_THREAD_STACK_SIZE`); ports with large stack
  buffers need more ([`docs/porting.md`](docs/porting.md)).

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

## 10. Audio and video: free on the CPU when the hardware does them

- **APU voices** mix, pitch, envelope and position sounds (HRTF 3D) in hardware: use voices (`xodk::audio::apu`, or
  SDL_mixer on SDL's audio), not CPU mixing.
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
  (Kodi runs with 512 KB): `SDL_SetHint("XODK_GL_STAGING_BYTES", "524288")` before creating the context.
- **Threads:** each costs its stack for as long as it lives. Join or reuse workers instead of keeping idle ones, and give
  a thread that needs a big stack its own size (`SDL_CreateThreadWithStackSize`) instead of raising every thread's.
- **Unwind tables** are kept for code built with exceptions: Kodi's C++ carries 2.1 MB of `.eh_frame`. Code that throws
  nothing builds without `XODK_EXCEPTIONS`.
- **Parsed data stays parsed:** loading a 5 MB XML or JSON document into a DOM costs several times its size while it lives;
  read what is needed and free the document.

### 720p at 32 bits in 64 MB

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
