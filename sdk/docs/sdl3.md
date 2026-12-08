# SDL3 on the console

SDL 3.4 with XODK's video, NV2A renderer, audio, gamepad, thread and file backends, plus SDL_image, SDL_ttf, SDL_mixer and
SDL_net. XODK adds no SDL headers: its properties and hints are plain strings, listed here.

## Display and modes

- One display (the video output) and one window, always full screen at the video mode's size.
- `SDL_GetFullscreenDisplayModes` lists every mode the AV pack and the console's video settings allow:
  - 640 x 480, 720 x 480, 480p, 720p, 1080i;
  - each at 32, 16 and 15 bits a pixel;
  - at 59.94 Hz, and on PAL consoles 50 Hz.
- The window's size picks the mode when it is made; `SDL_SetWindowFullscreenMode` and `SDL_SetWindowSize` change it.
- **The mode cannot change while the GPU shows frames** (SDL's renderer, an OpenGL context): destroy it, change the size,
  make a new one. `SDL_SetWindowSize` returns true even then; the window keeps its old size, and `SDL_SyncWindow` returns
  false with the reason in `SDL_GetError()`.
- Display properties (`SDL_GetDisplayProperties`): `XODK.display.widescreen`, `XODK.display.letterbox`,
  `XODK.display.interlaced` (booleans), `XODK.display.av_pack` (a string).

## Hints

Set with `SDL_SetHint` before `SDL_Init`, except where noted.

| Hint | Values | Does |
|---|---|---|
| `XODK_VIDEO_MODE` | `"480i"`, `"480p"`, `"720p"`, `"1080i"`, `"720x480"`, with `"@50"` or `"@60"` | one mode for every window |
| `XODK_WIDESCREEN` | `"1"`, `"0"` | replaces the console's widescreen setting in the display's properties |
| `XODK_FLICKER_FILTER` | `"0"` to `"7"` | the TV encoder's flicker filter |
| `XODK_MESSAGEBOX_TIMEOUT` | milliseconds | answers an unanswered message box with its escape button |
| `XODK_FRAMEBUFFERS` | `"1"`, `"2"`, `"3"` | colour buffers: draw into the frame on screen, double or triple buffering (read when the renderer starts the GPU) |
| `XODK_DEPTH_BUFFER` | `"0"`, `"1"` | a depth-stencil buffer (read when the renderer starts the GPU) |
| `XODK_TOAST`, `XODK_TOAST_DURATION` | text; milliseconds | a toast (below); any time |
| `XODK_KEYBOARD_TOGGLE_BUTTON` | see the keyboard (below) | any time |

- Without `XODK_FRAMEBUFFERS` and `XODK_DEPTH_BUFFER` the renderer takes three colour buffers and no depth-stencil buffer
  (it draws no depth): 3.5 MiB at 640 x 480, 10.5 MiB at 720p; at 1080i two colour buffers (15.8 MiB). A title drawing
  with depth beside the renderer sets `XODK_DEPTH_BUFFER` to `"1"`.
- Titles that drive the GPU themselves set the same with `gpu::SetFramebufferCount` and `gpu::SetDepthBufferEnabled`
  before `gpu::Initialize`; `gpu::GetFramebufferBytes` gives the memory taken.

## Message boxes

- `SDL_ShowMessageBox`, `SDL_ShowSimpleMessageBox` and SDL's assertion prompt draw over the screen.
- Any pad answers: the D-pad chooses, A presses, B presses the escape button.
- The box keeps its input: the answering press, and any button still held when it closes, reach SDL's gamepads only after
  being let go and pressed again. A button let go while the box was up is let go for SDL too.

## On-screen keyboard (text input)

- `SDL_StartTextInput` shows it over the bottom of the screen; over the top when the area from `SDL_SetTextInputArea` is
  in the bottom half. `SDL_StopTextInput` hides it.
- Keys: D-pad moves, A types (`SDL_EVENT_TEXT_INPUT`), B backspace, X space, Y shift, START enter, triggers the arrow keys.
- The toggle button (BLACK by default) hides and shows it while text input stays active (`SDL_EVENT_SCREEN_KEYBOARD_HIDDEN`,
  `SDL_EVENT_SCREEN_KEYBOARD_SHOWN`), so the player can see the whole screen. Without active text input it is an
  ordinary button.
- BACK hides it as a cancel; to end text input with it, call `SDL_StopTextInput` on the hidden event.
- While shown it takes the pads' input: gamepads report nothing new. While hidden it watches only the toggle.
- Presses that hide it are kept from the gamepads until let go; so normally is the press that shows it again (taken in the
  event pump before SDL updates the joysticks; a title that calls `SDL_UpdateJoysticks` itself may see it).
- `XODK_KEYBOARD_TOGGLE_BUTTON`: `"black"` (default), `"white"`, `"back"`, `"start"` (then it hides the keyboard instead
  of pressing enter), `"left_thumb"`, `"right_thumb"`, or `"none"` (the title shows and hides it itself). The keyboard's
  button line names the toggle.
- Layout follows `SDL_PROP_TEXTINPUT_TYPE_NUMBER` given to `SDL_StartTextInputWithProperties`, also when it changes while shown:

  | Type | Layout |
  |---|---|
  | text, names, passwords | letters and digits |
  | e-mail addresses, user names | @ . _ - beside the letters, ".com" |
  | numbers, PINs | a keypad of digits |
  | text with `XODK.textinput.url` (boolean) | : / . - beside the letters, "https://", ".com" |
  | a number type with `XODK.textinput.ipv4` (boolean) | a keypad with a dot |

- X types a dot on the address and IPv4 layouts. `SDL_CAPITALIZE_LETTERS` starts it shifted.
- It shows no copy of the text, so a password is on screen only as the title draws it.

## Toasts

- `SDL_SetHint("XODK_TOAST", "Saved")` shows a one-line message near the top of the screen (the bottom while the
  keyboard is at the top) for `XODK_TOAST_DURATION` milliseconds (default 3000).
- Drawn over every frame SDL's renderer presents and over the window's surface; needs no answer; the title keeps running.
- A new toast replaces the shown one. The driver resets the hint once taken, so the same text can be shown again.
- SDL 3.4 has no notification call, hence the hint. Message boxes stay modal.

## The renderer and your own GPU code

- The default renderer is `xodk_nv2a`, drawing with the NV2A. SDL's software renderer is there for `SDL_CreateSoftwareRenderer`.
- It draws textured, blended sprites: right for menus and simple 2D. A 2D title that wants light, glow, distortion or
  bloom draws with OpenGL in an orthographic projection, where the register combiners, texture shaders and render
  targets are ([`effects.md`](effects.md)).
- It publishes its GPU handles as properties, so SDL drawing mixes with `xodk::graphics::gpu` code:

| Property | On | Type | Holds |
|---|---|---|---|
| `XODK.renderer.gpu_state_owner` | renderer | pointer | the renderer's `const xodk::graphics::gpu::StateOwner *` |
| `XODK.renderer.gpu_surface_format` | renderer | number | the back buffer's `NV097_SET_SURFACE_FORMAT_COLOR_LE_*` format |
| `XODK.texture.gpu_memory` | texture | pointer | the texels in GPU memory (write-combined: write, never read) |
| `XODK.texture.gpu_address` | texture | number | their physical address, for `SetTextureOffset` and `gpu::RenderTarget` |
| `XODK.texture.gpu_format` | texture | number | the `gpu::TextureFormat` the renderer samples it with |
| `XODK.texture.gpu_pitch` | texture | number | bytes from one row to the next |
| `XODK.texture.gpu_swizzled` | texture | boolean | swizzled (static power-of-two textures) or linear |
| `XODK.texture.gpu_surface_format` | render-target texture | number | the `NV097_SET_SURFACE_FORMAT_COLOR_LE_*` format to draw into it with |
| `XODK.texture.gpu_palette_address` | `INDEX8` texture | number | the physical address of its 256 A8R8G8B8 palette colours |

- Before your own GPU work: `SDL_FlushRenderer(renderer)`, then claim the 3D engine with your own `gpu::StateOwner`
  (`gpu::ClaimState`). SDL's next drawing sends all its state again.
- A streaming texture written whole while the GPU may still read it moves to new memory: read its properties again after
  `SDL_UpdateTexture` or `SDL_LockTexture`.
- SDL's OpenGL renderer (`"opengl"`, by name) runs on XODK's OpenGL, linked only when the title calls `SDL_GL_*` or OpenGL.
  A title that names the renderer and calls neither sets `XODK_SDL_OPENGL := yes`; otherwise `SDL_CreateRenderer` fails
  and `SDL_GetError` says so.

## SDL_image, SDL_mixer, SDL_net

Built with only the code in their own trees: nothing else needs linking. SDL_ttf is there too.

- **SDL_image**
  - Loads PNG, JPEG, BMP, ICO, CUR, ANI, GIF, QOI, TGA, SVG, XPM, PCX, LBM, PNM, XCF, XV.
  - Saves PNG, JPEG, BMP, ICO, CUR, ANI, GIF, TGA.
  - Not built: AVIF, JPEG XL, TIFF, WebP.
- **SDL_mixer**
  - Decodes WAV, AIFF, AU, VOC, raw PCM, FLAC, MP3, Ogg Vorbis and MIDI; plays through SDL's audio (the APU).
  - Not built: Opus, WavPack, tracker modules, chiptune formats.
  - MIDI (Standard MIDI files, RIFF MIDI) is synthesised by TinySoundFont, decoder `TINYSOUNDFONT`, with a SoundFont
    (`.sf2`) the title supplies.
  - Name the SoundFont when loading the MIDI file with `MIX_LoadAudioWithProperties` (SDL_mixer's own names, from its
    FluidSynth decoder):
    - `"SDL_mixer.decoder.fluidsynth.soundfont_path"` (string, e.g. `D:\assets\font.sf2`), or
    - `"SDL_mixer.decoder.fluidsynth.soundfont_iostream"` (an `SDL_IOStream`, closed by the load when
      `MIX_PROP_AUDIO_LOAD_CLOSEIO_BOOLEAN` is set).
  - Without either it reads `D:\soundfont.sf2`.
  - The MIDI file loads without a SoundFont, but setting it on a track then fails; `SDL_GetError` names the missing or
    invalid SoundFont.
  - The SoundFont is read once per loaded audio and shared by its tracks. Sample: `samples/audio/audio_midi`.
- **SDL_net**
  - Runs on XODK's network. `NET_Init` starts it with the console's settings (as `xodk::network::Initialize(nullptr)`,
    waiting up to 10 s for DHCP) unless the title started it already; start it first for other settings.
  - `localhost` and `127.0.0.1` reach the title itself.
  - `NET_GetLocalAddresses` is IPv4 only; no notice when the address changes.
