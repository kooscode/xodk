# Making titles fast on XODK

What XODK's own titles (the samples, the `neon_alley` tech demo, RedBaboon Remastered, the video player) taught about speed
and memory on the original Xbox: a 733 MHz Pentium III and an NV2A GPU sharing 64 MB. The APIs are in
[`README.md`](README.md); this is what to do with them.

## 1. Measure on a console

- **xemu is not a speed reference.** It draws on the PC's GPU and is mostly bound by its own vertical blank: a scene locked
  at 60 fps in xemu ran at 41 fps on a 1.6 (91K triangles, 325 draws, 24 ms of CPU a frame).
- **Nor a GPU correctness reference:** the NV2A refuses things xemu accepts (section 9), and xemu does not dither, so its
  16-bit screenshots show bands the console does not.
- **Find what bounds the frame first.** Time the CPU's part (building and submitting draws) and the wait for the GPU apart:
  - `gpu::GetPushBufferStatistics()` (`xodk_gpu_get_push_buffer_statistics`): words written and `waitCycles`, the CPU's
    wait for push buffer room. That wait is GPU time, though a title's "submit" timer counts it as CPU.
  - Time in the swap (`SDL_GL_SwapWindow`) waiting for the vertical blank is spare, not cost.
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
- **Fewer buffers:** double buffering instead of the default triple (`SDL_HINT_VIDEO_DOUBLE_BUFFER`); no depth buffer for
  2D titles (`XODK_DEPTH_BUFFER "0"` with SDL's renderer).

## 3. Frame pacing

- **Swap interval 1:** a frame that misses the blank waits for the next. A 21 ms frame alternates 30 and 60 fps, which feels
  worse than a steady 30. Fit under 16.7 ms (16-bit did it for the demo, which felt far more responsive), or use interval 2
  for a steady 30.
- **Swap interval 0** queues the frame for the next blank without waiting or tearing; with every back buffer queued the swap
  still waits.
- **One colour buffer** draws into the buffer on screen: it tears.
- **First uses cost:** the first frame touching a new texture, program or buffer pays its upload and conversion. Touch each
  once behind the loading screen (one title's first big scene took 55 ms until it did).

## 4. The pixel pipeline: use the NV2A's own features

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
  self-shadowing; see `sdk/samples/graphics_opengl/gl_shadow`.
- **Occlusion queries** for halos, lens flares and culling objects behind walls: `GL_QUERY_RESULT_AVAILABLE` never waits, so
  read last frame's answer.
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
- **Compress textures:** DXT1 is a quarter of 16-bit, an eighth of 32-bit (256 x 256 DXT1 is 32 KB). `glTexImage2D` with an
  S3TC internal format compresses on upload, or ship blocks with `glCompressedTexImage2D`. DXT5 for alpha.
- **Power-of-two textures** are swizzled with mipmaps and sample fastest; other sizes are linear, without mipmaps, clamped.
  Mipmap anything minified: faster as well as cleaner.
- **Anisotropic filtering** costs texture reads; leave it off unless a surface needs it.
- **Texture memory** is freed once the GPU has drawn the frames using it; replacing textures every frame churns the GPU heap.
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
