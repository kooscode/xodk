# SDL3 on XODK

SDL3 (`<SDL3/SDL.h>`, with SDL_image, SDL_ttf, SDL_mixer and SDL_net beside it) built from SDL's unchanged source in
`third_party/SDL`, with XODK's Xbox backends from this folder. It is part of `libxodk.a`; titles include `<SDL3/...>` and
need nothing else. The backends use XODK's areas as any engine does, so an SDL4 port is a new `src/engines/sdl4/` beside
this one.

| File | What it holds |
|---|---|
| `video/sdl_video.cpp` | the video driver: one display with the console's modes, one full-screen window at the video mode, on `xodk::graphics::video` |
| `video/sdl_message_box.cpp` | message boxes drawn over the screen, answered with the pad; SDL's gamepads do not see the box's input (`HoldGameControllerReports` in `joystick/`) |
| `video/sdl_screen_keyboard.cpp` | the on-screen keyboard SDL's text input shows, typed on with the pad, a layout for each text input type |
| `video/sdl_toast.cpp` | toasts: a short message over the frame for a few seconds, shown with the `XODK_TOAST` hint |
| `video/sdl_overlay.cpp` | drawing over the screen (SDL's debug font), the frame overlay's layers, and reading the pads for the three above |
| `video/sdl_opengl.cpp` | SDL's OpenGL callbacks (`SDL_GL_CreateContext`, `SDL_GL_SwapWindow`, swap intervals, `SDL_GL_GetProcAddress`) on XODK's OpenGL 1.5 (`src/engines/opengl`) |
| `render/sdl_render_nv2a.cpp` | the NV2A renderer: textures, render targets, geometry and blending through `xodk::graphics::gpu` |
| `audio/sdl_audio.cpp` | the audio driver on the APU (`xodk::audio::apu`): mixed in hardware, mono to 5.1 through the speaker mixbins, sharing the APU with the title's voices; each voice loops over a ring written ahead of where it plays |
| `mixer/sdl_mixer_soundfont.cpp` | SDL_mixer's MIDI decoder on TinySoundFont (`third_party/TinySoundFont`), in the decoder table's FluidSynth entry so SDL_mixer stays unchanged; it reads the SoundFont FluidSynth's properties name, else `D:\soundfont.sf2` |
| `joystick/sdl_joystick.cpp` | Xbox input through `xodk::input` (XID): pads, wheels and arcade sticks as SDL gamepads (analog button pressures as extra axes), the Steel Battalion controller and the DVD remote as joysticks |
| `haptic/sdl_haptic.cpp` | SDL's haptic API on the controllers' rumble motors |
| `filesystem/` | base and preference paths (the preference path is a save in E:\UDATA, `xodk::console::saves`), file operations on the drives, user storage (`SDL_OpenUserStorage`: the save, with E:'s free space as its space remaining), SDL's generic storage with Windows path rules, so `E:\...` is a full path |
| `net/` | SDL_net's BSD socket headers on lwIP, what lwIP lacks (numeric `getnameinfo`, `getifaddrs` from `xodk::network`), and its `NET_Init` that starts the network |
| `thread/`, `time/`, `timer/` | threads, the wall clock and date and time formats, the performance counter |
| `locale/` | the preferred locale, from the console's language and TV standard |
| `sdl_platform_support.cpp` | the Win32 helpers SDL's Windows thread code calls |
| `include/SDL3/SDL_platform_defines.h` | the platform macros titles and the library see, shipped in place of SDL's (below) |
| `include/SDL3/SDL_opengl.h` | SDL's OpenGL header, shipped as XODK's `<GL/gl.h>` (SDL's copy includes `<windows.h>`, which titles do not have) |
| `SDL_build_config.h` | which SDL subsystems and drivers are built (SDL_internal.h includes it by this name) |
| `sdl3.mk`, `sdl3_image.mk`, `sdl3_ttf.mk`, `sdl3_mixer.mk`, `sdl3_net.mk` | the builds of SDL3, SDL_image (built-in formats), SDL_ttf with FreeType, SDL_mixer (built-in decoders and the MIDI decoder) and SDL_net |

## The platform

The console is its own SDL platform, `SDL_PLATFORM_XBOX_ORIGINAL`; `SDL_GetPlatform()` returns `"Xbox"`. Titles are built
for `i686-pc-windows-gnu`, so `_WIN32` is defined and SDL's own `SDL_platform_defines.h` would select
`SDL_PLATFORM_WINDOWS`: Windows-only APIs the library lacks (`SDL_GetDirect3D9AdapterIndex`, `SDL_RegisterApp`, ...),
`SDL_PRIs64` as `"I64d"` (which the C library's printf does not take), and `SDL_main.h` expecting `WinMain`. The SDK ships
this folder's `include/SDL3/SDL_platform_defines.h` instead, and the library is built with it, so both agree:

- `SDL_PLATFORM_XBOX_ORIGINAL` is defined; `SDL_PLATFORM_WINDOWS`, `SDL_PLATFORM_WIN32` and `SDL_PLATFORM_GDK` are not
  (`SDL_PLATFORM_XBOXONE` and `SDL_PLATFORM_XBOXSERIES` are the later consoles, on the GDK).
- `SDL_PRIs64` and friends are the C99 formats (`"lld"`, `"llu"`, ...).
- `SDL_main.h` keeps the title's own `main()`; with `SDL_MAIN_USE_CALLBACKS` it supplies a standard `main()` that enters
  SDL's callbacks.
- The library names the platform through SDL's hook for unlisted platforms (`SDL_PLATFORM_PRIVATE_NAME` in
  `SDL_build_config.h`), so SDL's source stays unchanged.

## The video driver

- **One display, every mode** `xodk::graphics::video::NextMode` gives for the AV pack and settings, at 32, 16 and 15 bits,
  at 60000/1001 Hz and, on a PAL console set to 60 Hz, 50 Hz too. The desktop mode is the current mode. 1.6 consoles were
  seen to mishandle the 15- and 16-bit modes, so SDL's renderer is for the 32-bit ones (640 and 720 x 480, 720p, 1080i;
  720-wide framebuffers use the tile pitch, 0xC00 bytes a line, and are scanned out at it); the window's surface works in
  all of them.
- **One window, always full screen,** at the mode of its size (or 720p for windows at least that large, else 640 x 480).
  `SDL_SetWindowFullscreenMode` (an exclusive mode, left when the window goes) and `SDL_SetWindowSize` (a new desktop mode)
  change the mode; `SDL_SetWindowFullscreen(window, false)` fails. While the GPU shows frames (SDL's renderer, OpenGL ES)
  the mode does not change: the GPU's framebuffers were made for it.
- **The window's surface** is copied to the framebuffer by the CPU: the driver sets `SDL_HINT_FRAMEBUFFER_ACCELERATION` to
  `"0"` at default priority, since SDL's texture framebuffer would hold the GPU and with it the mode.
- **Hints:**

  | Hint | Values | Read |
  |---|---|---|
  | `XODK_VIDEO_MODE` | `"480i"`, `"480p"`, `"720p"`, `"1080i"`, `"WIDTHxHEIGHT"`, with `"@50"`/`"@60"` | when video starts |
  | `XODK_WIDESCREEN` | `"1"`/`"0"` | when video starts |
  | `XODK_FLICKER_FILTER` | `"0"`-`"7"` | when video starts; set after each mode change |
  | `XODK_MESSAGEBOX_TIMEOUT` | milliseconds | by each message box |
  | `XODK_TOAST` | the text | hint callback: each new value shows a toast, then the driver resets it |
  | `XODK_TOAST_DURATION` | milliseconds (3 s by default) | with each toast |
  | `XODK_KEYBOARD_TOGGLE_BUTTON` | `"black"` (default), `"white"`, `"back"`, `"start"`, `"left_thumb"`, `"right_thumb"`, `"none"` | hint callback |

  Video hints are read when the subsystem starts, as the PS2 and Vita ports do. Text input properties:
  `XODK.textinput.url`, `XODK.textinput.ipv4`. The names are plain strings, documented here and in the SDK's
  docs/sdl3.md: XODK adds no SDL headers.
- **Display properties:** `XODK.display.widescreen`, `XODK.display.letterbox`, `XODK.display.interlaced` (the current
  mode), `XODK.display.av_pack`.
- **Message boxes** go through the driver's bootstrap, so they work before `SDL_Init` and without video. They set a 640 x
  480 mode when there is none, draw over the GPU's front buffer (once queued frames are on screen) or the video
  framebuffer, and put back what was under them. Modal: no frame is presented over them.
- **The on-screen keyboard:**
  - drawn after each copy of the window's surface; under SDL's renderer, drawn by the renderer into each presented frame
    (the frame overlay, private to the two: the driver gives the image, the renderer draws it as one textured quad into
    the back buffer just before the frame is queued, with its own cached state); nothing is sent while hidden;
  - when the GPU shows frames without SDL's renderer (OpenGL ES, the title's own drawing), drawn into the frame on screen at
    each event pump;
  - layouts (text, e-mail, web address, number keypad, IPv4 keypad) are tables of keys spanning columns; SDL hands the text
    input properties to `ShowScreenKeyboard` and, while shown, to `SetTextInputProperties`;
  - while shown it takes the pads' reports through `xodk::input::xid` and holds them back from the joystick driver
    (`HoldGameControllerReports`, so a report between the two reads does not reach both): SDL's gamepads see no new input;
  - its toggle button (BLACK by default) hides and shows it while text input stays active (`PressScreenKeyboardToggle` in
    `video/sdl_video.h`, which the test also calls). Hidden, it watches the toggle with `xid::PeekReport` (copies the
    newest report without taking it), so the joystick driver still gets every report; the driver's pump runs before SDL's
    joystick update, so the press that shows it again is taken first. Buttons held as it hides are taken until let go.
- **Toasts** are the frame overlay's second layer (over the keyboard): one textured quad per layer that shows something.
  When a toast's time is up it is left out of the next frame, or the window's surface is copied again.
- **Tests:** `tests/sdl_video`: display and modes, 100 windows, each mode and back, hints, message boxes, the keyboard read
  from the frame on screen after each present with vsync 0 and 1 and through a render target, each layout's pixels, the
  toggle's hint and press, the pads' reports left to SDL while the keyboard is hidden, toasts over the surface and in
  presented frames; with pad presses from xemu_screenshot.py's steps, the toggle and the title's gamepad input around it.

## The NV2A renderer's GPU handles (interop with `xodk::graphics`)

A title can mix SDL's renderer with its own `xodk::graphics::gpu` drawing (a vertex program or combiner effect on an SDL
texture). The renderer publishes SDL properties for it, in the pattern of `SDL_PROP_RENDERER_D3D12_DEVICE_POINTER`, named in
the `XODK.` namespace.

On the renderer (`SDL_GetRendererProperties`):

| Property | Type | What it holds |
|---|---|---|
| `XODK.renderer.gpu_state_owner` | pointer | the renderer's `const xodk::graphics::gpu::StateOwner *`, the owner it passes to `gpu::ClaimState` |
| `XODK.renderer.gpu_surface_format` | number | the back buffer's `NV097_SET_SURFACE_FORMAT_COLOR_LE_*` format |

On each texture (`SDL_GetTextureProperties`), set at creation and valid until it is destroyed:

| Property | Type | What it holds |
|---|---|---|
| `XODK.texture.gpu_memory` | pointer | the texels in GPU memory (from `gpu::AllocateMemory`; write-combined, never read it with the CPU) |
| `XODK.texture.gpu_address` | number | their physical address, what `SetTextureOffset` and `RenderTarget` take (`gpu::PhysicalAddressOf`) |
| `XODK.texture.gpu_format` | number | the `gpu::TextureFormat` the renderer samples it with |
| `XODK.texture.gpu_pitch` | number | bytes from one row to the next (linear textures) |
| `XODK.texture.gpu_swizzled` | boolean | whether the texels are swizzled (static power-of-two textures) rather than linear |
| `XODK.texture.gpu_surface_format` | number | render-target textures only: the `NV097_SET_SURFACE_FORMAT_COLOR_LE_*` format to draw into it with |
| `XODK.texture.gpu_palette_address` | number | `SDL_PIXELFORMAT_INDEX8` textures only: the physical address of the 256-entry A8R8G8B8 palette |

- A streaming texture written whole (`SDL_UpdateTexture` of all of it, or a whole-texture lock) while the GPU may still read
  it moves to new GPU memory, so the CPU never waits; its `gpu_memory` and `gpu_address` change with it.
- **Ordering:** `SDL_FlushRenderer(renderer)` sends everything SDL queued; the title's work then goes in after it (claiming
  the 3D state with its own `gpu::StateOwner`) on the same push buffer, so each sees what the other drew. The renderer's
  next batch claims the state back and sends all its state again (render target, viewport and scissor, combiners, texture
  stage, vertex formats and offsets, transform mode, blending). A title changing 3D state without a `StateOwner` calls
  `gpu::InvalidateState()` before SDL draws again.

## What the NV2A renderer does

- **Vsync** (`SDL_SetRenderVSync`): frames never tear. 0 waits for a blank only while every back buffer is queued or the
  next one is still on screen; 1 also waits until the frame is on screen; N (up to 8) shows each frame N blanks after the
  last; adaptive (-1) runs as 1 and `SDL_GetRenderVSync` reports 1 after the next present. With one colour buffer the
  renderer draws into the frame on screen and each present waits for a blank.
- **Framebuffers:** hints read when the renderer starts the GPU (the first GPU client to start it chooses):
  `XODK_FRAMEBUFFERS` (`"1"`, `"2"` or `"3"` colour buffers), `XODK_DEPTH_BUFFER` (`"0"` or `"1"`: a depth-stencil buffer;
  the renderer draws no depth, a title drawing with depth beside it needs one). Defaults: three and none (10.5 MiB at
  720p, 4.0 MiB at 720 x 480, 3.5 MiB at 640 x 480), except at 1080i: two and none (15.8 MiB).
  `xodk::graphics::gpu::GetFramebufferBytes` reports what they take.
- **Memory:** textures, palettes and vertices are in the GPU heap (`gpu::AllocateMemory`). Vertices go to 128 KB blocks
  reused once the GPU has passed their fence; the arena grows by more blocks (or a larger one for a larger draw), so no
  draw is dropped. Memory is freed after the fence of the last batch that used it.
- **Texture formats:** ARGB8888, XRGB8888, RGBA8888, ABGR8888, BGRA8888, RGB565, ARGB4444, ARGB1555, XRGB1555, INDEX8
  (hardware palettes through SDL's palette hooks; always swizzled, padded to a power of two), YUY2 and UYVY (converted by
  the GPU for BT.601 limited range, SDL's YUV default, with CONTROL0's YCbCr conversion on for those draws, since the NV2A
  samples them raw without it; by the CPU for other colour spaces). NV12, NV21 and IYUV go through SDL's converter. SDL
  3.4 has no alpha-only format.
- **Blend modes:** SDL's seven, and custom modes (`SDL_ComposeCustomBlendMode`) with any factors and add, subtract, reverse
  subtract, minimum and maximum, for colour and alpha. The NV2A has one factor pair and one operation: when alpha's differ
  from colour's and the target keeps alpha (an ARGB8888 texture), the draw runs twice, colour then alpha. The back buffer
  keeps no alpha (it reads back opaque), so draws to it run once.
- **Output colour space:** sRGB only; asking for linear (`SDL_PROP_RENDERER_CREATE_OUTPUT_COLORSPACE_NUMBER`) is refused,
  as on SDL's other console renderers.
- **Scale modes:** nearest, linear, and pixel art as SDL's shaders draw it (texture shader BUMPENVMAP with a correction
  table on stage 0).
- **Colour scale** (`SDL_SetRenderColorScale`) up to 4, through the combiner's output shift.
- **Also:** render targets in RGB565, XRGB8888 and ARGB8888; `SDL_RenderReadPixels`; `GetOutputSize`; destroy and create
  again (`tests/sdl_render` does it 100 times and checks both heaps; `tests/sdl_render_modes` checks 720 x 480, the
  framebuffer hints and 1080i's defaults).
