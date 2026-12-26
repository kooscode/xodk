XODK Dash
=========

The debug dashboard of an OXOS development console: the builds XODK's deploy tool sends, FTP to the drives, the network
settings, and the console's state at a glance, in the look of OXOS's other screens. OXOS installs it as
`C:\OXOS\apps\xodk_dash.xbe`; it also runs as a plain title on stock kernels (the two OXOS-only SITE commands then say so).

```
make dash                                  # at the top of XODK's source tree: build/sdk/xodk/tools/xodk_dash/xodk_dash.xbe
make -C sdk/tools/xodk_dash [iso]           # in the tree, as a sample builds: build/sdk/xodk/tools/xodk_dash/build/xbox/
```

## The screen

720p when the console offers it, else 480p. It is built with XODK's widgets (`xodk::ui`, [`docs/ui.md`](../../docs/ui.md))
in the dash's own theme (flat surfaces in one green on a plain dark background, the text in Vegur Regular, the SDK's
`share/fonts/vegur_regular.otf`), and reads the controllers as gamepad button events (`xodk::input::gamepad`).

- **Header:** the XODK logo and DEBUG DASHBOARD banner, then a panel across the screen with two lines: `FTP: ADDRESS`, the console's own address, and
  `DEBUGGER: NAME.local / ADDRESS`, the debugger's (it has a network card address of its own), `DEBUGGER: SERIAL` without
  its network transport, or `DEBUGGER: DISABLED` when oxos_gdb is not loaded. Until the console has an address, a flashing WAITING
  FOR DHCP... (APPLYING STATIC ADDRESS... for a fixed address) instead. The debugger's address comes from its status line
  in OXOS's extension list (OXOS's extension interface 1.2); with an older kernel the line shows its name from
  `oxos_gdb.ini`, and its `static_ip` when one is set.
- **CONSOLE card** (left, on every tab): FTP SERVER (its IP address, port and clients) and DEBUGGER (IP: its address,
  NOT CONNECTED in grey without one; SERIAL: CONNECTED in green while a PC talks on it, VS Code's serial bridge or gdb,
  in the last 10 seconds, else NOT CONNECTED, or OFF without the serial transport; then GDB NOT ATTACHED or GDB
  ATTACHED: LAN or SERIAL; DEBUGGER (DISABLED) when it is off) with status lamps, the kernel (OXOS and its version on
  OXOS), the MAC address and each drive's free space, or, while files move, the transfers with speed, progress and time
  left. Lamps: green working; amber waiting (for an address, the network or gdb); red an error with its reason under it
  (DHCP TIMED OUT, RETRYING, NO CABLE), back to amber or green when it recovers; dark not there. The dash's version, the
  XODK release it comes with, is at the bottom right.
- **Tabs** (right; LOG is the short name at 480p):
  - **TITLES:** a tree, as VS Code's XODK view shows it: each title folder (`xodk_dash.ini`) by its path, the deploy
    folder's with (DEPLOY TARGET) in yellow and open at start; in an open one its subfolders, then its titles' folders,
    each A to Z (a development build's with its size and deploy time); in an open folder its XBEs, each with the title's
    name in brackets when the XBE names one. Up and down move; right opens a folder (or goes into an open one), left closes it (or goes up to the
    folder it is in); A opens or closes a folder, and on an XBE asks (LAUNCH NAME?), then starts it. B on a
    development build's folder or XBE deletes the folder after a red box asks (DELETE FOLDER?, its size and path; A
    yes, B no), and the log says so. Titles in other title folders and the dash's own folder are never deleted. The
    list is read again a moment after a client stops changing files.
  - **IP ADDRESS:** FTP SERVER: DHCP or STATIC (left and right highlight one, A picks it), and for STATIC the address,
    subnet mask, gateway and two DNS servers. A opens an address in a text box with the IPv4 keypad under it: A presses the
    selected key (DEL deletes), X types a dot, the triggers move the caret, START enters the address, and B or BACK
    cancels and leaves it as it was; the legend names each. With changes pending, APPLY writes them as the console's own
    network settings (the hard disk's network config sector, signed as the dashboard expects, through
    `xodk::network::SaveNetworkSettings`), so titles get them too, and restarts the dash's network; RESET puts back the
    saved ones. Without changes the button is RESTART NETWORK. When oxos_gdb is installed, a DEBUGGER section
    sets the debugger's own address, independently: DHCP or STATIC with one address (written as `static_ip` in
    `C:\OXOS\extensions\oxos_gdb.ini`, every other line kept). The debugger takes it at the next launch, so applying it
    offers to start the dash again.
  - **EXTENSIONS:** OXOS's kernel extensions for this launch, one row each: a lamp (green loaded, amber oxos_gdb loaded
    with no gdb, red failed, dark not on), name, version, state (LOADED, DISABLED, NOT LISTED, FAILED: and why, NOT
    INSTALLED), oxos_gdb's bits in words (NETWORK, SERIAL, WAITS FOR GDB, GDB ATTACHED OVER LAN or SERIAL) and another extension's in hex,
    and a loaded one's address and size. Up and down scroll. On a kernel without the list it shows what
    `C:\OXOS\oxos_extensions.ini` and the extensions folder say. An installed extension has ON and OFF radio buttons
    (left and right highlight one, A picks it). With changes pending, APPLY and RESET appear under the list: APPLY asks
    (RESTART XODK DASH?), then sets `enabled = yes` or `no` in each changed extension's section of `oxos_extensions.ini`
    (adding the section for one no section names; every other line kept) and starts the dash again: the kernel loads extensions before each title and
    unloads them when it ends, never while one runs, because their hooks bind to a title's imports as it loads.
  - **ACTIVITY LOG:** every command and what it did.
  - **EXIT:** OXOS BOOT MANAGER (when OXOS and its Boot Manager are on the console; it can come back to the dash),
    DASHBOARD, REBOOT and POWER OFF, each asked again.

| Button | Does |
|---|---|
| LT, RT | the tab before or after |
| D-pad | moves within the tab (left and right: between two choices or buttons, closing and opening folders on TITLES; in the log, by a page) |
| A | selects: starts a build, picks a choice, opens an address, presses a button, exits |
| B | deletes the selected build (asked first: A yes, B no); puts an address being edited back as it was |
| START | launches the title disc in the DVD drive; shown only while one is in it |
| BACK | reboots the console at once |

### The DEBUGGER line

It follows oxos_gdb's entry in OXOS's extension list (kernel exports 440 and 441), read every frame:

| oxos_gdb's entry | Lamp | Text | SITE INFO |
|---|---|---|---|
| none, or no INSTALLED | dark | NOT INSTALLED | `debugger=none` |
| INSTALLED, not ENABLED | dark | DEBUGGER (DISABLED), turned on in the EXTENSIONS tab | `debugger=disabled` |
| FAILED | red | FAILED TO LOAD (the reason is in the EXTENSIONS tab and OXOS's logs) | `debugger=failed` |
| LOADED, not ATTACHED | amber | IP:, SERIAL: and GDB NOT ATTACHED | `debugger=installed` |
| LOADED and ATTACHED | green | IP:, SERIAL: and GDB ATTACHED: LAN or SERIAL (its ON_NETWORK and ON_SERIAL bits) | `debugger=connected` |

Without the list (a stock kernel, an older OXOS) the files on C: decide: no `oxos_gdb.xos`, NOT INSTALLED; not turned on,
DISABLED; turned on (or offering the network card's frame interface), INSTALLED in green. Waiting for gdb at a title's
start is the debugger's setting (`wait_for_gdb` in `oxos_gdb.ini`, or gdb's `monitor wait on`), not the dash's.

## Settings: `xodk_dash.ini`

Beside the XBE, read as `D:\xodk_dash.ini` (written with the default when missing). Other names are ignored; the network
settings are the console's own (IP ADDRESS).

```ini
title_folder1 = E:\XODK-DEV            ; folders of titles, each title in a folder of its own (its XBEs and data),
title_folder2 = F:\Games               ; listed on TITLES in their numbers' order (up to title_folder16)
deploy_folder = title_folder1          ; the one deploy tools put development builds in (a title folder's name or path)
ftp_passive_ports = 12200-12231        ; the FTP server's passive data ports (default: any free one)
ftp_passive_address = 127.0.0.1        ; the address its PASV replies name (default: the console's own)
```

A folder with no XBE of its own (in a drive's top folder, `E:\`, most are) shows as a folder to open: the dash reads what
is in it when it is opened, one level at a time, never the whole drive. Without title folders, `dev_folder` (the first
versions' name) is `title_folder1`; without `deploy_folder`, deploys go to
`title_folder1`. `SITE DEPLOY-FOLDER` (VS Code's Set as Deploy Folder) rewrites `deploy_folder`, every other line kept.
The two FTP settings are for a console behind NAT, as xemu's: `xodk xemu setup` writes them, and xemu forwards those ports
from the PC one to one, so an FTP client on the PC in passive mode (a file manager's `ftp://localhost:12121`) reaches them.

## FTP

- Port 21, any user name and password, up to 8 clients; passive (lwIP's ports 49152-65535) and active; always binary.
- `/` lists the drives that exist (C E F G X Y Z): `/F/games/demo` is `F:\games\demo`.
- Commands: USER PASS SYST FEAT OPTS PWD CWD CDUP TYPE MODE STRU PASV EPSV PORT LIST NLST MLSD MLST RETR STOR APPE REST SIZE
  MDTM DELE MKD RMD RNFR RNTO NOOP ABOR QUIT ALLO SITE.
- **REST** works for RETR and STOR (a STOR after REST writes from that offset); **APPE** appends.
- **ALLO bytes** before a STOR gives the upload's size, for its progress and time left on screen.
- **LIST** lines are ls's: `-rw-rw-rw- 1 xbox xbox          1234 Nov 28 14:05 name`, with the time of day for files from
  the last six months and the year for older ones (UTC). **MLSD**, **MLST**: `type=file;size=1234;modify=YYYYMMDDHHMMSS; name`.
- **RNTO** to another drive copies the file or folder, then deletes the original.

### SITE commands

| Command | Does |
|---|---|
| `SITE LAUNCH PATH` | starts an XBE, or a folder's `default.xbe`; the reply (`200 Launching PATH`) comes first |
| `SITE INFO` | `200 ` and the facts below |
| `SITE TITLES` | the title folders and their titles, one per line between `200-Titles` and `200 End`, fields separated by tabs: `folder PATH deploy\|other`, then `title FOLDER XBE NAME` for each XBE |
| `SITE EXTENSIONS` | OXOS's kernel extensions, one per line between `200-Extensions (reported\|files)` and `200 End`, fields separated by tabs: `NAME FILE STATE NEXT VERSION STATUS`. STATE is this start's (`installed,listed,enabled,loaded` or `failed:REASON`), NEXT is `on` or `off` as `oxos_extensions.ini` says now (the next start's) |
| `SITE EXTENSION NAME ON\|OFF` | turns an installed extension (`oxos_gdb`, the debugger) on or off in `oxos_extensions.ini`, as the EXTENSIONS tab's APPLY does, every other line kept; it takes effect at the next start (`SITE REBOOT`) |
| `SITE DEPLOY-FOLDER PATH` | makes the title folder PATH the deploy folder, in `xodk_dash.ini` and at once |
| `SITE REBOOT`, `SITE POWEROFF` | restarts the console (cold) or switches it off |
| `SITE DASHBOARD` | leaves for the dashboard |
| `SITE FORMAT-EXFAT YES` | OXOS only: the hard disk becomes one exFAT volume, **erasing everything**; the dash starts again from it. Without `YES` it only says what it would do |
| `SITE DELETE-ALL-PARTITIONS YES [SECONDS]` | OXOS only: deletes every partition and reboots; OXOS formats the blank disk after SECONDS |

SITE INFO's facts, on one line, separated by `;` as MLST's are, in this order (no value holds a `;`):

```
200 dash=xodk_dash;version=0.1.8;build=2026-11-28T14:05:31;console=oxos-gdb.local;ip=192.0.2.10;mac=00:50:f2:12:34:56;
kernel=1.0.5838.1;oxos=yes;oxos_version=0.6.1-S;dev_folder=E:\XODK-DEV;dev_folder_ftp=/E/XODK-DEV;debugger=installed;debugger_name=oxos-gdb;
debugger_port=2159;wait_for_gdb=no;clients=1
```

`version` is the XODK release the dash was built from (`git describe` of the tree between releases, `dev` when built
without a version); `kernel` is the version the kernel reports to titles (OXOS reports a stock kernel's); `oxos_version` is OXOS's own
(kernel export 445, a text), empty on other kernels and older OXOS builds; `dev_folder` is the deploy folder; `debugger`
is as in the DEBUGGER table; `console` is the debugger's LAN name (`oxos_gdb.ini`'s `name` with `.local`) when it is
turned on, else empty.

## Discovery: UDP 2161

| Datagram | Answer |
|---|---|
| `OXOS?` | `oxos_ftp MAC IP`, e.g. `oxos_ftp 00:50:f2:12:34:56 192.0.2.10`: the network card's MAC, as OXOS's deploy tool expects (unchanged) |
| `XODK?` | `xodk_dash ` and SITE INFO's facts |

OXOS's debugger's MAC is the console's with bit 0 of the last byte set, so a tool that knows the debugger finds its dash.

## Launches

A launch (the pad, SITE LAUNCH, SITE DASHBOARD) stops the FTP server, the network card, the renderer (GPU) and SDL (with it
the USB host) before the quick reboot, so the next title starts on stopped hardware. If a title cannot start, the dash
starts itself again and its log says so.

## Origin and licence

MIT. The FTP server, its transfers and SITE commands come from OXOS's `apps/oxos_ftp` (with `tools/sdl_screen` and
`tools/nxdk_app.mk`), and the drawing helpers and the logo's OXOS letters from OXOS's trainers menu
(`kernel/extensions/oxos_trainers/app`), all in github.com/kooscode/oxos; their author, the only one, relicensed them under
MIT for XODK on 2026-11-28. Rewritten for XODK's SDK (SDL3, XODK's network, sockets, title and storage APIs). The flat
look is the one of OXOS's Boot Manager, written here from its colours and layout rules. The font is Vegur Regular by Sora
Sagano (CC0-1.0, `THIRD_PARTY.md`).
