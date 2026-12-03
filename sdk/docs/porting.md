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
