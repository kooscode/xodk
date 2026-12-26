# Video files

`xodk::media::video` (`xodk/media/video.hpp`) plays `.mpg` files.

## Formats

| | Played | Not played |
|---|---|---|
| container | MPEG-1 or MPEG-2 program streams | |
| video | MPEG-1; MPEG-2 main profile 4:2:0, progressive or interlaced (frame and field pictures, shown woven) | MPEG-2 4:2:2 or 4:4:4, scalable MPEG-2 |
| sound | MP1, MP2, MP3 | AC-3, DTS, LPCM |

An unplayable file: `Open` returns `MPEG2_NOT_SUPPORTED` and the debug output names the reason.

## Two ways to use it

- **Full screen with sound, in one call**, timed to the sound.
  - Seeks while it plays through `PlayOptions::control`: stop, seek to or by a time; it is given the position and duration.
- **Decoded frame by frame** and drawn by the title with the GPU's colour conversion.
  - Seeks with `Seek`. A program stream has no index: the place is found from its time stamps in a few reads.
  - Decoding resumes at the next intra picture, within about a group of pictures of the time asked for.

## Frame by frame

| Call | Does |
|---|---|
| `NextFrame` | decodes the next picture: Y, Cb and Cr planes and its time |
| `DrawFrame` | draws a picture into the GPU's render target, converted to RGB on the GPU |
| `DrawFrameToTexture` | draws a picture, converted the same way, into level 0 of an OpenGL texture of the title's, stretched over it; the texture may be larger than the screen |
| `StartSound` | plays the sound on the player's own APU voice, from the start |
| `GetSoundSeconds` | the clock: show a picture once it reaches the picture's time |
| `PauseSound`, `StopSound` | pause or resume the sound and its clock; stop it |
| `Rewind`, `Seek` | start the sound again with the pictures (after a seek, at the first picture `NextFrame` decodes there) |

- **The texture:** a `GL_TEXTURE_2D` or `GL_TEXTURE_RECTANGLE_ARB` with an RGB or RGBA level 0, any size. Made with
  `GL_BGRA` it needs no conversion the first time. Sides that are not powers of two make it linear (one level, clamped),
  so a texture of the picture's own size takes every picture size texel for texel. The picture's top row is the
  texture's first (t = 0). OpenGL's state stays as it was: the bound framebuffer object, viewport, combiners and
  texture stages.
- **Linking:** only a title that calls `DrawFrameToTexture` links OpenGL for it.
- **Feeding the sound:** `NextFrame` and `GetSoundSeconds` keep the sound written ahead; call one of them every frame
  (at least every half second).
- **The clock:** leaves out the silence played while decoding was behind, so the pictures wait for the sound. At the end
  of the video it goes on by the processor's clock, so the last picture still comes due; `Rewind` then loops both.
- `Play` stops a sound `StartSound` started: it plays the sound itself.

Samples: `samples/media/video_player` (full screen), `samples/media/video_on_mesh` (frame by frame, as an OpenGL texture).
