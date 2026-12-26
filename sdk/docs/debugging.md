# Debugging

gdb (`gdb-multiarch`; `i386-elf-gdb` on macOS; w64devkit's `gdb` on Windows) and VS Code's C/C++ extension (`ms-vscode.cpptools`), on a console through OXOS's debugger, or in xemu.
OXOS's side: [kernel/README.md "Debugging with gdb or VS Code"](https://github.com/kooscode/oxos/blob/main/kernel/README.md#debugging-with-gdb-or-vs-code)
and DEBUGGING in its release zip's README.txt.

## Set up the console once

Needs the OXOS BIOS v0.6.0 or later, over the network and over serial alike; its debugger is an extension in OXOS's release zip.

1. Copy `oxos_gdb.xos` and `oxos_gdb.ini` to `C:\OXOS\extensions\`, and turn it on in `C:\OXOS\oxos_extensions.ini`:
   ```
   [oxos_gdb]
   extension = oxos_gdb.xos
   enabled = yes
   logging_enabled = no
   ```
2. In `oxos_gdb.ini`:
   - `name`: the console's network name (`oxos-gdb`, so `oxos-gdb.local`); give each console its own;
   - `transport`: `both` (network and serial);
   - `static_ip`: a fixed debug address instead of DHCP.
3. A launcher on the console (XODK Dash, or OXOS's FTP server) receives the titles you send.

The debugger costs 44 pages of the title's memory (25 with serial only).

## VS Code with XODK's extension

Install once: `code --install-extension vscode_extension/xodk.vsix` (beside `xodk/` in the SDK zip). It brings `ms-vscode.cpptools`, which runs gdb.
It works even with no folder open.

**XODK Consoles** (in Run and Debug) lists:

- consoles on the network (XODK Dash and OXOS's debugger answer the broadcast on UDP 2161);
- the xemus `xodk xemu setup` made (`xodk.xemuFolders`), running or not;
- consoles added with its + button (setting `xodk.consoles`): **Network** (a debug IP or `NAME.local`) or **Serial port**
  (a USB serial adapter on the console's COM1, 115200 8N1: the extension runs `xodk serial-bridge` for it and shows the
  console's serial log in the "XODK serial" output; on Linux you need to be in the `dialout` group; on Windows the
  device is a COM port, `COM3`). A console on serial stays listed while its title holds the network card; give it the
  console's IP for sending titles. Serial debugging has so far been tried only on a Modxo modchip's serial port, not on
  a USB serial adapter on COM1, and from Linux only: the bridge's COM port code for Windows has not met a serial port yet.

Each entry:

- reads `NAME (ACTIVE TITLE)`: the title's name from the debugger, else its title ID or folder;
- opens to `Active`, `Location` (the title's path), `Debugger` (address, whether gdb is connected), `Kernel`, and
  `Titles` while XODK Dash runs: each title folder of `xodk_dash.ini` (the one deploys go to marked `(Deploy Target)`;
  right-click another for Set as Deploy Folder), its titles by path, and their XBEs (Launch; Delete for a dev build);
- refreshes every 5 s while the view shows (and on its refresh button). What a console no longer says goes at once; a
  console that stops answering is greyed "not seen for N s" and, if found on the network, leaves the list after a minute;
- becomes the active console on a click (shown in the status bar).

Actions on a console:

- **Attach**, with the open title's symbols (none when the open folder is not a title).
- **Attach (no symbols)**, to any title, retail ones too: registers, threads, raw call stacks, disassembly, VS Code's
  memory view, and gdb commands in the Debug Console with `-exec` (`-exec find`, `-exec x/16x 0x10000`,
  `-exec watch *(int *)0xD0000000`). Continue and Detach leave it running.
- **Deploy & Start Debugging** (F5): builds the debug build, sends it and starts it under gdb.
- **Deploy & Start Without Debugging** (Ctrl+F5): builds the release build, sends it and starts it with no gdb, as
  `make run` does: the way to start a title for the profiler.
- **Launch XBE…**: any XBE or folder by path (`F:\Games\Title\default.xbe`, `E:\Apps\Title`), recent ones first, or
  Browse… its drives while the launcher runs. Goes through the launcher's FTP server while it answers, else the debugger,
  so it works while another title runs.
- **Start XODK Debug Dash**: ends whatever runs (OXOS's FTP server when the dash is not installed).
- **Debug over a serial port…** / **Debug over the network**: for titles that hold the network card for themselves (their
  own network card driver, retail titles built before XDK 4721). gdb then goes through the serial port you pick (the
  extension runs the bridge); files and the launcher still go over the network. The console stays listed while the
  network is quiet, and a failed attach whose debugger went quiet offers the switch.
- **Show activity**, **Reboot**, **Power Off**, **Start Xemu** (with its window; `xodk.xemuWindow` off runs it without one; Start Xemu creates an
  instance first when there is none); on a dev build **Launch** and **Delete**.
- **Delete Xemu Instance…** (on a stopped xemu): asks first, then deletes the instance as `xodk xemu delete` does (below)
  and takes its folder out of `xodk.xemuFolders`.
- **Screenshot** (on a console, or the camera on the debug toolbar while debugging): saves what the console shows as a
  PNG in the workspace's `build/screenshots/` (with no folder open, the home folder) and opens it, in the shape the TV shows (as
  `xodk screenshot`, below). The title pauses while the picture is read and then runs on.
  Needs OXOS 0.6.8 or later with its debugger (oxos_gdb 1.2.0) on the network.
- **Profiler** (on a console or xemu): records a capture of the running title and opens it in the profile view
  ([profiler](profiler.md)). Needs OXOS 0.6.11-BETA or later (oxos_gdb 1.2.3). The title runs without gdb: start it
  with Deploy & Start Without Debugging, and end a debug session first.
- One action at a time per console: a second deploy while one is under way (or a session runs) is refused.

Ending a session (the debug toolbar):

- **Stop the title**: gdb detaches and XODK Debug Dash starts in the title's place.
- **Detach**: gdb detaches and the title keeps running.
- The red Stop button stops a title F5 or Deploy & Start Debugging started, and only detaches from one you attached to.

For a title:

- `make vscode` writes `.vscode/launch.json` with two configurations of type `xodk` and recommends the extension.
- F5 builds the debug version, sends it to the active console, starts it waiting for gdb, and attaches with its symbols.
- "XODK: attach to the console" attaches to what runs.
- `xodk.oxosSymbols` (folders with OXOS's `oxoskrnl.elf` and `oxos_gdb.xos`) names kernel frames, in every mode. An xemu
  instance needs none: its setup unpacks them from its OXOS release, and the extension gives gdb that folder.
- `xodk.gdbPath` names gdb; empty, it is `gdb-multiarch` on Linux, Homebrew's `i386-elf-gdb` on macOS, and on Windows
  the `gdb.exe` on the PATH (w64devkit's).
- `xodk.pythonPath` and `xodk.makePath` name Python and make; empty, they are `python3` (`python` on Windows) and `make`
  on the PATH.

## VS Code without the extension

`make vscode_manual` writes the C/C++ extension's configurations, with the console in `.vscode/settings.json`:

| Setting | Is |
|---|---|
| `xodk.consoleAddress` | the debugger, `HOST:PORT` (`oxos-gdb.local:2159`, or the debug IP); make and `bin/xodk` take `HOST` alone too |
| `xodk.ftpAddress` | the console's FTP server, `HOST[:PORT]`; empty: found by broadcast (UDP 2161: XODK Dash, else OXOS's FTP server) |
| `xodk.ftpActiveAddress` | active-mode FTP: the address the console connects back to; empty: passive |
| `xodk.deployFolder` | the console's folder for titles (below) |
| `xodk.serialBridge` | the serial bridge, `localhost:2159` |
| `xodk.oxosSymbols` | optional: folders with OXOS's `oxoskrnl.elf` and `oxos_gdb.xos`, for kernel names in backtraces |
| `xodk.gdbPath` | `/usr/bin/gdb-multiarch` (macOS: where Homebrew put `i386-elf-gdb`, `/opt/homebrew/bin/i386-elf-gdb`; Windows: w64devkit's `gdb.exe`) |

| Configuration | Does |
|---|---|
| XODK: debug on the console | F5: the debug build, sent to the console and started waiting for gdb, then gdb attaches |
| XODK: attach to the console | attaches to whatever runs (once the debugger answers); detaching leaves it running |
| XODK: debug on the console over serial | F5 over the serial port, through the bridge (OXOS's `tools/gdb_bridge.py`, or `tools/modxo/console.py log SERIAL --gdb 2159` on a Modxo); files still go over the network |
| XODK: attach to the console over serial | attaches over the bridge |

## From a terminal

- `make debug`: as F5. `XODK_CONSOLE=`, `XODK_FTP=`, `XODK_FTP_ACTIVE=` are the settings above.
- `make deploy`: sends the title and starts it waiting for gdb at its first instruction (a black screen until gdb
  attaches). The debugger keeps that wait for the title's later starts.
- `make run`: sends the title and starts it at once, turning the debugger's wait off: the way to run a title without gdb.
- `xodk screenshot HOST[:PORT] OUT.png`: saves the console's screen (16- or 32-bit, tiled or not) as a PNG through its
  debugger; `--wait-for-title NAME` first waits until that title runs and draws. The PNG has the shape the TV shows: a
  480-line frame is stretched to 16:9 (854 x 480) when the console's widescreen setting or video output is widescreen
  (OXOS's oxos_gdb 1.2.2 reports them), else 4:3; 720p stays as it is, and 1080i's frame (one field, 1920 x 540) is
  shown at 1920 x 1080. `--aspect 4:3` or `16:9` overrides it,
  for a 4:3-only title on a console set to widescreen.
- `xodk discover` lists the consoles' XODK Dash and debugger addresses; `xodk status HOST` shows what runs and whether
  titles wait for gdb (`waiting`). The tool takes `XODK_CONSOLE`, `XODK_CONSOLE_MAC` and `XODK_FTP` from the environment
  or `local.mk`; `xodk discover --save` writes the console's into `local.mk`. With the debugger on, the dash has a network
  address of its own, which changes when the debugger is turned off: leave `XODK_FTP` empty, and the tools find the dash
  by the console's MAC.
- Breakpoints can be set before the title runs.
- gdb follows the console from one title into the next, stops at a crash on its source line, and shows threads.
- The title's debug output (`xodk::debug::output`, `printf`) appears in gdb's console. `xodk::debug::output::Print` has no
  floating point: format floats with `snprintf` and print the text.
- For a title that stands still without a bug check: `xodk::debug::output::StartStateLines(10)` prints, every 10
  seconds, the console's free memory, the C heap's use and each thread's name and stack use (`state: stacks (bytes
  used of size): main 15224 of 262144, ...`), so the last lines before the freeze say whether memory or a stack had
  run out. A stack that overflows gives no bug check. `xodk::runtime::threads::GetStackUses` gives the same figures
  to a title's own statistics, and `NameCurrentThread` names a title's threads in them.
- Frame rate, CPU and GPU time, draws and free memory every few seconds: `gl::BeginFrame` and `gl::EndFrame`
  ([frame statistics](opengl.md#frame-statistics)), to the debug output and to a log file for runs without gdb.
- `make profile` (or `xodk profile capture HOST --for quick --out FILE.xprof --symbols build/bin/main.exe`, then
  `xodk profile report FILE.xprof`): records the running title and prints the verdict and the findings
  ([profiler](profiler.md)); OXOS 0.6.11-BETA or later.
- **Attaching by hand while another title runs:** every title is linked at 0x10000, so tell the debugger which title your
  symbols belong to: `monitor title NAME` in gdb (or VS Code's Debug Console) before setting breakpoints, or `title =` in
  `oxos_gdb.ini`. F5 does it for you.

## Debug builds

- `make XODK_DEBUG=yes` (the tasks do it) builds into `build/debug/`.
- The title's own code is at -O0; the SDK's libraries stay optimised, with their debug information.
- `build/debug/bin/main.elf` holds `main.exe`'s symbols as gdb reads them.
- The image is not relocated: the XBE runs at `main.exe`'s own addresses (0x10000).
- `main.elf` needs GNU objcopy with PE support (binutils; Homebrew's on macOS, found where it installs; w64devkit's on Windows); `XODK_GNU_OBJCOPY` names another.

## Where titles go

- `E:\XODK-DEV\<the title's folder name>\` by default.
- Overridden by `XODK_DEPLOY_FOLDER` (make variable: `local.mk` beside the Makefile, or the environment), the VS Code
  setting `xodk.deployFolder`, or the console's own development folder (XODK Dash's `SITE INFO`).
- `bin/xodk deploy` is the tool behind it.
- With XODK Dash running, the debugger stays online (the dash shares the card), so the tool tells it to stop your title at
  its start (`monitor title`, `monitor wait on`) before starting it.
- With no launcher answering, it asks the debugger to start one.
- XODK Dash (`tools/xodk_dash/`, prebuilt `xodk_dash.xbe`) is the debug dashboard for an OXOS development console: the dev
  builds in `E:\XODK-DEV`, FTP with SITE LAUNCH and SITE INFO, the UDP 2161 discovery answer, the debugger's state. Its
  README.md has the details.

**Network titles keep their network:** XODK's network driver shares the card with the debugger (through the debugger's
frame interface), so the title stays online while gdb is attached, with its own MAC and IP address.

## xemu as a console

An emulated console for developing titles, made once: xemu with OXOS's newest release, its debugger turned on and XODK
Dash. xemu itself comes from [xemu.app](https://xemu.app) (Linux: the AppImage, made executable, as `xemu` on the PATH;
macOS: `brew install --cask xemu`; Windows: its zip, unpacked anywhere), or from `xodk xemu install`, which fetches
xemu's release for this user (Linux: `~/.local/bin/xemu`; Windows: `~/.xodk/programs/xemu`; macOS: through Homebrew).
Without it the tool and VS Code say so and where to get it; on Windows VS Code offers to install it. `XODK_XEMU`,
`--xemu` or VS Code's `xodk.xemuPath` name another place.

```
xodk xemu setup      # or make xemu_setup in a title's folder, or Create New Xemu Instance in VS Code's XODK Consoles view
```

- It downloads OXOS's newest release, a pre-release or not, from GitHub once (its BIOS, and its xemu disk with OXOS
  installed, which starts XODK Dash), checks them against the SHA-256 GitHub lists, and keeps them in
  `~/.xodk/xemu/downloads`.
- It boots xemu once and turns the debugger on through XODK Dash's FTP server. The debugger gets the fixed address
  10.0.2.100, which xemu's port forward reaches.
- A new EEPROM gets the HD modes (480p, 720p, 1080i) and xemu an HDTV cable: XODK Dash starts at 720p.
- It unpacks the release's kernel symbols and extension files into `FOLDER/symbols` (`oxoskrnl.elf`, and the `.xos` files in
  `extensions/`), the names the debugger gives gdb. F5 and `make debug XODK_TARGET=xemu` put them in gdb's
  `solib-search-path`, so kernel frames have names. Homebrew's `i386-elf-gdb` reads ELF only: it gets the kernel's, not
  the extensions' PE files.
- Until it has finished, the folder holds `setup.unfinished` and `xodk xemu start` refuses it: a setup that stopped
  part-way leaves a BIOS and a disk whose debugger is still off. Run setup again.
- `--oxos-release vX.Y.Z` takes another release (`xodk xemu releases` lists them; VS Code asks which). `--bios`,
  `--base-disk` and `--debugger` take files on this PC instead, and `--launcher-xbe` installs another dash. Setting up
  again replaces the disk.
- No title waits for gdb unless F5 asks; `--wait-in E:\FOLDER` makes every title there wait.

```
make xemu            # starts it (with its window; XODK_XEMU_WINDOW=no runs it without one) and prints the settings that reach it
make xemu_settings   # writes them into .vscode/settings.json (the manual path); the extension finds xemu by itself
make xemu_stop       # stops it
```

| On the PC | Reaches on the console |
|---|---|
| `localhost:12121` | FTP, port 21 (XODK Dash): `ftp://localhost:12121` in a file manager |
| `localhost:12200` to `12231` | FTP's passive data ports, one to one (XODK Dash's `ftp_passive_ports`, written by setup) |
| `localhost:12159` | the debugger, port 2159 |
| `localhost:12180` | HTTP, port 80 (a title's web server, OXOS's File Manager) |
| UDP `localhost:12161`, `12162` | the dash's and the debugger's discovery port 2161, which the extension asks (a broadcast does not cross xemu's NAT) |

- Every configuration above works on it; the network is xemu's NAT, with the console at 10.0.2.15.
- It writes the addresses to `FOLDER/run/status.json` (`--json` prints them; a port given as 0 is a free one).
- `XODK_XEMU_FOLDER` names the folder (`~/.xodk/xemu`); `XODK_XEMU_FTP_PORT` and `XODK_XEMU_DEBUGGER_PORT` the ports
  (`--http-port` for HTTP, `--ftp-passive-ports` for the passive range, `none` for scripts that run many xemus).
- Setup installs this SDK's XODK Dash (`--launcher-xbe` another) and gives it the passive ports and the address
  127.0.0.1 for its PASV replies, so a file manager on the PC in passive mode reaches them.
- One xemu per folder. `XODK_XEMU_LOCK` names a lock file xemu holds while it runs, for machines where scripts share xemu.
- Running without a window needs SDL's offscreen video driver, which has OpenGL on Linux only. On macOS and Windows
  xemu's window always shows, during setup too, and the tool says so.
- On Windows xemu listens on this PC's ports for every network interface, and Windows Firewall may ask whether to
  allow it. The tools reach it through `localhost`, which needs no allowance.
- `xodk xemu delete FOLDER` deletes a stopped xemu's instance: the files setup and start wrote in the folder (the BIOS,
  the disk with everything on it, the EEPROM, `run/`, gdb's symbols in `symbols/` and the OXOS release files in `downloads/`), then the folders that
  leaves empty. Files xodk did not write stay.

## Driving the pad

On Linux, controller port 1 of an xemu can be driven from a terminal, by an agent or a script as by a person, or from VS Code's Virtual Controller panel (right-click a running xemu):

A real console's controller is driven the same way with `--console HOST` (`bin/xodk pad --console 192.0.2.79 press START`,
and VS Code's Virtual Controller on a console). It goes through OXOS's remote pad: the debugger takes the pad's state over
UDP and `oxos_usb` plays it as a controller on that port (`--player 1` to `4`), for any title, retail ones too. Both
extensions must be on (`bin/xodk console extension oxos_usb on --reboot`); while `oxos_usb` runs, original controllers'
memory units and headsets do not work. A relay in the background resends the pad's state every 50 ms while something is
held, and unplugs it after two minutes at rest with nothing connected to it (VS Code's Virtual Controller stays
connected, so its pad stays plugged in however long it is idle). The pad is plugged in when the relay starts (the first `xodk pad --console`
command, `state` will do), and the tool then waits 2 s for the title to find it: a title that waits for a controller (its
`NAME: ready` line) sees one only from then.

```
bin/xodk xemu start ~/.xodk/xemu --pad    # the pad is made by default when xemu runs without its window
bin/xodk pad press A                      # down, held 0.5 s, up
bin/xodk pad stick LEFT 1 0 0.5           # the left stick fully right for half a second, then back to the centre
bin/xodk pad play walk_and_jump.pad       # a script
```

| Command | Does |
|---|---|
| `press BUTTON [SECONDS]` | down, held SECONDS (0.5), up |
| `hold BUTTON SECONDS` | the same, SECONDS required |
| `down BUTTON`, `up BUTTON` | stays down or up |
| `stick LEFT\|RIGHT X Y [SECONDS]` | -1 to 1, X to the right, Y up (SDL reports up as negative); back to the centre after SECONDS when given |
| `trigger LEFT\|RIGHT VALUE [SECONDS]` | 0 to 1; back to 0 after SECONDS when given |
| `dpad UP\|DOWN\|LEFT\|RIGHT [SECONDS]` | pressed SECONDS (0.5) |
| `release` | every control back to neutral |
| `unplug` / `plug` | the controller pulled out, or plugged in again (it starts plugged in); VS Code's PLUGGED IN button |
| `state` | what is held now, as JSON |
| `play FILE` | one command per line, `wait SECONDS` lines between them, `#` comments; the waits keep the script's own time |

- Buttons: `A B X Y BLACK WHITE START BACK LEFT_THUMB RIGHT_THUMB`, in any case. Each command returns once it is done, so
  `press A 2` takes two seconds; `down` several buttons for a chord.
- `--xemu FOLDER` names another xemu folder (default `~/.xodk/xemu`). Each folder's xemu gets a pad of its own, and a
  pad reaches that xemu alone: several xemus run side by side, with or without their windows, without taking each
  other's input.
- How it works: `xemu start` starts a small helper (`xodk xemu pad-server`, its socket and PID file in `FOLDER/run/`)
  that makes a virtual pad through Linux's uinput, named after the folder, and binds xemu's port 1 to that pad
  alone (`auto_bind = false` in `run/xemu.toml`): a real controller on the PC does not take port 1. It also sets
  `background_input_capture = true`, since an offscreen xemu never has the focus. `xemu stop` removes the pad.
  The pad has an Xbox 360 pad's buttons and axes, and xemu gives the 360 pad's left shoulder to WHITE and its right
  one to BLACK; the pad does the same.
- The virtual pads carry a USB identity of their own (1209:0001, a test product no real controller has), and every
  xemu the tool starts without a pad of its own is told to ignore it (`SDL_GAMECONTROLLER_IGNORE_DEVICES=0x1209/0x0001`
  in its environment; xemu's SDL leaves those devices alone). An ignore list already in the environment is kept and
  added to.
- With its window (`make xemu`) xemu binds the PC's real controllers as usual, now or plugged in later, for a person
  playing, and never a virtual pad made for another xemu; `--pad` makes the virtual one there too, `--no-pad` leaves it
  out offscreen.
- An xemu started some other way (by hand, by an older `xodk`, or with xemu's own settings) binds every controller it
  finds, the virtual pads too, on a free port. `xodk pad` names each such xemu that is running in a warning before it
  sends anything; start that xemu with `xodk xemu start`, or with the variable above in its environment.
- It needs write access to `/dev/uinput`. On a desktop session a udev rule gives it to the logged-in user (the
  `steam-devices` package installs the same rule):
  ```
  echo 'KERNEL=="uinput", SUBSYSTEM=="misc", TAG+="uaccess", OPTIONS+="static_node=uinput"' | sudo tee /etc/udev/rules.d/60-xodk-uinput.rules
  sudo udevadm control --reload && sudo udevadm trigger
  ```
  Over SSH, without a seat, use `GROUP="input", MODE="0660"` in place of `TAG+="uaccess"` and add the user to the group
  `input` (then log in again). `xodk pad` prints these steps when it cannot make the pad.
- Where the PC cannot make the virtual pad (macOS and Windows have no uinput; on Linux, no write access to `/dev/uinput`), xemu's
  controller is driven through OXOS's remote pad, as a real console's is (below): `xodk xemu setup` turns `oxos_usb` on in
  the disk there, and `bin/xodk pad` and VS Code's Virtual Controller go through the debugger of the running xemu. An
  instance set up before has `oxos_usb` off: set it up again, or `bin/xodk console extension oxos_usb on --reboot --ftp
  localhost:12121`. A person can also play with a real controller or xemu's keyboard binding.

## xemu's own GDB server

For when OXOS is not set up; it does not stop at a crash. `make XODK_DEBUG=yes xemu_gdb_server` starts the title's disc
paused at power-on. Attach with this in `.vscode/launch.json` (the C/C++ extension's form):

```json
{
    "name": "XODK: debug in xemu (emulator GDB)",
    "type": "cppdbg", "request": "launch", "MIMode": "gdb",
    "program": "${workspaceFolder}/build/debug/bin/main.elf", "cwd": "${workspaceFolder}",
    "miDebuggerPath": "${config:xodk.gdbPath}", "miDebuggerServerAddress": "localhost:1234",
    "setupCommands": [{"text": "set confirm off"}, {"text": "set sysroot"}],
    "postDebugTask": "xodk: stop xemu"
}
```

and this task in tasks.json (or run `make xemu_stop` yourself):
`{"label": "xodk: stop xemu", "type": "shell", "command": "make", "args": ["xemu_stop"]}`.
The folder from `xodk xemu setup` is used when there is one, else xemu's own settings.

## Limits

- All-stop: pausing stops the whole console.
- No break-in while a title hangs with interrupts off.
- A title with its own network card driver (not XODK's) takes the card from the debugger for its launch: debug it over serial.
- Sending files to xemu is slow (about 0.2 MB/s through its network).
- If gdb hangs at connect to xemu, xemu's port forward is still retrying a connection made while the debugger was
  offline: wait for it (`bin/xodk wait localhost:12159`) and connect again. The attach configurations do that wait first.
