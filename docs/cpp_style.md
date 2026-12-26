# XODK C++ style guide

How XODK's code is written: the SDK's libraries in `src/` (their headers beside them), the host tools in `tools/` and the samples
in `sdk/samples/`. It started as OXOS's guide (OXOS's `docs/cpp_style.md`) and keeps its general rules; the kernel-specific ones
are replaced by XODK's own. The rules follow the
[C++ Core Guidelines](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines), the [Google C++ Style Guide](https://google.github.io/styleguide/cppguide.html)
and the [LLVM Coding Standards](https://llvm.org/docs/CodingStandards.html). Where those guides disagree, or where an ABI decides, the choice is stated here.

The aim: a reader who opens any folder can tell what it holds from its name, who opens any file can tell what it does from its first lines, find each piece of
state and each constant where the rules say it is, and trust every comment to describe the code directly below it.

**Every line of code XODK owns follows this guide**, from the first commit: new code, imported code and samples alike. A rule the code needs that is not here
yet is decided first and written in here, before the code.

## 1. Language

- **C++23** for all code XODK owns, imported code included; there are no `.c` files outside `third_party/`. Public C++ headers compile as C++20
  as well, so older code bases can port as C++20.
- **Public C headers:** each native API also has a thin C header (§8), valid C17 and C++20, for C titles and C ports.
- **Upstream code** stays as its authors wrote it, in `third_party/`: picolibc, LLVM's runtimes, lwIP, SDL, zlib, ..., and the libraries kept as
  upstream C with a small documented patch (dlmalloc, libusbohci). This guide does not apply inside `third_party/`.
- **C++ exceptions** are opt-in per title. The SDK's own code does not throw across its public API: native APIs report errors with return values
  (§2.3), so a title built without exceptions can use them. The C++ runtime (libc++) is built with exceptions.
- Constants are `constexpr`, not `#define` (Core Guidelines ES.31). Macros are for build options and for what only a macro can do; a C header's constants are
  `#define`s (C has no `constexpr`).
- Layouts shared with titles, the hardware or the kernel are checked at compile time: `static_assert(sizeof(...))`, `static_assert(offsetof(...))`.
- `nullptr`, never `NULL` or `0`, for pointers (C headers: `NULL`).
- Casts: `static_cast`, `reinterpret_cast`, `const_cast`, never C-style casts, apart from converting between integers, pointers and hardware addresses in
  register and DMA code, where `reinterpret_cast` would only add noise. A `void *` from an allocator is cast where it is assigned:
  `auto *voice = static_cast<Voice *>(malloc(sizeof(Voice)));`.
- `auto` only where the type is spelled on the same line (a cast, `new`) or is obvious from it.
- Enumerations are `enum class` with a fixed underlying type in C++ (`enum class TextureFilter : uint32_t`); plain `enum` only in C headers.
- No comma operator to chain statements (`a = 1, b = 2;`): one statement per line (Core Guidelines ES.10, ES.43).
- Code that is never used is deleted, not left behind or commented out: a variable written and never read, a flag that is always 0, an `#if 0` block, the
  leftovers of a removed feature.
- C idioms that C++ has a better form of are not carried over: `restrict` is `__restrict` only where it measurably helps, `typedef struct` is `struct`,
  `goto cleanup` is an early return or a scope guard, a VLA is a `std::array` or a heap buffer.

## 2. Names

### 2.1 Namespaces
- XODK's own code lives in a namespace per area and folder: `xodk::runtime`, `xodk::console`, `xodk::title`, `xodk::debug`,
  `xodk::graphics`, `xodk::audio`, `xodk::input`, `xodk::network`, `xodk::crypto`, `xodk::online`, `xodk::live`, `xodk::ui`,
  `xodk::media`, `xodk::profile`, `xodk::math`; a subfolder one level down: `src/graphics/gpu/` is `xodk::graphics::gpu`,
  `src/runtime/win32/` is `xodk::runtime::win32`, `src/runtime/c/` is `xodk::runtime::c`.
- A domain folder that groups several modules adds a level the same way: `src/runtime/files/ini/` is `xodk::runtime::files::ini`.
- Inside its area a name is written plain (`MountDrive(...)`); another area writes `console::storage::MountDrive`; a title writes `xodk::console::storage::MountDrive` or uses
  `using namespace xodk;`.
- An area's `.cpp` files are wrapped in `namespace xodk::<area>[::<folder>] { ... }`; its headers declare its names in the same namespace.
- Something only one file uses goes in an anonymous namespace, named for what it does in that file.

### 2.2 Names that keep their own spelling
These are interfaces other code is written against; XODK implements them under their names, outside its namespaces, with C linkage where the ABI wants it:
- The standard C and C++ libraries' names and the POSIX names ports use (`open`, `fstat`, `pthread_*`), and the MSVC CRT names (`_open`, `_strdup`).
- The Win32 subset (`CreateFileA`, `CRITICAL_SECTION`, `WaitForSingleObject`) and its parameter names.
- The Xbox kernel's exports and structures (`KeWaitForSingleObject`, `KTHREAD`), declared in the private `src/runtime/kernel/kernel.h`.
- OpenGL ES (`glClear`), SDL's backend hooks (`XBOXAUDIO_bootstrap`, `SDL_SYS_CreateThread`), libc++'s threading hooks (`__libcpp_mutex_lock`), the
  compiler's runtime hooks (`__emutls_get_address`, `__main`).
- Hardware register names taken from a datasheet or from the hardware's documentation (`NV097_SET_BEGIN_END`, `NV_PGRAPH_*`).

### 2.3 XODK's own names
- Functions: PascalCase, the verb first: `system::MountDrive`, `audio::CreateVoice`, `graphics::gpu::AllocateTexture`. A function that can fail returns a
  status the caller must look at (`[[nodiscard]]`): `bool`, an `enum class` result, or a `std::optional`/pointer that is empty on failure, never an
  exception across the public API (§1). A result enum has a `Describe...` function beside it that names each value for logs and screens
  (`DescribeMountResult`), as OXOS does (`shared/video_player/video_player.h`).
- **A name is a label, never a sentence:** the verb and what it acts on, plus at most a qualifier (`MountDrive`, `CheckDisc`,
  `DrawFrameOverlay`). No articles (`A`, `An`, `The`, `Its`), no `Is`/`Are`/`Does` after the first word (a check starts with
  `Is` or `Has`: `IsOpen`), no clauses (`...When...`, `...Unless...`, `...AndThen...`). What the function or test shows goes
  in the comment above it.
- A test function: one to four words naming what is tested after `Test` (`TestVideoModeHint`, `TestGuardPage`,
  `TestDirtyFlag`), never a sentence. The comment above it says what the test shows.
- Types and classes: PascalCase (`Voice`, `PushBuffer`, `TextureFormat`).
- Data members: camelCase, no prefix or suffix (`buffer`, `readPosition`), as in OXOS's helper classes.
- Local variables and parameters: camelCase, short when the scope is short.
- Constants and enumerators: `UPPER_SNAKE_CASE` (`MAX_VOICES`, `TextureFilter::LINEAR`).
- Format and standard names inside an identifier are written in capitals: `FATXMount`, `ADPCMDecode`, `HRTFFilter`, `DSPLoad`.
- **XODK is written `XODK` or `xodk`, never `Xodk`**, in identifiers as in text: `xodk::console`, `xodk_console_mount_drive`, `XODK_VERSION`.
- **No nxdk names.** Names inherited from nxdk and its family (`nx`, `pb_`, `XVideo...`, `debugPrint`) are replaced with XODK's when their code is converted;
  the origin is credited in `THIRD_PARTY.md` and the SPDX lines, not in names or comments.

### 2.4 Names users and title authors see
- **Descriptive, never short or jargon:** a title author must understand a name without reading the code. `MountDrive`, not `MntDrv`; `CreateVoice`, not
  `VoiceNew`. When a name could be read two ways, take the longer one that cannot.
- **The `xodk_` prefix** marks what XODK provides that sits next to other people's things: C functions and types (§8), files on the console, environment and
  build variables (`XODK_TITLE`, `XODK_SOURCES`).

### 2.5 Files and folders
- Plain English, lower case, words joined with underscores, never dashes: `src/audio/apu/`, `voice_lists.cpp`, `sdk/samples/system/gamma/`.
- A name says what the file holds, not where it came from: `push_buffer.cpp`, not `pbkit_pushbuffer.cpp`. No two- or three-letter abbreviations.
- Names XODK does not own stay as they are: `third_party/` and its files, upstream projects' names, command-line flags of other tools.

## 3. Source tree

The layout is in `README.md` ("Building the SDK from source"). The style behind it:

- Code is grouped by what it does, by area (`runtime`, `console`, `title`, `debug`, `graphics`, `audio`, `input`, `network`,
  `crypto`, `online`, `live`, `ui`, `media`, `profile`, `math`, `engines`), and a folder or file is named for that in plain words.
  New code goes in the folder of what it does; a file that does two jobs is split.
- **Every header sits beside the code it declares**, public or private: `src/graphics/gpu/gpu.hpp` beside
  `src/graphics/gpu/*.cpp`, an area-wide one at the area's root (`src/network/sockets.hpp`). There is no `include/` folder at the root.
- **Public headers** are the C++ header `<api>.hpp` and its thin C header `<api>.h` (§8). Each area's make fragment lists them in
  `XODK_PUBLIC_HEADERS` with the path they ship at (`src/graphics/gpu/gpu.hpp:xodk/graphics/gpu.hpp`); the SDK's umbrella headers are in
  `sdk/include/`. Headers with standard names sit in an `include/` folder of their own code at their standard paths (`src/runtime/win32/include/windows.h`,
  `src/runtime/c/include/threads.h`, `src/engines/opengl/include/GLES/gl.h`).
- **Private headers** sit in the folder of the code they declare (`src/audio/apu/voices.h`) and are included by that path from `src/` with quotes (`#include
  "audio/apu/voices.h"`, `src` is on the SDK's own include path); public ones with angle brackets (`#include <xodk/audio/voice.hpp>`). The two spellings show
  at a glance which is which, and keep private headers out of public ones. Each folder has one header with its name for what other folders use; what only some files
  share has a header named for it. There is no `common/` or `misc/` folder.
- Test and debug code is kept out of a title by the build, not by comments: debug-only code under `#if XODK_DEBUG`, tests in `tests/`.
The rules below on build output, third-party code and pins are defaults, weighed in context, not hard rules: where the
context decides otherwise, the reason is written down beside the exception.

- **Build output only under `build/`** at the root, never beside the sources or in a source folder. `build/` is ignored as a
  whole, nothing in it is committed, and deleting it is always safe.
- **Third-party code and data are not copied into the repository** by default. They come in one of two ways, the first
  wherever it fits:
  1. a released version the build fetches, pinned by version and SHA-256, into an ignored folder (the LLVM runtimes,
     `make/llvm_runtimes.mk`);
  2. where the project publishes no releases, a git submodule under `third_party/`, pinned to a commit.

  `THIRD_PARTY.md` lists each with its version, licence and source. XODK's changes to upstream code are a fork the
  submodule points at (lwIP) or a patch the build applies (`make/libcxx/`), never edits in a copy.

  The exceptions, each for its reason: `third_party/ca_certificates/cacert.pem` is data that ships as it is, so a build of
  what ships needs no download, and so is `third_party/vegur/`, the font family the SDK ships for titles' text;
  `third_party/modern_dos/` holds the Modern DOS fonts because their author's repository is gone and one font site is the
  only download left.
- **Pins are checked:** before each release, and whenever a pinned dependency is worked on, compare each pin with its
  upstream's newest release (or newest commit) and tell the maintainer what is newer, what changed and whether moving is
  advised. A pin moves only on the maintainer's word, with the tests of what uses it.

### 3.1 A title's project
A title written with the SDK is laid out this way by default; where the title's context calls for something else, write
the reason down beside it:

```
my_title/
  Makefile
  src/           the code, one folder per functional area (src/world/, src/audio/), each .cpp beside its header
  assets/        pictures, sounds, fonts, videos and data files the title loads or builds in
  third_party/   other people's code: pinned submodules, or pinned releases the Makefile fetches
  build/         everything the build makes; in .gitignore, never committed
```

- The source folders hold only source; an asset in `src/` moves to `assets/`.
- No `include/` folder for the title's own headers: each sits beside its code.
- Third-party code follows the defaults above: a pinned release the Makefile fetches where there is one, else a submodule
  pinned to a commit, rather than a copy; and the pins are checked for newer versions, which move only on the owner's word.
- Test functions are named as in §2.3: one to four words naming what is tested, the sentence as the comment above.

## 4. File layout

Every source file follows the same order, so its parts are always in the same place:

1. **The file comment**: what the file does, and the documentation it follows (a public datasheet, a public API's documentation, a README in the tree).
2. **Includes**: the file's own header first, then XODK's headers, then the standard and third-party ones. Only what the file uses; never the same header twice.
3. **File-wide constants and types**: those that more than one section of the file uses.
4. **File-wide state**: variables that more than one section uses, each with a comment saying what it holds.
5. **Sections**, each under a `// --- Title` header, in dependency order: a section starts with its own constants, types and state, then its helpers, then the
   functions built on them.

State is never declared between two functions in the middle of a section. A variable or constant only one section uses lives at the top of that section (Core
Guidelines ES.5); anything used by more than one section moves to the top of the file. Two exceptions:

- A table that names the file's functions (a dispatch table, an SDL bootstrap) follows the functions it names, at the end of their section.
- In test files, the state of one test sits directly above that test's functions, under the test's comment.

**Declarations of other files' code come from headers.** A `.cpp` file does not declare another file's functions or variables itself: the declaration goes in
the header of the code's folder, where the compiler checks it against the definition and every caller (Core Guidelines SF.2, SF.5). The exceptions:
- symbols defined in assembly or by the linker (`__CTOR_LIST__`, `_tls_used`), declared next to the code that uses them;
- a forward declaration of a function further down the same file, inside its anonymous namespace.

**One declaration, one definition.** Each function, variable and type is declared in exactly one header and defined in one file.

## 5. Comments

- **A comment describes what is directly below it**, and only that: one declaration, a group of declarations (the group then ends with a blank line), a
  function, or a section. Nothing else comes between the comment and what it describes.
- A comment on a function says what it does and what a caller must know (preconditions, threads, ownership, what the return value means), not how each line
  works. Inside a function, comments explain why, where the code alone cannot.
- **Comments are true.** A change to the code updates its comments; a moved or removed function, file or feature takes every mention of it along.
- References name things that exist in the tree or in public: a source file by its path under `src/`, a README by its section, a public
  document by its title. A hardware finding keeps its date (`(2026-11-21)`) when the finding is the reason for the code.
- Trailing comments describe one declaration or one field; those of a group are aligned.
- No commented-out code; no history of how the code used to be ("was pbkit's", "imported from nxdk"): git and `THIRD_PARTY.md` have it. An origin is
  named only where it is the reason for the code ("... as XboxDev/cromwell does", "measured on the debug kit (2026-11-21)").
- A generated file says so in its first line, with the tool that writes it; the build checks it is current where it can.
- **Every file starts with its licence and copyright lines** (`SPDX-License-Identifier`, `SPDX-FileCopyrightText`), before the file comment: the ones it came
  with for imported files, `MIT` and its authors for XODK's own. XODK's sources mix licences (MIT, CC0, zlib, Apache-2.0), so each file says which it is.

## 6. Text on screen

- Text a user reads (samples' screens, error messages) is short and plain: the fewest words that say what happened and what to do.

## 7. Functions and statements

- Function and lambda bodies span several lines: no `int F() { return x; }` one-liners. A function with nothing to do has a comment in its body saying why. A
  constructor whose work is all in its member initializers may end in `{}`.
- A function does one thing; its name says what. Prefer early returns to deep nesting (LLVM: "Use early exits").
- A body of one simple statement may omit braces when it fits on one line, on the line after the `if`/`for`/`while`. A body that spans several lines (including
  one statement wrapped over several lines, or a body that is itself an `if`, `for` or `while`) has braces. When one branch of an `if` / `else if` / `else`
  chain has braces, every branch has them.
- The body of an `if`, `for` or `while` is on its own line, never on the line of the condition.
- A loop with nothing to do in its body has `{}` with a comment saying what the loop waits for, never a lone `;`.
- A `case` that declares variables has a block: `case X: { ... break; }`.
- Hardware registers, ports and magic values get a named constant where they are used more than once, or where the name says more than the number; a value used
  once with a comment naming it is acceptable.

## 8. Headers

- `#pragma once`; each header includes what its own declarations need.
- Grouped by topic, each group with a comment; a declaration whose meaning is not obvious from its name and parameters gets its own comment.
- A header declares what other files use; anything one file uses stays in that file.
- **A native API's C header**, `include/xodk/<area>/<api>.h`, is valid C17 and C++20: `xodk_snake_case` functions and types
  (`xodk_console_mount_drive`, `xodk_audio_voice`), `#define` constants (`XODK_AUDIO_MAX_VOICES`), C enums, `extern "C"` under `__cplusplus`. Each C function is a
  thin call into the C++ API, defined in the area's `c_api.cpp`, or in its own folder's `c_api.cpp` when it is a module
  of its own (`src/engines/opengl/`, `src/runtime/files/ini/`, `src/runtime/files/json/`); it adds no behaviour of its own.
- A header with a standard name (`windows.h`, `io.h`) is valid C17 and C++20 as well, since C ports include it.
- A C forward is trivial (one call, no logic), so that link-time optimisation folds it into the C++ function; their cost shows in the memory report.

## 9. Formatting

- Four spaces, no tabs.
- Lines stay within 160 characters (characters, not bytes: `§` counts as one).
- Braces on the same line as the statement (K&R), `} else {` on one line.
- One blank line between functions and between groups; never two in a row. No trailing whitespace.

## 10. Checking a change

XODK builds with `-Werror`: a warning fails the build. Checks after the link fail it too where a rule can be checked mechanically, for example that a title
imports only the stock kernel's exports.

A change that is meant only to make code easier to read (moving, renaming, re-wrapping, splitting a file) must not change what the code does:

- Build every library and every sample, and compare them with the build before the change where the change should make no difference.
- Run the samples the change touches in xemu (and on a console when it touches hardware access), and the host tests.
- Search for references the change left stale: names in comments of functions or files that no longer exist, spec sections that do not exist, old paths in
  specs, docs, tests and tools.
