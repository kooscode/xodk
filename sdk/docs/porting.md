# Porting

## Building a library

- For a `./configure` or its own Makefile: put `bin/` on `PATH` and build with
  `CC=xodk-cc CXX=xodk-c++ LD=xodk-link AR=xodk-ar`. They run LLVM with exactly the flags `xodk.mk` uses.
- Link the result into a title with `XODK_LIBRARIES_EXTRA`.

## What ported code sees

- **`_WIN32` is defined**, with `_XBOX` and `XODK`. The target is 32-bit Windows (`i686-pc-windows-gnu`); libc++, SDL's
  headers and the C runtime are built for it.
  - `__MINGW32__` is not defined.
  - Do not build with `-U_WIN32`: libc++'s headers would no longer match the library.
- **The MSVC CRT's headers** that Windows code paths include, on XODK's POSIX functions:
  - `<io.h>`: `_open`, `_read`, `_lseeki64`, `_wopen`, `_findfirst`, ...
  - `<direct.h>`: `_mkdir`, `_getcwd`, `_chdir`, `_getdrive`
  - `<malloc.h>`: `_alloca`, `_aligned_malloc`
  - `<process.h>`: `_beginthreadex`
  - The POSIX headers (`<unistd.h>`, `<fcntl.h>`, `<sys/stat.h>`, `<dirent.h>`) are there too. A library such as zlib
    builds unchanged.
- **No `<windows.h>`** for titles: the Win32 subset XODK runs on is private. Code that includes it under `_WIN32` needs
  `&& !defined(XODK)` (or its own switch), and uses SDL or `xodk.hpp` for what it called.
- **Paths:**
  - `D:\data\file.txt` (the title's own folder), `E:\UDATA\...` (saves), or relative to the current folder (D:\ at start);
  - `/` separates folders as well as `\`; `.` and `..` work;
  - narrow paths are UTF-8; wide ones (`_wfopen`, `_wopen`, `std::filesystem::path`) are converted to UTF-8, so both
    name the same file.
- **Sockets** are the standard POSIX or Winsock ones ([networking](networking.md)). A portable socket program builds as it
  is (XODK's `tests/portable_sockets` builds an unchanged HTTP client for the console and the PC).
- **Bundled libraries** come from the SDK, not from the port's own copy (below).

## `<fstream>` and `<filesystem>`

They work as on Windows.

- File streams in every open mode, text or binary (text mode changes no line endings), with seeks and tells, opened by
  `const char *`, `std::string`, `const wchar_t *` or `std::filesystem::path`.
- `std::filesystem`: paths, `exists`, `status`, `file_size`, `last_write_time`, `create_directory(ies)`, `remove(_all)`,
  `rename`, `copy(_file)`, `resize_file`, `equivalent`, `canonical`, `space`, `current_path`, `directory_iterator`,
  `recursive_directory_iterator`.
- `temp_directory_path()`: the folder in `TMP` or `TEMP` when the title sets one, else `Z:` when the title mapped Z:,
  else the current folder (`D:` at start; read-only on a disc).

What the console does not have:

- **Links:** `create_symlink`, `create_directory_symlink`, `create_hard_link`, `read_symlink` and `copy_symlink` fail with
  `std::errc::not_supported`; `is_symlink` is always false; `hard_link_count` is 1.
- **Permissions** are the read-only attribute: removing the write bits sets it, adding them clears it, other bits are not
  kept (as on Windows).
- **Names** on FATX (hard disk, memory units): at most 42 ASCII characters, without `*`, `?` and the like. Any other name
  does not open (system error 123, equal to `std::errc::no_such_file_or_directory`). A whole path is at most 259 bytes
  (system error 206).

## Porting an engine's renderer

What the Quake3 port learned taking a PC engine's renderer to 60 fps at 720p (PERFORMANCE.md has the numbers):

- **A port's defaults are PC defaults: list them and question each.** Anisotropic filtering (4x on four units cost the
  world pass 4 to 7 ms), overbright light, texture sizes, fast paths switched off upstream. This engine had its fast
  paths off by an old default, and a later upstream change (an identity alpha generator renamed) had made their
  conditions false even when on.
- **The data decides the path, not the engine:** every wall shader in the shipped data had a second "detail" stage, so
  the engine's single-pass path was never taken. Count at load how many surfaces meet each condition of a fast path
  before optimising it, and print the counts in one summary line at the end of the load (lines printed during it scroll
  out of the debugger's 16 KB log).
- **Retrofit per-pixel lighting under the engine's material system** by taking over one stage: the first stage of any
  shader that is texture x light map with default state (no texture coordinate changes, identity colour, default depth
  and blend, no vertex deformation). Stages after it (glows, decals) draw as before.
- **One choke point for state left on across batches:** keeping a kind of draw's state on between batches (PERFORMANCE.md
  section 5) needs a single place that tears it down before any other kind of draw: the engine's one draw function,
  plus the few immediate-mode sites. Without one, the technique corrupts other draws.
- **Deferred passes re-gather their batches:** to draw all dynamic lights' passes together after the world, gather the
  lit surfaces into batches a second time; filling batches cost about 1 ms a frame for a whole world, far less than
  switching combiner setups batch by batch.
- **A pass that uses all four texture units cannot also clip by a user clip plane** (the plane takes a unit): fall back
  to the multi-pass path for mirror and portal views.
- **Settings a title saves outlive the run that set them:** a later run silently inherits them. A test or benchmark
  configuration sets every setting it depends on, one setting changed a run.

## Files inside archives

Engines that read their data from zip archives (pk3, pak files) give the libraries a file that is really a compressed
entry. A seek in such an entry inflates it again from the start, which a PC hides and a console does not:

- **SDL_mixer's Vorbis decoder seeks to the end of a track and back when it opens it.** Over a seekable `SDL_IOStream` on
  a zip entry that cost 9.3 seconds on a 1.6 each time a port's music looped. Make seeks only note the position (the
  inflating catches up when something is read) and keep the last 128 KB of a music file in memory, or store music
  uncompressed in the archive.
- **Read whole files straight into the memory they end in:** a model read into a temporary copy first needed twice its
  size free (6.8 MB for a 3.4 MB model).

## Bundled libraries

Inside libxodk.a, built as their authors ship them, headers in `include/`. Use them rather than your own copy: a second
zlib, libpng, libjpeg or FreeType in the same title is a duplicate symbol at link time.

| Library | Version | Header | Notes |
|---|---|---|---|
| zlib | 1.3.1 | `<zlib.h>` | all of it, gzip file functions too (`gzopen` takes `D:\...` paths); built with `HAVE_UNISTD_H`: `z_off_t` is `off_t`, 64 bits, and the shipped `zconf.h` says so |
| libpng | 1.6.37 | `<png.h>` | reading and writing, on the bundled zlib |
| libjpeg-turbo | 2.0.4 | `<jpeglib.h>` | the libjpeg 6.2 API, C code paths (no SIMD); `jpeg_mem_src` and `jpeg_mem_dest` included; include `<stdio.h>` first |
| FreeType | 9973564 | `<ft2build.h>`, then `FT_FREETYPE_H` and the others | its default modules (TrueType, OpenType/CFF, Type 1, bitmap fonts, the cache, the stroker, the glyph and outline APIs), shared with SDL_ttf; `FT_New_Face` reads through the C library (`D:\...` paths) |

Private libraries inside XODK:

- **Renamed or static, so a title may link its own copies:** the single-file libraries inside SDL_mixer and SDL_image
  (stb_vorbis, dr_flac, dr_mp3, TinySoundFont, qoi, tiny_jpeg). SDL_mixer's stb_vorbis is patched, with SDL's streams in
  its API.
- **Keep their own names, no shipped headers, so a title must not link another copy:** lwIP and Mbed TLS (inside
  `xodk::network`), the USB host stack. Use `xodk::network` (and the standard socket headers) and `xodk::input`.

## The main thread's stack

- `main` runs on its own thread with a **256 KB** stack.
- Code with large stack buffers (engine ports often keep hundreds of KB in one function) needs more. Define, in any one
  source file:

```cpp
extern "C" const unsigned long xodk_main_thread_stack_size = 1024 * 1024;  // 1 MB
```

- A stack overflow shows as bug check 0x1E (an access violation) inside `__chkstk`, the stack probe.

## Other threads' stacks

- Every other thread made without a size (`std::thread`, SDL's threads, C11 threads) gets **128 KB**. A stack is memory
  the thread holds from its start to its end (the PE default of 1 MB would cost 1 MB a thread).
- A port whose threads need more sets it in its Makefile, before including `xodk.mk`:
  `XODK_THREAD_STACK_SIZE := 262144`. SDL threads can also be given their own size (`SDL_CreateThreadWithStackSize`).
- Priorities: `xodk::runtime::threads::SetPriority(thread.native_handle(), Priority::ABOVE_NORMAL)` or
  `SetCurrentThreadPriority`, with Win32's levels.

## Title size

A title carries only the code it reaches:

- everything is built with a section per function and variable;
- the link drops what nothing reaches (`-opt:ref`) and folds identical functions;
- the dropped code's unwind tables go after the link (`compact_unwind_tables.py`).

XBE sizes measured on small titles:

| What the title uses | XBE | Notes |
|---|---|---|
| nothing (`int main() { return 0; }`) | 116 KB | the C runtime, the C library's tables, the C++ runtime's exception support |
| `printf`, `<cstdio>` files, C++ exceptions | +0 to 40 KB | `XODK_EXCEPTIONS := yes` keeps the title's own unwind tables |
| `xodk::graphics::gpu` (the gpu_triangle sample) | 320 KB | |
| sockets (lwIP) | +200 KB | `xodk::network::tls` (Mbed TLS) another 240 KB |
| `std::filesystem` | +75 KB | |
| `<iostream>` | +250 KB | the locale and the stream instantiations come with it |
| `std::format` | +430 KB | the locale and floating-point formatting; `snprintf` costs nothing more |
| SDL3, even only for its gamepads | about 950 KB | `SDL_Init` reaches every SDL subsystem: video, renderer, audio, surface blitters |
| SDL3's renderer | about 1.3 MB | |
| OpenGL with SDL | about 1.6 MB | the OpenGL engine (450 KB) is linked when the title calls `SDL_GL_*`, or OpenGL and SDL; a title that only names SDL's `"opengl"` renderer sets `XODK_SDL_OPENGL := yes` |

XODK Dash (draws on the GPU itself, reads the pads through `xodk::input::xid`) is about 800 KB with its FTP server and the
network.
