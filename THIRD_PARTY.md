# Third-party code in XODK

XODK's own code is MIT (`LICENSE`, with its copyright holders). This file lists everything else in the tree: where it comes from, at which
version, under which licence, and what it is linked into. Code that ends up in a title is marked **title**; host tools
that only run on the build machine are marked **host**. All **title** code is inside the SDK's `lib/` (libxodk.a and
the standard libraries); of the third-party headers, only SDL3's, SDL_image's, SDL_ttf's, SDL_mixer's and SDL_net's, and
zlib's, libpng's, libjpeg-turbo's and FreeType's (the bundled libraries, sdk/docs/porting.md), ship for titles to include.

The SDK ships each component's own licence and copyright notice in `LICENSES/third_party/`, and the licence texts in
`LICENSES/`.

For OXOS (GPLv2), whose apps link XODK: every **title** component must be GPLv2-compatible. The exceptions still open are
marked **open** below.

## Upstream libraries (pinned submodules or unchanged copies in `third_party/`)

| Component | Version | Licence | Use | Notes |
|---|---|---|---|---|
| picolibc | 1.8.12 (`third_party/picolibc`) | BSD-2/3-Clause and similar permissive (`COPYING.picolibc`) | title | The C library; XODK's runtime layer is in `src/runtime/c` |
| LLVM libc++, libc++abi, libunwind, compiler-rt builtins | 21.1.8 (`make fetch` tarball, SHA-256 in `make/llvm_runtimes.mk`) | Apache-2.0 WITH LLVM-exception | title | The exception allows combination with GPLv2 code |
| Doug Lea's malloc | 2.8.6 (`third_party/dlmalloc`, unchanged) | CC0-1.0 | title | Configured by compiler flags (`make/dlmalloc.mk`), no patch |
| lwIP | kooscode fork 119e3cb (`third_party/lwip`) | BSD-3-Clause | title | XODK's port is `src/network/lwip_port` |
| libusbohci | XboxDev 6a0c5fe (`third_party/libusbohci`, unchanged) | Apache-2.0 | title | **open**: plain Apache-2.0 is not GPLv2-compatible |
| SDL | release-3.4.20 (`third_party/SDL`) | Zlib | title | XODK's backends are in `src/engines/sdl3` (`LICENSES/sdl_backends.txt`) |
| SDL_image | 3.4.8 (`third_party/SDL_image`) | Zlib | title | Only its built-in codecs (`src/engines/sdl3/sdl3_image.mk`), each with its own licence below |
| SDL_image's built-in codecs | as bundled in SDL_image 3.4.8 | stb_image (JPEG loading): MIT or public domain; tiny_jpeg (JPEG saving): public domain; nanosvg and nanosvgrast (SVG): Zlib; qoi.h (QOI): MIT; the BMP/ICO/CUR/ANI, GIF, TGA, PNG, XPM, PCX, LBM, PNM, XCF and XV code: Zlib (SDL_image's own) | title | |
| SDL_ttf | 3.2.2 (`third_party/SDL_ttf`) | Zlib | title | |
| SDL_mixer | release-3.2.4 (`third_party/SDL_mixer`) | Zlib | title | Only its built-in decoders (`src/engines/sdl3/sdl3_mixer.mk`); libgme and FluidSynth (LGPL) and TiMidity are not built; MIDI goes through TinySoundFont |
| TinySoundFont | a3621a1 (`third_party/TinySoundFont`) | `tsf.h`: MIT; `tml.h`: Zlib (`LICENSE` and the headers' own notices) | title | SDL_mixer's MIDI decoder, `src/engines/sdl3/mixer/sdl_mixer_soundfont.cpp` (XODK, MIT) |
| SDL_mixer's built-in decoders | as bundled in SDL_mixer 3.2.4 | dr_flac and dr_mp3: public domain (Unlicense) or MIT-0; stb_vorbis: public domain or MIT; the WAV, AIFF, AU, VOC and raw code: Zlib (SDL_mixer's own) | title | |
| pl_mpeg | c871f2b (`third_party/pl_mpeg`) | MIT (its header's SPDX line and author; shipped as `LICENSES/third_party/pl_mpeg.txt`) | title | The MPEG program stream demultiplexer and MPEG-1 Layer II decoder of `xodk::media::video` (`src/media/media.mk`); its `plm_` names are private inside libxodk.a. XODK's MPEG video decoder (`src/media/video/mpeg_video_decoder.cpp`, `video_code_tables.cpp`, `inverse_transform.cpp`) is pl_mpeg's video decoder copied and restructured, under its MIT licence with its author's copyright; `tests/video_playback` and `tests/video_decoder_host` build pl_mpeg itself as the reference it is checked against. The same area decodes the other MPEG audio layers with SDL_mixer's dr_mp3 (above), static inside `src/media/video/audio_decoder.cpp` |
| Mbed TLS | 3.6.8 LTS (`third_party/mbedtls`, unchanged) | Apache-2.0 OR GPL-2.0-or-later (dual; its `LICENSE`) | title | XODK's TLS (`src/network/tls`) and the crypto area (`src/crypto`: hashes, DES, big numbers, RSA), built with plain make and XODK's configuration (`make/mbedtls`); its headers stay private. Under the dual licence each user picks one: MIT titles may take it under Apache-2.0; OXOS and other GPLv2 code take it under GPL-2.0-or-later, since plain Apache-2.0 is not GPLv2-compatible |
| Mozilla's root certificates | curl's extraction of Mozilla's `certdata.txt` as of 2026-11-05 (`third_party/ca_certificates/cacert.pem`, SHA-256 427c0642...7285, from curl.se/ca/cacert.pem) | MPL-2.0 (`LICENSES/MPL-2.0.txt`) | data | Not compiled into any code: shipped as the data file `share/certificates/mozilla_ca_bundle.pem`, which a title puts on its disc as it is (`XODK_CA_BUNDLE = yes`), so MPL-2.0 covers only that file. A title that ships it passes it on unmodified with its notice |
| SDL_net | release-3.2.0 (`third_party/SDL_net`) | Zlib | title | On lwIP's sockets through `src/engines/sdl3/net` (XODK, MIT) |
| FreeType | 9973564 (`third_party/freetype`) | FTL or GPL-2.0 (dual) | title | Used under the FTL, by SDL_ttf and titles. Public headers ship (not `internal/`) |
| zlib | 1.3.1 (`third_party/zlib`) | Zlib | title | Headers ship (`zconf.h` with `HAVE_UNISTD_H` set, as the library is built) |
| minizip | as bundled in zlib 1.3.1 (`third_party/zlib/contrib/minizip`, unchanged) | Zlib (its headers' notice) | title | The zip reader and writer of `xodk::runtime::files::zip` (`make/minizip.mk`), without encryption; not a public header, its names are private inside libxodk.a |
| libpng | 1.6.37 (`third_party/libpng`) | libpng licence | title | Old pin; to update. Headers ship |
| libjpeg-turbo | 2.0.4 (`third_party/libjpeg-turbo`) | IJG + BSD-3-Clause + Zlib | title | Old pin; to update. Headers ship |
| cglm | 0.9.6 (`third_party/cglm`) | MIT | title | 3D maths inside `xodk::math` and OpenGL; not a public header |
| yyjson | 0.13.0 (`third_party/yyjson`, unchanged) | MIT | title | The parser and writer of `xodk::runtime::files::json` (`make/yyjson.mk`); not a public header, its `yyjson_` names are private inside libxodk.a |
| stb | 6b5799b (`third_party/stb`) | MIT or public domain | title, host | stb_dxt: DXT compression (`src/graphics/image/block_compression.cpp`, for `image::Compress` and the OpenGL core's S3TC compression on upload); stb_image: image loading. On the build machine, `tools/texture_compressor` reads pictures with stb_image and compresses them with stb_dxt |
| arena | 30a1d31 (`third_party/arena`) | CC0-1.0 | none | Not built since the OpenGL core replaced the OpenGL ES engine; to be removed |
| Mesa's `GL/gl.h` | as in libglvnd 1.7 (`src/engines/opengl/include/GL/gl.h`) | MIT | title | The OpenGL 1.5 header; XODK sets `APIENTRY` and `GL_GLEXT_PROTOTYPES` at the two places marked `XODK:` |
| Khronos `GL/glext.h` | 20220530 (`src/engines/opengl/include/GL/glext.h`, unchanged) | MIT | title | The extension header `<GL/gl.h>` includes |
| extract-xiso | 3f5b62c (`third_party/extract-xiso`) | BSD-style (`LICENSE.TXT`) | host | Builds `make iso` images |
| nanosvg, nanosvgrast, stb_image_write | as bundled in SDL_image 3.4.8 and stb 6b5799b | Zlib; MIT or public domain | host | `tools/svg_to_png` draws XODK Dash's logo into PNG files (`make dash_logo`) |

## Code XODK took over and rewrote

These came into XODK and are now XODK code in C++23; their authors stay in the SPDX lines.

| Origin | Licence | Now |
|---|---|---|
| XboxDev/nxdk (kooscode `oxos` 65c9816): Win32 subset, kernel headers, pbkit, hal | MIT (CC0 for a few files) | `src/runtime`, `src/console`, `src/title`, `src/debug`, `src/graphics/gpu`, `src/graphics/video` |
| XboxDev/nxdk's samples (same commit): hello, led, usb, gamma and gamma-fade, winapi_drivelist and winapi_filefind, httpd and httpd_bsd, triangle, mesh | MIT, nxdk's project licence (`LICENSES/MIT.txt` in nxdk); the sample files carry no notice of their own, and XODK takes them as nxdk's. XODK's rewrites credit the authors nxdk's git history names | rewritten as the samples `hello`, `led`, `usb`, `gamma`, `files`, `http_server`, `gpu_triangle` and `gpu_mesh` (each one's README.md) |
| nxdk-pdclib's Xbox layer (kooscode 2f63a15) | MIT / CC0 | `src/runtime/c` (pdclib itself is replaced by picolibc) |
| Ryzee119/nxdk-sdl3 (11aeba8): SDL backends, and its example | MIT / Zlib | `src/engines/sdl3`; the example is `tests/sdl_renderer_compare` |
| Ryzee119/nxdk-gles11 (5a726e6): OpenGL ES 1.1 | MIT | replaced by the OpenGL core (`src/engines/opengl`, ES 1.1 as aliases) |
| Ryzee119/nxdk-audio (fc2deca): APU driver, and its examples midi_player, stream_test and spatial_test | MIT | `src/audio/apu`; the examples rewritten as the samples `audio_midi`, `audio_stream` and `audio_spatial` |
| dracc/xgu, Ryzee119's copy (9cac8b0): NV2A method builder | MIT | merged into `src/graphics/gpu/push_buffer.hpp` / `.h` |
| Mesa nouveau (nv10_state_tnl.c, Francisco Jerez): spot light coefficients | MIT | `src/graphics/gpu/lighting_curves.cpp` |
| Mesa nouveau: texture swizzling | MIT | `src/graphics/gpu/swizzle` |
| OXOS (kooscode/oxos, its maintainer's own code, released under MIT for XODK): oxos_isonator and the ISO launcher | MIT | `tools/xodk/isonator.py` (`xodk isonator`), `sdk/tools/isonator`, `src/title/disc_images.cpp`. The virtual disc device's control codes and request layout are an interface, used for compatibility only, no code taken: the codes and `\Device\CdRom1` of NKPatcher's virtual drive (rmenhal, GPL-2.0), and the 0x4C-byte request Hermes (Team Resurgent, GPL-3.0) sends |
| Voxel9/xbox-xgu-examples (80a98aa): bumpenv_ripple | CC0-1.0 | `sdk/samples/graphics_gpu/gpu_bumpenv_ripple`, its Cg and nvparse shaders rewritten as vs.1.1 and ps.1.1 text; the repository's LGPL `common/swizzle.*` was not taken (XODK's own swizzle is used) |

Removed on the way in, and not to come back:
- QEMU/xemu register headers under LGPL-2.1 (xgu's `nv2a_regs.h`, nxdk-audio's `audio_apu_regs.h`): replaced by fresh MIT
  headers written from hardware facts.
- nxdk's NIC register header, laid out like Linux's GPL forcedeth.c: replaced by a fresh MIT `src/network/nic/nic_registers.h`.
- An SDL software-render swizzle file under LGPL-2.1: replaced by the MIT Mesa-derived one.
- xgu's D3D lighting helpers, reverse-engineered from a retail title (clean-room rule): dropped; the Mesa-derived OpenGL
  equivalents remain.
- ps2sdk's math3d (AFL-2.0) in the gpu_mesh sample: replaced by cglm.
- The audio_midi sample's first SoundFont, "8MBGMGS (unofficial)" by E-mu/Creative with GS presets added by Caed, which
  nxdk-audio's example credits as CC-BY-3.0 after musical-artifacts.com, though its sounds are E-mu/Creative's: replaced by
  TimGM6mb.

## Data

| Data | Licence | Use |
|---|---|---|
| unscii-16 font (debug screen) | Public domain | title |
| Modern DOS fonts, version 20190101.02, by Jayvee Enaguas (HarvettFox96): 8x8, 8x14, 8x16, 9x14 and 9x16 TTFs, unchanged, in `third_party/modern_dos/` (from https://www.dafont.com/modern-dos.font, zip SHA-256 119b1294...07e4; the author's repository is gone, so the files are kept here) | CC0-1.0 (`third_party/modern_dos/LICENSE.txt`; the fonts' name tables say so) | title: the canvas's text (`xodk::graphics::canvas`, XODK's widgets, XODK Dash), from the 8x8 and 8x16 files turned into tables by `tools/bitmap_font` (`make canvas_fonts`, `src/graphics/canvas/modern_dos_*.inc`) |
| Vegur, version 1.000, by Sora Sagano (dot colon, https://dotcolon.net/fonts/vegur/), its three cuts: `Vegur-Regular.otf` (SHA-256 5c494cd1...6536), `Vegur-Bold.otf` (06438106...7c76) and `Vegur-Light.otf` (b0d25ce0...752d), unchanged, in `third_party/vegur/`, from the foundry's package https://dotcolon.net/files/fonts/vegur_0701.zip (zip SHA-256 cfb06f08...69ed); Font Squirrel's package https://www.fontsquirrel.com/fonts/download/vegur (zip SHA-256 abf076d7...1d35) holds the same three files | CC0-1.0 (`third_party/vegur/LICENSE.txt`, the dedication as Font Squirrel's package ships it beside the fonts, shipped as `LICENSES/third_party/vegur.txt`; the foundry's page and Font Library's entry state CC0 1.0 as well; the fonts' own name tables carry no licence) | title: ships as the data files `share/fonts/vegur_regular.otf`, `vegur_bold.otf` and `vegur_light.otf` for titles' text (ASCII and most Western European letters), loaded with `canvas::LoadFont` or `LoadFontFile`; the regular cut is built into XODK Dash |
| pbkit's 8 x 8 overlay font | MIT | title |
| HRTF filter tables (`src/audio/apu/hrtf_*.inc`): SONICOM measurements, converted by Ryzee119 | CC-BY-4.0 (`LICENSES/CC-BY-4.0.txt`; the attribution is in the files and ships as `LICENSES/third_party/hrtf_tables.txt`) | title; **open**: compatibility with GPLv2 OXOS apps to confirm |
| GP DSP effects program (`src/audio/dsp/effects.out`) | MIT (XODK, assembled from `effects.a56`) | title |
| nxdk-audio's GP pass-through program (`tests/apu_effects_host/passthrough.a56`, Ryzee119) | MIT | test only: the reference the effects program's output is compared with |
| Orbitron (`Orbitron[wght].ttf` as `sdk/samples/ui/ui_fonts/assets/orbitron.ttf`, unchanged, with its `OFL.txt`), from github.com/google/fonts at commit 8b0a1d0f5983c89bc2b93f1b5fb55f9e252744b5 (`ofl/orbitron`, SHA-256 f42db2dd...87e8fd); "Copyright 2018 The Orbitron Project Authors", Reserved Font Name "Orbitron" | OFL-1.1 (`LICENSES/OFL-1.1.txt`) | sample only: the `ui_fonts` sample's disc, loaded at run time; kept in the tree as a sample's data that ships as it is. The `ui_skin` sample's `assets/lettering.png` is a modified version: its capitals, digits and punctuation drawn as a picture by `make_lettering.py`, under another name, with the same `OFL.txt` beside it |
| Roboto-Regular.ttf, version 3.015 ("Copyright 2011 The Roboto Project Authors", https://github.com/googlefonts/roboto-classic), as nxdk-sdl3's example ships it (tests/sdl_renderer_compare; the neon_alley and sdl_game samples) | OFL-1.1 (`LICENSES/OFL-1.1.txt`; the font's own name table says so) | sample only: built into those XBEs |
| sample.jpg (tests/sdl_renderer_compare), from nxdk-sdl3's example (4403736) | nxdk-sdl3's licence (MIT / Zlib), as part of its example; no other source stated | test only |
| TimGM6mb.sf2 (audio_midi sample's SoundFont; Debian timgm6mb-soundfont 1.3-5, from MuseScore) | GPL-2.0 (2004 Tim Brechbill, 2010 David Bolton) | sample only: a data file loaded at run time, not linked into libxodk.a |
| midi.mid (audio_midi sample): Invention 10 (BWV 781), sequenced by Michael Bednarek, https://commons.wikimedia.org/wiki/File:Invention_10_(BWV_781).mid, as nxdk-audio's example ships it | Public domain (released by its author, as the page states) | sample only |
| adpcm_stereo.wav (audio_stream sample): Xbox ADPCM, 22 kHz stereo, as nxdk-audio's example ships it, credited there to https://mauvecloud.net/sounds/ (sound test files made from a public-domain sound bite) | Public domain (as nxdk-audio credits it; the page itself states no licence) | sample only: built into the XBE |
| The gpu_mesh sample's `texture.h` (256 x 256 RGBA brushed steel; the gl_mesh sample uses it too): made by `gen_texture.py` from seeded noise | MIT (XODK's own; replaced nxdk's mesh texture, 2026-11-27) | sample only |
| The gpu_mesh sample's `verts.h` (the gl_mesh sample uses it too): "XODK" in block letters drawn by `gen_text_mesh.py` from lines and ellipse arcs, no font | MIT (XODK's own; replaced the DejaVu-glyph model, 2026-11-27) | sample only |
| Voxel9's xbox-xgu-examples (80a98aa): `waves.png` | CC0-1.0 | sample `gpu_bumpenv_ripple` only |
| The gpu_bumpenv_ripple sample's `media/xodk.png`: "XODK" drawn by `gen_logo.py` with Noto Sans Black (the picture only; no font ships) | MIT (XODK's own; replaced xgu.png, 2026-12-01) | sample only |
| "Cyberpunk Moonlight Sonata" by Joth, https://opengameart.org/content/cyberpunk-moonlight-sonata (its "v2" file, re-encoded to OGG Vorbis 96 kbit/s as `sdk/samples/showcase/neon_alley/music/cyberpunk_moonlight_sonata.ogg`) | CC0-1.0 (as the page lists it, 2026-11-26) | samples `neon_alley`, `sdl_game` and `audio_effects` (a copy in each one's `music` folder) only: on their discs, streamed at run time |

## Host tools

| Tool | Licence | Notes |
|---|---|---|
| cxbe (`tools/cxbe`) | GPL-2.0-or-later (from Cxbx) | Turns the linked EXE into an XBE; host only, never linked into a title. Its source ships in the SDK's `source/cxbe` |
| dsp56300-asm 1.0.0 (Matt Borgerson, https://github.com/mborgerson/dsp56300; cargo installs it into `build/tools/cargo`) | MIT | Assembles the GP DSP program (`make dsp`, tests/apu_effects_host) |
| dsp56300-emu 1.0.0 (Matt Borgerson, the same repository; a dependency of `tools/dsp_frame_runner`, MIT, XODK's) | MIT | The frame runner's DSP56300 emulator: tests/apu_effects_host runs the GP program on it |
