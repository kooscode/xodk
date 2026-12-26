# XODK SDK

| Folder | Holds |
|---|---|
| `xodk/` | **The SDK:** headers, libraries, tools, samples and docs. Start with `xodk/README.md`. |
| `vscode_extension/` | **VS Code extension:** `xodk.vsix`, for debugging on consoles and in xemu. |
| `hello_world/` | **Hello World:** the smallest title, ready to build. |

## Install

Host tools are built per platform: use the `linux_x86_64`, `darwin_arm64` or `windows_x86_64` zip.

Requirements: LLVM 21 (clang, lld), GNU make, Python 3.10 or later, and GNU binutils and gdb for debugging.

## Install on Linux (Ubuntu)

Ubuntu 26.04:

```
sudo apt install clang-21 lld-21 llvm-21 make python3 binutils gdb-multiarch
```

Other Linux: unpack LLVM 21.1.8 to `/opt/llvm-21.1.8`, or set `XODK_LLVM` to the folder holding `bin/clang`.

## Install on macOS (Apple Silicon)

With Homebrew:

```
brew install llvm@21 lld@21 python binutils i386-elf-gdb
```

## Install on Windows 11 (x86)

**1. Open PowerShell in this folder**

In File Explorer, right-click inside this folder and pick **Open in Terminal**.

**2. Paste this block**

It installs Python, w64devkit and LLVM for your user only. No administrator rights are needed.

**Note:** unpacking LLVM takes a few minutes and shows no progress. Wait for the prompt to return.

```powershell
$tools = "$env:USERPROFILE\.xodk\programs"
mkdir $tools -Force

# Python
winget install Python.Python.3.13

# w64devkit 2.9.0 (make, sh, objcopy, gdb)
curl.exe -LO https://github.com/skeeto/w64devkit/releases/download/v2.9.0/w64devkit-x64-2.9.0.7z.exe
Start-Process -Wait .\w64devkit-x64-2.9.0.7z.exe "-o$tools -y"

# LLVM 21.1.8 (clang, lld and the llvm tools XODK uses; 1 GB download)
$llvm = 'clang+llvm-21.1.8-x86_64-pc-windows-msvc'
curl.exe -LO https://github.com/llvm/llvm-project/releases/download/llvmorg-21.1.8/$llvm.tar.xz
$programs = 'clang', 'clang++', 'lld-link', 'llvm-ar', 'llvm-objcopy', 'llvm-nm', 'llvm-dlltool', 'llvm-readobj',
    'llvm-symbolizer', 'llvm-cxxfilt', 'llvm-undname', 'llvm-dwarfdump', 'llvm-objdump'
mkdir $tools\llvm-21.1.8
tar -xf "$llvm.tar.xz" -C $tools\llvm-21.1.8 --strip-components=1 `
    @($programs | ForEach-Object { "$llvm/bin/$_.exe" }) "$llvm/lib/clang/21/include"

# XODK_LLVM (forward slashes) and w64devkit first on the user PATH
[Environment]::SetEnvironmentVariable('XODK_LLVM', "$tools/llvm-21.1.8".Replace('\', '/'), 'User')
$path = [Environment]::GetEnvironmentVariable('Path', 'User')
[Environment]::SetEnvironmentVariable('Path', "$tools\w64devkit\bin;$path", 'User')
```

**3. Open a new terminal and verify**

A new terminal is needed to pick up the environment variables.

```powershell
make --version                          # GNU Make
python --version                        # 3.10 or later
& $env:XODK_LLVM/bin/clang --version    # clang version 21.1.8
python xodk\bin\xodk doctor             # checks the toolchain, finds consoles on the network
python xodk\bin\xodk xemu install       # optional: installs xemu
```

Notes:

- The tools go to `.xodk\programs` in your profile folder, where `xodk xemu install` also puts xemu.
- The two downloaded archives in this folder can be deleted afterwards.
- make cannot use a path with a space. If your profile folder has one, set `$tools` to a folder without.
- Windows 10: Shift and right-click, **Open PowerShell window here**.
- The tool runs as `python xodk\bin\xodk`.

## Tested

| | Linux | macOS | Windows |
|---|---|---|---|
| Build titles and disc images | yes | yes | yes |
| Deploy, debug and profile on a console | yes | no | yes |
| xemu | yes | yes | set-up, deploy and gdb only |

xemu requires a physical GPU: under VMware the guest OpenGL driver crashes xemu when the console starts rendering.

## Build Hello World

1. `cd hello_world && make`
2. Run `build/xbox/default.xbe` on a console, or `make iso` and run `build/Hello_World/Hello_World.iso` in xemu.

Copy `hello_world/` anywhere to start your own title; point its `include` line at `xodk/xodk.mk`.

## Debug with VS Code

1. `code --install-extension vscode_extension/xodk.vsix` (brings Microsoft's C/C++ extension with it)
2. Reload VS Code: **XODK Consoles** appears in Run and Debug.
3. `cd hello_world && make vscode`, then open `hello_world/` in VS Code.
4. Pick a console in **XODK Consoles** and press **F5**: build, deploy, stop at your breakpoints.

Consoles need OXOS with its debugger (`oxos_gdb`); set-up for consoles and xemu: `xodk/docs/debugging.md`.

## Coding agents

`AGENTS.md` at the root of the zip points at `xodk/AGENTS.md`, the guide for AI coding agents (`xodk/CLAUDE.md` imports
it for Claude Code). Titles started from `hello_world/` include it through `hello_world/AGENTS.md` and
`hello_world/CLAUDE.md`.

| Page | Covers |
|---|---|
| `xodk/AGENTS.md` | the hardware, the rules, the build, deploy, debug and profile commands, and which page to read for a task |
| `xodk/PERFORMANCE.md` | costs measured on consoles |
| `xodk/docs/cpp_style.md` | the code style |
| `xodk/agents/build_a_title.md`, `xodk/agents/ui.md` | rendering, effects, menus and HUDs |
| `xodk/agents/live.md` | writing an Xbox Live title: sign-in, sessions, friends, leaderboards, testing |
| `xodk/agents/drive_a_console.md` | console set-up, unattended play-testing, debugging and recovery |
| `xodk/agents/optimize.md`, `xodk/agents/findings.md` | the optimisation loop and every profiler finding with its fixes |
| `xodk/agents/measurable_title.md` | repeatable captures |

## Licences

XODK is MIT (`LICENSE`). The third-party code inside it keeps its own licences: `xodk/THIRD_PARTY.md` lists them, and
`xodk/LICENSES/` holds their texts and notices.
